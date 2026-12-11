package dev.larkbridge.journal;

import android.content.Context;
import android.content.Intent;
import android.media.AudioFormat;
import android.os.Bundle;
import android.os.Handler;
import android.os.ParcelFileDescriptor;
import android.speech.RecognitionListener;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;

/**
 * Transcribes a 16 kHz mono WAV on the phone: Android's on-device recognizer first, then the default
 * recognition service (Speech Services by Google), both told to prefer offline. The PCM is fed
 * through a pipe as the recognizer's audio source (API 33), as one segmented session. Main thread.
 */
final class Transcriber {
    interface Done {
        void done(String text, String engine, String error);
    }

    private final Context ctx;
    private final Handler main;
    private final File wav;
    private final double seconds;
    private final Done done;
    /** Test variants (adb TRANSCRIBE --ei variant N): 1 no segmented session, 2 unpaced feed,
     *  4 no formatting, 8 no offline preference, 16 feed at 4x real time. 0 in use. Google's
     *  recognizer fails (error 5) on an unpaced feed and hears nothing without the segmented
     *  session (7a, 12-11). */
    private final int variant;
    private SpeechRecognizer recognizer;
    private ParcelFileDescriptor source; /* the pipe's read end: open until the engine is released */
    private final StringBuilder text = new StringBuilder();
    private String engine;
    private boolean finished;
    private int attempt;

    private Transcriber(Context ctx, Handler main, File wav, double seconds, int variant, Done done) {
        this.variant = variant;
        this.ctx = ctx;
        this.main = main;
        this.wav = wav;
        this.seconds = seconds;
        this.done = done;
    }

    static void run(Context ctx, Handler main, File wav, double seconds, Done done) {
        run(ctx, main, wav, seconds, 0, done);
    }

    static void run(Context ctx, Handler main, File wav, double seconds, int variant, Done done) {
        new Transcriber(ctx, main, wav, seconds, variant, done).next(null);
    }

