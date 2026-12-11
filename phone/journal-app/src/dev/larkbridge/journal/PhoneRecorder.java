package dev.larkbridge.journal;

import android.content.Context;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioRecord;
import android.media.MediaRecorder;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;

/**
 * Records the phone's own microphone (no call, no SCO) to the same 16 kHz mono WAV the car path
 * writes, and ends by itself on silence after speech, on a no-speech timeout, or at the length cap.
 */
final class PhoneRecorder extends Thread {
    static final String STOPPED = "stopped";
    static final String SILENCE = "silence";
    static final String NO_SPEECH = "no speech";
    static final String TIME_LIMIT = "time limit";

    private static final int RATE = WavRecorder.RATE;
    private static final int CHUNK = RATE / 50; /* 20 ms */
    private static final long TAIL_KEPT_MS = 700; /* trailing silence kept after the last word */
    private static final long SILENT_MIC_MS = 3000;

    interface Listener {
        /** On the recorder thread. why: one of the constants above, or the caller's own stop reason. */
        void onRecorderEnded(PhoneRecorder r, String why, String error);
    }

    /** Decides from per-chunk loudness when the entry is over. Pure, so it can be tested off-device. */
    static final class Gate {
        private static final double MIN_THRESHOLD = 350;
        private static final int SPEECH_CHUNKS = 5; /* 100 ms of loud audio is speech, not a click */

        private final long silenceMs;
        private final long noSpeechMs;
        private final long maxMs;
        /* Speech that starts at once must not set the room level: past this, noise just keeps recording. */
        private static final double MAX_FLOOR = 300;
        private static final int CALIBRATION_CHUNKS = 15; /* the quietest 20 ms of the first 300 ms is the room */

        private double floor = Double.MAX_VALUE;
        private int chunks;
        private int loudRun;
        private volatile boolean spoke;
        private long lastLoudMs;

        Gate(long silenceMs, long noSpeechMs, long maxMs) {
            this.silenceMs = silenceMs;
            this.noSpeechMs = noSpeechMs;
            this.maxMs = maxMs;
        }

        boolean spoke() { return spoke; }

        long lastLoudMs() { return lastLoudMs; }

        /** One 20 ms chunk's RMS at audioMs into the recording. null: keep going, else the stop reason. */
        String feed(double rms, long audioMs) {
            if (chunks < CALIBRATION_CHUNKS) {
                chunks++;
                floor = Math.max(30, Math.min(floor, rms));
                if (chunks == CALIBRATION_CHUNKS) floor = Math.min(floor, MAX_FLOOR);
                return audioMs >= maxMs ? TIME_LIMIT : null;
            }
            double threshold = Math.max(MIN_THRESHOLD, floor * 4);
            if (rms > threshold) {
                loudRun++;
                if (loudRun >= SPEECH_CHUNKS) spoke = true;
                if (spoke) lastLoudMs = audioMs;
            } else {
                loudRun = 0;
                floor += (rms - floor) * (rms < floor ? 0.2 : 0.005);
                if (floor < 30) floor = 30;
            }
            if (audioMs >= maxMs) return TIME_LIMIT;
            if (!spoke && audioMs >= noSpeechMs) return NO_SPEECH;
            if (spoke && audioMs - lastLoudMs >= silenceMs) return SILENCE;
            return null;
        }
    }

    final File file;
    private final Context ctx;
    private final Listener listener;
    private final Gate gate;
    private volatile String stopReason;
    private volatile long frames;
    private volatile double rms;

    PhoneRecorder(Context ctx, File file, long silenceMs, long noSpeechMs, long maxMs, Listener listener) {
        super("journal-phone-recorder");
        this.ctx = ctx.getApplicationContext();
        this.file = file;
        this.listener = listener;
        gate = new Gate(silenceMs, noSpeechMs, maxMs);
    }

    /** Asks the recorder to stop and keep what it has. */
    void finish(String why) {
        if (stopReason == null) stopReason = why;
    }

    double seconds() { return frames / (double) RATE; }
    double rms() { return rms; }
    boolean spoke() { return gate.spoke(); }

    @Override
    public void run() {
        String error = null;
        AudioRecord record = null;
        RandomAccessFile out = null;
        long keepFrames = -1;
        try {
            int minimum = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT);
            record = new AudioRecord.Builder()
                    .setAudioSource(MediaRecorder.AudioSource.VOICE_RECOGNITION)
                    .setAudioFormat(new AudioFormat.Builder().setSampleRate(RATE)
                            .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                    .setBufferSizeInBytes(Math.max(minimum, CHUNK * 2 * 16)).build();
            if (record.getState() != AudioRecord.STATE_INITIALIZED) {
                throw new IllegalStateException("the phone microphone could not be opened");
            }
            AudioDeviceInfo builtIn = builtInMic();
            if (builtIn != null) record.setPreferredDevice(builtIn);
            record.startRecording();

            out = new RandomAccessFile(file, "rw");
            out.setLength(0);
            out.write(WavRecorder.header(0));
            short[] samples = new short[CHUNK];
            byte[] bytes = new byte[CHUNK * 2];
            double square = 0;
            int peak = 0;
            while (stopReason == null) {
                int n = record.read(samples, 0, CHUNK);
                if (n < 0) throw new IllegalStateException("AudioRecord read " + n);
                double chunk = 0;
                for (int i = 0; i < n; i++) {
                    short s = samples[i];
                    bytes[2 * i] = (byte) s;
                    bytes[2 * i + 1] = (byte) (s >> 8);
                    chunk += (double) s * s;
                    peak = Math.max(peak, Math.abs((int) s));
                }
                if (n == 0) continue;
                out.write(bytes, 0, n * 2);
                frames += n;
                square += chunk;
                rms = Math.sqrt(square / frames);
                long audioMs = frames * 1000L / RATE;
                if (peak == 0 && audioMs >= SILENT_MIC_MS) {
                    throw new IllegalStateException("the microphone returned only silence "
                            + "(another app may hold it, or Android blocked it)");
                }
                String why = gate.feed(Math.sqrt(chunk / n), audioMs);
                if (why != null) {
                    if (SILENCE.equals(why)) keepFrames = (gate.lastLoudMs() + TAIL_KEPT_MS) * RATE / 1000L;
                    stopReason = why;
                }
            }
        } catch (IOException | RuntimeException e) {
            error = e.getMessage() != null ? e.getMessage() : e.toString();
            if (stopReason == null) stopReason = STOPPED;
        } finally {
            if (record != null) {
                try {
                    record.stop();
                } catch (RuntimeException ignored) {
                    // already stopped
                }
                record.release();
            }
            if (out != null) {
                try {
                    if (keepFrames >= 0 && keepFrames < frames) frames = keepFrames;
                    out.setLength(44 + frames * 2);
                    out.seek(0);
                    out.write(WavRecorder.header(frames * 2));
                    out.close();
                } catch (IOException e) {
                    if (error == null) error = "WAV close: " + e;
                }
            }
            J.log("phone_recorder_end", "file", file.getName(), "seconds", seconds(), "rms", rms,
                    "why", stopReason, "spoke", gate.spoke(), "error", error);
            listener.onRecorderEnded(this, stopReason, error);
        }
    }

    private AudioDeviceInfo builtInMic() {
        for (AudioDeviceInfo d : ctx.getSystemService(AudioManager.class)
                .getDevices(AudioManager.GET_DEVICES_INPUTS)) {
            if (d.getType() == AudioDeviceInfo.TYPE_BUILTIN_MIC) return d;
        }
        return null;
    }
}
