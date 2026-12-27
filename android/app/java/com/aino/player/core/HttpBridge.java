package com.aino.player.core;

import java.io.*;
import java.util.*;
import java.util.concurrent.TimeUnit;
import okhttp3.*;

final class HttpBridgeResponse {
    int status;
    byte[] body;
    String contentType, finalUrl, error, contentRange, location;
    String[] setCookies, headers;
}

public final class HttpBridge {
    private static final OkHttpClient client = new OkHttpClient();
    public static void cancelAll() { client.dispatcher().cancelAll(); }
    private static native boolean chunk(byte[] bytes, int count, long length);

    // Runs on the calling player worker. Audio goes straight into its file/sink.
    public static HttpBridgeResponse execute(String method, String url, String[] headers, byte[] body,
            int timeout, boolean follow, int limit, boolean protect, boolean stream) {
        HttpBridgeResponse result = new HttpBridgeResponse();
        try {
            int ms = Math.max(100, Math.min(60000, timeout));
            OkHttpClient transport = client.newBuilder()
                .connectTimeout(ms, TimeUnit.MILLISECONDS).readTimeout(ms, TimeUnit.MILLISECONDS)
                .writeTimeout(ms, TimeUnit.MILLISECONDS).callTimeout(stream ? 0 : ms + 5000, TimeUnit.MILLISECONDS)
                .followRedirects(follow && !protect).followSslRedirects(follow && !protect).build();
            Request.Builder request = new Request.Builder().url(url).header("User-Agent", "Aino Player");
            MediaType media = null;
            for (String line : headers) {
                int colon = line.indexOf(':');
                if (colon <= 0) continue;
                String name = line.substring(0, colon), value = line.substring(colon + 1).trim();
                if ("Content-Type".equalsIgnoreCase(name)) media = MediaType.parse(value);
                if ("User-Agent".equalsIgnoreCase(name)) request.header(name, value);
                else request.addHeader(name, value);
            }
            boolean payload = body.length != 0 || Arrays.asList("POST","PUT","PATCH","PROPPATCH","REPORT").contains(method);
            request.method(method, payload ? RequestBody.create(body, media) : null);
            try (Response response = transport.newCall(request.build()).execute()) {
                result.status = response.code();
                result.contentType = response.header("Content-Type");
                result.finalUrl = response.request().url().toString();
                result.contentRange = response.header("Content-Range");
                result.location = response.header("Location");
                result.setCookies = response.headers("Set-Cookie").toArray(new String[0]);
                Headers fields = response.headers();
                result.headers = new String[fields.size()];
                for (int i = 0; i < fields.size(); ++i)
                    result.headers[i] = fields.name(i).toLowerCase(Locale.ROOT) + ":" + fields.value(i);
                ResponseBody data = response.body();
                if (data == null) return result;
                boolean audio = stream && (response.code() == 200 || response.code() == 206);
                InputStream input = data.byteStream();
                ByteArrayOutputStream output = new ByteArrayOutputStream();
                long length = data.contentLength(), received = 0;
                byte[] buf = new byte[16384];
                while (audio || received < limit) {
                    int count = input.read(buf, 0, audio ? buf.length : (int)Math.min(buf.length, limit - received));
                    if (count < 0) break;
                    if (audio) {
                        if (!chunk(buf, count, length)) throw new IOException("传输已停止");
                    } else output.write(buf, 0, count);
                    received += count;
                }
                if (audio && (received == 0 || (length >= 0 && received != length)))
                    throw new IOException("音频传输不完整");
                result.body = output.toByteArray();
            }
        } catch (Exception e) {
            result.error = e.toString();
        }
        return result;
    }
}
