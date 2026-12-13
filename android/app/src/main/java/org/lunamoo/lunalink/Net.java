package org.lunamoo.lunalink;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;

/** HTTPS for the assistant: native code builds the requests and reads the replies, this only moves bytes. */
final class Net {
    private Net() {}

    /**
     * Called from native code on a worker thread. headers: name, value, name, value, ...
     * Returns 4 bytes of HTTP status (big endian) then the body; status 0 means no answer and the body is the reason.
     */
    static byte[] request(String url, String[] headers, byte[] body) {
        HttpURLConnection c = null;
        try {
            c = (HttpURLConnection) new URL(url).openConnection();
            c.setConnectTimeout(15000);
            c.setReadTimeout(60000);
            for (int i = 0; i + 1 < headers.length; i += 2) c.setRequestProperty(headers[i], headers[i + 1]);
            if (body != null) {
                c.setRequestMethod("POST");
                c.setDoOutput(true);
                c.setFixedLengthStreamingMode(body.length);
                try (OutputStream o = c.getOutputStream()) {
                    o.write(body);
                }
            }
            int status = c.getResponseCode();
            InputStream in = status >= 400 ? c.getErrorStream() : c.getInputStream();
            return withStatus(status, in == null ? new byte[0] : readAll(in));
        } catch (Exception e) {
            String why = e.getClass().getSimpleName() + (e.getMessage() != null ? ": " + e.getMessage() : "");
            return withStatus(0, why.getBytes(StandardCharsets.UTF_8));
        } finally {
            if (c != null) c.disconnect();
        }
    }

    private static byte[] readAll(InputStream in) throws java.io.IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[16384];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        in.close();
        return out.toByteArray();
    }

    private static byte[] withStatus(int status, byte[] body) {
        byte[] r = new byte[4 + body.length];
        r[0] = (byte) (status >>> 24);
        r[1] = (byte) (status >>> 16);
        r[2] = (byte) (status >>> 8);
        r[3] = (byte) status;
        System.arraycopy(body, 0, r, 4, body.length);
        return r;
    }
}
