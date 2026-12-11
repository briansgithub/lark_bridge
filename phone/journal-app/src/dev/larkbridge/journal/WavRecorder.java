package dev.larkbridge.journal;

import android.content.Context;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.os.SystemClock;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;

/**
 * Records the call's Bluetooth SCO microphone (the bridge's uplink: Lark, USB or the car's mic) to a
 * 16 kHz mono WAV. Refuses any other input (the phone's own mic), like the rig harness's recorder.
 */
final class WavRecorder extends Thread {
    static final int RATE = 16000;
    private static final int CHUNK = RATE / 50; /* 20 ms */
    private static final int ROUTE_TIMEOUT_MS = 10000;

    interface Listener {
        /** On the recorder thread. error == null: stopped as asked. */
        void onRecorderEnded(WavRecorder r, String error);
    }

    final File file;
    private final AudioManager manager;
    private final Listener listener;
    private volatile boolean stopping;
    private volatile long frames;
    private volatile double rms;
    private volatile boolean routed;

    WavRecorder(Context ctx, File file, Listener listener) {
        super("journal-recorder");
        this.file = file;
        this.listener = listener;
        manager = ctx.getSystemService(AudioManager.class);
    }

    void finish() { stopping = true; }
    long frames() { return frames; }
    double seconds() { return frames / (double) RATE; }
    double rms() { return rms; }
    boolean routed() { return routed; }

    @Override
    public void run() {
        String error = null;
        AudioRecord record = null;
        RandomAccessFile out = null;
        try {
            long deadline = SystemClock.elapsedRealtime() + ROUTE_TIMEOUT_MS;
            AudioDeviceInfo communication = manager.getCommunicationDevice();
            while (!isSco(communication) && !stopping && SystemClock.elapsedRealtime() < deadline) {
                SystemClock.sleep(50);
                communication = manager.getCommunicationDevice();
            }
            if (stopping && !isSco(communication)) return;
            if (!isSco(communication)) throw new IllegalStateException("no Bluetooth SCO link to the bridge");
            J.log("recorder_sco", "device", String.valueOf(communication.getProductName()));

            int minimum = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT);
            record = new AudioRecord.Builder()
                    .setAudioSource(MediaRecorder.AudioSource.VOICE_COMMUNICATION)
                    .setAudioFormat(new AudioFormat.Builder().setSampleRate(RATE)
                            .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                    .setBufferSizeInBytes(Math.max(minimum, CHUNK * 2 * 16)).build();
            record.setPreferredDevice(scoInput(communication));
            record.startRecording();

            out = new RandomAccessFile(file, "rw");
            out.setLength(0);
            out.write(header(0));
            short[] samples = new short[CHUNK];
            byte[] bytes = new byte[CHUNK * 2];
            double square = 0;
            long lastData = SystemClock.elapsedRealtime();
            deadline = SystemClock.elapsedRealtime() + ROUTE_TIMEOUT_MS;
            while (!stopping) {
                int n = record.read(samples, 0, CHUNK, AudioRecord.READ_NON_BLOCKING);
                if (n < 0) throw new IllegalStateException("AudioRecord read " + n);
                AudioDeviceInfo input = record.getRoutedDevice();
                if (input == null || input.getType() != AudioDeviceInfo.TYPE_BLUETOOTH_SCO) {
                    if (routed || SystemClock.elapsedRealtime() > deadline) {
                        throw new IllegalStateException("the recorder is not on the bridge's Bluetooth mic");
                    }
                    SystemClock.sleep(10);
                    continue; /* not routed yet: drop */
                }
                routed = true;
                if (n == 0) {
                    if (SystemClock.elapsedRealtime() - lastData > 3000) {
                        throw new IllegalStateException("the Bluetooth mic stopped delivering audio");
                    }
                    SystemClock.sleep(10);
                    continue;
                }
                lastData = SystemClock.elapsedRealtime();
                for (int i = 0; i < n; i++) {
                    short s = samples[i];
                    bytes[2 * i] = (byte) s;
                    bytes[2 * i + 1] = (byte) (s >> 8);
                    square += (double) s * s;
                }
                out.write(bytes, 0, n * 2);
                frames += n;
                rms = Math.sqrt(square / frames);
            }
        } catch (IOException | RuntimeException e) {
            error = e.getMessage() != null ? e.getMessage() : e.toString();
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
                    out.seek(0);
                    out.write(header(frames * 2));
                    out.close();
                } catch (IOException e) {
                    if (error == null) error = "WAV close: " + e;
                }
            }
            J.log("recorder_end", "file", file.getName(), "seconds", seconds(), "rms", rms,
                    "error", error);
            listener.onRecorderEnded(this, error);
        }
    }

    private AudioDeviceInfo scoInput(AudioDeviceInfo output) {
        for (AudioDeviceInfo d : manager.getDevices(AudioManager.GET_DEVICES_INPUTS)) {
            if (d.getType() == AudioDeviceInfo.TYPE_BLUETOOTH_SCO
                    && (output.getAddress().isEmpty() || output.getAddress().equals(d.getAddress()))) {
                return d;
            }
        }
        return null;
    }

    private static boolean isSco(AudioDeviceInfo d) {
        return d != null && d.getType() == AudioDeviceInfo.TYPE_BLUETOOTH_SCO;
    }

    static byte[] header(long dataBytes) {
        byte[] h = new byte[44];
        put(h, 0, "RIFF");
        le32(h, 4, 36 + dataBytes);
        put(h, 8, "WAVE");
        put(h, 12, "fmt ");
        le32(h, 16, 16);
        h[20] = 1; /* PCM */
        h[22] = 1; /* mono */
        le32(h, 24, RATE);
        le32(h, 28, RATE * 2L);
        h[32] = 2;
        h[34] = 16;
        put(h, 36, "data");
        le32(h, 40, dataBytes);
        return h;
    }

    private static void put(byte[] b, int at, String s) {
        for (int i = 0; i < 4; i++) b[at + i] = (byte) s.charAt(i);
    }

    private static void le32(byte[] b, int at, long v) {
        for (int i = 0; i < 4; i++) b[at + i] = (byte) (v >> (8 * i));
    }
}