    /** Starts the next engine, or reports the last error when none is left. */
    private void next(String lastError) {
        release();
        text.setLength(0);
        attempt++;
        if (attempt == 1) {
            J.log("transcribe_engines", "on_device", SpeechRecognizer.isOnDeviceRecognitionAvailable(ctx),
                    "default", SpeechRecognizer.isRecognitionAvailable(ctx));
        }
        if (attempt == 1 && SpeechRecognizer.isOnDeviceRecognitionAvailable(ctx)) {
            engine = "on-device";
            recognizer = SpeechRecognizer.createOnDeviceSpeechRecognizer(ctx);
        } else if (attempt <= 2 && SpeechRecognizer.isRecognitionAvailable(ctx)) {
            attempt = 2;
            engine = "default";
            recognizer = SpeechRecognizer.createSpeechRecognizer(ctx);
        } else {
            finish(null, lastError != null ? lastError : "no speech recognizer on this phone");
            return;
        }
        final int mine = attempt;
        long timeoutMs = Math.max(60000L, (long) (seconds * 3000) + 30000L); /* the feed is real time */
        main.postDelayed(() -> {
            if (!finished && attempt == mine) {
                J.log("transcribe_timeout", "engine", engine, "chars", text.length());
                if (text.length() > 0) finish(text.toString(), null);
                else next("timed out");
            }
        }, timeoutMs);
        try {
            ParcelFileDescriptor[] pipe = ParcelFileDescriptor.createPipe();
            Intent i = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH);
            i.putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM);
            i.putExtra(RecognizerIntent.EXTRA_LANGUAGE, "en-US");
            if ((variant & 8) == 0) i.putExtra(RecognizerIntent.EXTRA_PREFER_OFFLINE, true);
            i.putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE, pipe[0]);
            i.putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_CHANNEL_COUNT, 1);
            i.putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_ENCODING, AudioFormat.ENCODING_PCM_16BIT);
            i.putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_SAMPLING_RATE, WavRecorder.RATE);
            if ((variant & 1) == 0) {
                i.putExtra(RecognizerIntent.EXTRA_SEGMENTED_SESSION, RecognizerIntent.EXTRA_AUDIO_SOURCE);
            }
            if ((variant & 4) == 0) {
                i.putExtra(RecognizerIntent.EXTRA_ENABLE_FORMATTING, RecognizerIntent.FORMATTING_OPTIMIZE_QUALITY);
            }
            recognizer.setRecognitionListener(new Listener(mine));
            recognizer.startListening(i);
            /* startListening is asynchronous: the read end must stay open until the service has
             * its copy, so it is closed only in release(). */
            source = pipe[0];
            feed(pipe[1]);
            J.log("transcribe_start", "engine", engine, "seconds", seconds, "variant", variant);
        } catch (IOException | RuntimeException e) {
            next(engine + ": " + e);
        }
    }

    private void feed(final ParcelFileDescriptor sink) {
        new Thread(() -> {
            try (InputStream in = new FileInputStream(wav);
                 OutputStream out = new ParcelFileDescriptor.AutoCloseOutputStream(sink)) {
                long skipped = in.skip(44);
                if (skipped != 44) throw new IOException("short WAV");
                byte[] buf = new byte[6400];
                int n;
                long t0 = System.nanoTime();
                long sent = 0;
                while ((n = in.read(buf)) > 0) {
                    out.write(buf, 0, n);
                    sent += n;
                    if ((variant & 2) == 0) { /* real time: 32000 bytes/s */
                        long rate = (variant & 16) != 0 ? 4 * 32000L : 32000L;
                        long ahead = sent * 1000L / rate - (System.nanoTime() - t0) / 1000000L;
                        if (ahead > 0) Thread.sleep(ahead);
                    }
                }
                J.log("transcribe_fed", "bytes", sent);
            } catch (IOException | InterruptedException e) {
                J.log("transcribe_feed_error", "error", e.toString());
            }
        }, "journal-feed").start();
    }

    private void add(Bundle results) {
        if (results == null) return;
        ArrayList<String> r = results.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION);
        if (r == null || r.isEmpty() || r.get(0).trim().isEmpty()) return;
        if (text.length() > 0) text.append(' ');
        text.append(r.get(0).trim());
    }

    private void finish(String result, String error) {
        if (finished) return;
        finished = true;
        release();
        J.log("transcribe_done", "engine", engine, "chars", result == null ? 0 : result.length(),
                "error", error);
        done.done(result, engine, error);
    }

    private void release() {
        if (source != null) {
            try {
                source.close();
            } catch (IOException ignored) {
                // already closed
            }
            source = null;
        }
        if (recognizer != null) {
            try {
                recognizer.destroy();
            } catch (RuntimeException ignored) {
                // already gone
            }
            recognizer = null;
        }
    }

    private final class Listener implements RecognitionListener {
        private final int mine;

        Listener(int mine) { this.mine = mine; }

        private boolean stale() { return finished || attempt != mine; }

        @Override public void onSegmentResults(Bundle segment) { if (!stale()) add(segment); }

        @Override public void onEndOfSegmentedSession() { if (!stale()) finish(text.toString(), null); }

        @Override
        public void onResults(Bundle results) {
            if (stale()) return;
            add(results);
            finish(text.toString(), null);
        }

        @Override
        public void onError(int error) {
            if (stale()) return;
            J.log("transcribe_error", "engine", engine, "code", error, "chars", text.length());
            if (text.length() > 0) {
                finish(text.toString(), null);
            } else if (error == SpeechRecognizer.ERROR_NO_MATCH
                    || error == SpeechRecognizer.ERROR_SPEECH_TIMEOUT) {
                finish("", null); /* heard nothing */
            } else {
                final String why = engine + " error " + error;
                main.post(() -> next(why));
            }
        }

        @Override public void onReadyForSpeech(Bundle params) {}
        @Override public void onBeginningOfSpeech() {}
        @Override public void onRmsChanged(float rmsdB) {}
        @Override public void onBufferReceived(byte[] buffer) {}
        @Override public void onEndOfSpeech() {}
        @Override public void onPartialResults(Bundle partialResults) {}
        @Override public void onEvent(int eventType, Bundle params) {}
    }
}
