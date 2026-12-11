package dev.larkbridge.journal;

import android.content.Context;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Entries wait in files/queue.jsonl until the user's Apps Script web app takes them (it only
 * appends, and ignores an id it has seen, so a retry after a lost answer is harmless).
 */
final class Uploader {
    interface Result {
        void uploaded(JSONObject entry, String docId);
    }

    private final Context ctx;
    private final File queue;
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Result result;

    Uploader(Context ctx, Result result) {
        this.ctx = ctx;
        this.result = result;
        queue = new File(ctx.getFilesDir(), "queue.jsonl");
    }

    synchronized void enqueue(JSONObject entry) {
        try (OutputStream out = new FileOutputStream(queue, true)) {
            out.write((entry.toString() + "\n").getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            J.log("queue_error", "error", e.toString());
        }
        flush();
    }

    synchronized int pending() {
        return read().size();
    }

    void flush() {
        worker.execute(this::drain);
    }

    void shutdown() {
        worker.shutdown();
    }

    private void drain() {
        String url = J.url(ctx);
        List<String> lines;
        synchronized (this) {
            lines = read();
        }
        if (lines.isEmpty()) return;
        if (url.isEmpty()) {
            J.log("upload_not_configured", "pending", lines.size());
            return;
        }
        int sent = 0;
        for (String line : lines) {
            try {
                JSONObject entry = new JSONObject(line);
                /* The web app's contract (apps-script/Code.gs): {token, entry: {id, ts, text, ...}}. */
                JSONObject body = new JSONObject();
                body.put("token", J.token(ctx));
                body.put("entry", entry);
                JSONObject answer = post(url, body.toString());
                if (!answer.optBoolean("ok")) {
                    J.log("upload_refused", "id", entry.optString("id"), "error", answer.optString("error"));
                    break;
                }
                sent++;
                J.log("uploaded", "id", entry.optString("id"), "duplicate", answer.optBoolean("duplicate"),
                        "doc", answer.optString("doc"));
                result.uploaded(entry, answer.optString("doc"));
            } catch (JSONException e) {
                J.log("queue_bad_line", "error", e.toString());
                sent++; /* drop it */
            } catch (IOException e) {
                J.log("upload_failed", "error", e.toString(), "pending", lines.size() - sent);
                break;
            }
        }
        synchronized (this) {
            List<String> now = read();
            write(now.subList(Math.min(sent, now.size()), now.size()));
        }
    }

    /** POST, then follow Apps Script's 302 to the result with GET. */
    private static JSONObject post(String url, String json) throws IOException, JSONException {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setInstanceFollowRedirects(false);
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        c.setRequestMethod("POST");
        c.setDoOutput(true);
        c.setRequestProperty("Content-Type", "application/json; charset=utf-8");
        try (OutputStream out = c.getOutputStream()) {
            out.write(json.getBytes(StandardCharsets.UTF_8));
        }
        int code = c.getResponseCode();
        for (int hops = 0; code >= 300 && code < 400 && hops < 4; hops++) {
            String next = c.getHeaderField("Location");
            c.disconnect();
            if (next == null) throw new IOException("redirect without Location");
            c = (HttpURLConnection) new URL(next).openConnection();
            c.setConnectTimeout(15000);
            c.setReadTimeout(30000);
            code = c.getResponseCode();
        }
        if (code != 200) {
            c.disconnect();
            throw new IOException("HTTP " + code);
        }
        try (InputStream in = c.getInputStream()) {
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            int n;
            while ((n = in.read(buf)) > 0) b.write(buf, 0, n);
            String body = b.toString("UTF-8").trim();
            if (!body.startsWith("{")) throw new IOException("not JSON (is the web app deployed for Anyone?)");
            return new JSONObject(body);
        } finally {
            c.disconnect();
        }
    }

    private List<String> read() {
        List<String> lines = new ArrayList<>();
        if (!queue.exists()) return lines;
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(queue),
                StandardCharsets.UTF_8))) {
            String l;
            while ((l = r.readLine()) != null) {
                if (!l.trim().isEmpty()) lines.add(l);
            }
        } catch (IOException e) {
            J.log("queue_read_error", "error", e.toString());
        }
        return lines;
    }

    private void write(List<String> lines) {
        File tmp = new File(queue.getPath() + ".tmp");
        try (OutputStream out = new FileOutputStream(tmp)) {
            for (String l : lines) out.write((l + "\n").getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            J.log("queue_write_error", "error", e.toString());
            return;
        }
        if (!tmp.renameTo(queue)) J.log("queue_write_error", "error", "rename");
    }
}
