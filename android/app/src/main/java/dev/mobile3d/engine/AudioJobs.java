package dev.mobile3d.engine;

import android.content.Context;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.net.Uri;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.List;

/**
 * Звук: перевод любого аудиофайла (mp3, m4a, ogg, wav...) или звуковой дорожки видео в WAV (16 бит, 1-2 канала),
 * который читает движок, и подмешивание готового звука сцены в MP4 при экспорте (AAC).
 * Всё работает в фоновом потоке; движок получает строки через VideoJobs.Sink в том же формате, что и разбор видео.
 */
final class AudioJobs {
    private AudioJobs() { }

    static final int MAX_SECONDS_MUSIC = 300;

    private static String line(String kind, int purpose, String a, String b) {
        return kind + "\t" + purpose + "\t" + a + (b == null ? "" : "\t" + b);
    }

    // ---------------- файл -> WAV ----------------

    /** Звук или музыка, выбранные пользователем (purpose 2). */
    static void decodeToWav(Context ctx, Uri uri, String label, File out, VideoJobs.Sink sink) {
        final int purpose = VideoJobs.PURPOSE_AUDIO;
        try {
            // WAV копируем как есть: быстрее и без потерь (движок сам приведёт частоту)
            if (isWav(ctx, uri)) {
                try (InputStream in = ctx.getContentResolver().openInputStream(uri); OutputStream os = new FileOutputStream(out)) {
                    if (in == null) { sink.post(line("err", purpose, "Не удалось открыть файл", null)); return; }
                    byte[] buf = new byte[1 << 16];
                    long total = 0;
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        total += n;
                        if (total > 220L * 1024 * 1024) { sink.post(line("err", purpose, "WAV больше 220 МБ", null)); out.delete(); return; }
                        os.write(buf, 0, n);
                    }
                }
                sink.post(line("ok", purpose, out.getAbsolutePath(), label));
                return;
            }
            String err = decode(ctx, uri, out, MAX_SECONDS_MUSIC, sink, purpose);
            if (err != null) { out.delete(); sink.post(line("err", purpose, err, null)); return; }
            sink.post(line("ok", purpose, out.getAbsolutePath(), label));
        } catch (Throwable e) {
            out.delete();
            sink.post(line("err", purpose, "Не удалось прочитать звук: " + e.getMessage(), null));
        }
    }

    /** Звуковая дорожка видео -> WAV рядом с пакетом кадров. Тихо возвращает false, если звука нет. */
    static boolean extractToWav(Context ctx, Uri uri, File out, int maxSeconds) {
        try {
            String err = decode(ctx, uri, out, maxSeconds, null, VideoJobs.PURPOSE_SCREEN);
            if (err != null) { out.delete(); return false; }
            return true;
        } catch (Throwable e) {
            out.delete();
            return false;
        }
    }

    private static boolean isWav(Context ctx, Uri uri) {
        try (InputStream in = ctx.getContentResolver().openInputStream(uri)) {
            if (in == null) return false;
            byte[] h = new byte[12];
            int got = 0;
            while (got < 12) {
                int n = in.read(h, got, 12 - got);
                if (n <= 0) break;
                got += n;
            }
            return got == 12 && h[0] == 'R' && h[1] == 'I' && h[2] == 'F' && h[3] == 'F' && h[8] == 'W' && h[9] == 'A' && h[10] == 'V' && h[11] == 'E';
        } catch (Throwable e) {
            return false;
        }
    }

    /** Возвращает текст ошибки или null, если всё получилось. */
    private static String decode(Context ctx, Uri uri, File out, int maxSeconds, VideoJobs.Sink sink, int purpose) throws Exception {
        MediaExtractor ex = new MediaExtractor();
        MediaCodec codec = null;
        RandomAccessFile f = null;
        try {
            ex.setDataSource(ctx, uri, null);
            int track = -1;
            MediaFormat fmt = null;
            for (int i = 0; i < ex.getTrackCount(); i++) {
                MediaFormat tf = ex.getTrackFormat(i);
                String mime = tf.getString(MediaFormat.KEY_MIME);
                if (mime != null && mime.startsWith("audio/")) { track = i; fmt = tf; break; }
            }
            if (track < 0 || fmt == null) return "В файле нет звука";
            ex.selectTrack(track);
            String mime = fmt.getString(MediaFormat.KEY_MIME);
            codec = MediaCodec.createDecoderByType(mime);
            codec.configure(fmt, null, null, 0);
            codec.start();
            long durUs = fmt.containsKey(MediaFormat.KEY_DURATION) ? fmt.getLong(MediaFormat.KEY_DURATION) : 0;
            final long maxUs = maxSeconds * 1000000L;
            int rate = fmt.containsKey(MediaFormat.KEY_SAMPLE_RATE) ? fmt.getInteger(MediaFormat.KEY_SAMPLE_RATE) : 44100;
            int srcCh = fmt.containsKey(MediaFormat.KEY_CHANNEL_COUNT) ? fmt.getInteger(MediaFormat.KEY_CHANNEL_COUNT) : 2;
            int enc = 2;  // ENCODING_PCM_16BIT
            f = new RandomAccessFile(out, "rw");
            f.setLength(0);
            f.write(new byte[44]);
            long dataBytes = 0;
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            boolean inDone = false, outDone = false;
            long lastProgress = System.currentTimeMillis(), lastPost = 0;
            byte[] chunk = new byte[1 << 16];
            int idleLoops = 0;
            while (!outDone) {
                boolean worked = false;
                if (!inDone) {
                    int ii = codec.dequeueInputBuffer(10000);
                    if (ii >= 0) {
                        ByteBuffer ib = codec.getInputBuffer(ii);
                        int n = ib == null ? -1 : ex.readSampleData(ib, 0);
                        long ts = ex.getSampleTime();
                        if (n < 0 || ts > maxUs) {
                            codec.queueInputBuffer(ii, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                            inDone = true;
                        } else {
                            codec.queueInputBuffer(ii, 0, n, ts, 0);
                            ex.advance();
                        }
                        worked = true;
                    }
                }
                int oi = codec.dequeueOutputBuffer(info, 10000);
                if (oi == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    MediaFormat of = codec.getOutputFormat();
                    if (of.containsKey(MediaFormat.KEY_SAMPLE_RATE)) rate = of.getInteger(MediaFormat.KEY_SAMPLE_RATE);
                    if (of.containsKey(MediaFormat.KEY_CHANNEL_COUNT)) srcCh = of.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
                    enc = of.containsKey("pcm-encoding") ? of.getInteger("pcm-encoding") : 2;
                    worked = true;
                } else if (oi >= 0) {
                    ByteBuffer ob = codec.getOutputBuffer(oi);
                    if (ob != null && info.size > 0) {
                        ob.position(info.offset);
                        ob.limit(info.offset + info.size);
                        ob.order(ByteOrder.LITTLE_ENDIAN);
                        dataBytes += writePcm(f, ob, enc, srcCh, chunk);
                        if (dataBytes > 230L * 1024 * 1024) { codec.releaseOutputBuffer(oi, false); return "Звук слишком длинный"; }
                    }
                    codec.releaseOutputBuffer(oi, false);
                    if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) outDone = true;
                    worked = true;
                    if (sink != null && durUs > 0) {
                        long now = System.currentTimeMillis();
                        if (now - lastPost > 250) {
                            lastPost = now;
                            long cur = Math.min(info.presentationTimeUs, Math.min(durUs, maxUs));
                            int pct = (int) (cur * 100 / Math.max(1, Math.min(durUs, maxUs)));
                            sink.post(line("prog", purpose, String.valueOf(Math.max(0, Math.min(99, pct))), "Перевожу звук…"));
                        }
                    }
                }
                if (worked) { lastProgress = System.currentTimeMillis(); idleLoops = 0; }
                else if (++idleLoops > 50 && System.currentTimeMillis() - lastProgress > 15000) return "Декодер звука завис";
            }
            if (dataBytes <= 0) return "Не удалось получить звук из файла";
            int ch = Math.min(2, Math.max(1, srcCh));
            ByteBuffer hd = ByteBuffer.allocate(44).order(ByteOrder.LITTLE_ENDIAN);
            hd.put(new byte[]{'R', 'I', 'F', 'F'}).putInt((int) (36 + dataBytes)).put(new byte[]{'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
            hd.putInt(16).putShort((short) 1).putShort((short) ch).putInt(rate).putInt(rate * ch * 2).putShort((short) (ch * 2)).putShort((short) 16);
            hd.put(new byte[]{'d', 'a', 't', 'a'}).putInt((int) dataBytes);
            f.seek(0);
            f.write(hd.array());
            return null;
        } finally {
            try { if (f != null) f.close(); } catch (Throwable ignored) { }
            try { if (codec != null) { codec.stop(); codec.release(); } } catch (Throwable ignored) { }
            try { ex.release(); } catch (Throwable ignored) { }
        }
    }

    /** Кусок PCM от декодера -> 16 бит, не больше двух каналов (лишние отбрасываются). Возвращает число записанных байт. */
    private static long writePcm(RandomAccessFile f, ByteBuffer ob, int enc, int srcCh, byte[] scratch) throws java.io.IOException {
        int bps = enc == 4 ? 4 : (enc == 3 ? 1 : 2);
        int frameBytes = bps * Math.max(1, srcCh);
        int frames = ob.remaining() / frameBytes;
        int outCh = Math.min(2, Math.max(1, srcCh));
        long written = 0;
        int pos = 0;
        for (int fr = 0; fr < frames; fr++) {
            for (int c = 0; c < outCh; c++) {
                int p = ob.position() + fr * frameBytes + c * bps;
                short s;
                if (enc == 4) {
                    float v = ob.getFloat(p);
                    v = Math.max(-1f, Math.min(1f, v));
                    s = (short) Math.round(v * 32767f);
                } else if (enc == 3) {
                    s = (short) (((ob.get(p) & 255) - 128) << 8);
                } else {
                    s = ob.getShort(p);
                }
                scratch[pos++] = (byte) (s & 255);
                scratch[pos++] = (byte) ((s >> 8) & 255);
                if (pos >= scratch.length - 4) { f.write(scratch, 0, pos); written += pos; pos = 0; }
            }
        }
        if (pos > 0) { f.write(scratch, 0, pos); written += pos; }
        return written;
    }

    // ---------------- WAV сцены -> AAC и вклейка в MP4 ----------------

    /** Берёт видео без звука и WAV (16 бит, стерео) и пишет MP4 с видеодорожкой без перекодирования и звуком AAC. */
    static boolean muxIntoVideo(File video, File wav, File outMp4) {
        RandomAccessFile f = null;
        MediaCodec enc = null;
        MediaExtractor vx = new MediaExtractor();
        MediaMuxer mux = null;
        boolean muxStarted = false;
        try {
            f = new RandomAccessFile(wav, "r");
            byte[] h = new byte[44];
            f.readFully(h);
            ByteBuffer hb = ByteBuffer.wrap(h).order(ByteOrder.LITTLE_ENDIAN);
            int ch = hb.getShort(22), rate = hb.getInt(24);
            long dataLen = hb.getInt(40) & 0xFFFFFFFFL;
            if (ch < 1 || ch > 2 || rate < 8000 || dataLen <= 0) return false;
            long remain = f.length() - 44;
            if (dataLen > remain) dataLen = remain;

            MediaFormat af = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, rate, ch);
            af.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC);
            af.setInteger(MediaFormat.KEY_BIT_RATE, 160000);
            af.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 1 << 16);
            enc = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC);
            enc.configure(af, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            enc.start();

            List<byte[]> chunks = new ArrayList<>();
            List<long[]> meta = new ArrayList<>();  // pts, flags
            MediaFormat outFmt = null;
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            final int frameBytes = 2 * ch;
            long fed = 0;  // байт отдано
            boolean inDone = false, outDone = false;
            byte[] tmp = new byte[1 << 16];
            long lastWork = System.currentTimeMillis();
            while (!outDone) {
                boolean worked = false;
                if (!inDone) {
                    int ii = enc.dequeueInputBuffer(10000);
                    if (ii >= 0) {
                        ByteBuffer ib = enc.getInputBuffer(ii);
                        long left = dataLen - fed;
                        int want = (int) Math.min(Math.min(left, (long) ib.capacity()), tmp.length);
                        want -= want % frameBytes;
                        long pts = fed / frameBytes * 1000000L / rate;
                        if (want <= 0) {
                            enc.queueInputBuffer(ii, 0, 0, pts, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                            inDone = true;
                        } else {
                            f.readFully(tmp, 0, want);
                            ib.clear();
                            ib.put(tmp, 0, want);
                            enc.queueInputBuffer(ii, 0, want, pts, 0);
                            fed += want;
                        }
                        worked = true;
                    }
                }
                int oi = enc.dequeueOutputBuffer(info, 10000);
                if (oi == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    outFmt = enc.getOutputFormat();
                    worked = true;
                } else if (oi >= 0) {
                    ByteBuffer ob = enc.getOutputBuffer(oi);
                    if (ob != null && info.size > 0 && (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                        byte[] c = new byte[info.size];
                        ob.position(info.offset);
                        ob.limit(info.offset + info.size);
                        ob.get(c);
                        chunks.add(c);
                        meta.add(new long[]{info.presentationTimeUs, info.flags});
                    }
                    enc.releaseOutputBuffer(oi, false);
                    if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) outDone = true;
                    worked = true;
                }
                if (worked) lastWork = System.currentTimeMillis();
                else if (System.currentTimeMillis() - lastWork > 20000) return false;
            }
            if (outFmt == null || chunks.isEmpty()) return false;

            vx.setDataSource(video.getAbsolutePath());
            int vi = -1;
            MediaFormat vf = null;
            for (int i = 0; i < vx.getTrackCount(); i++) {
                MediaFormat tf = vx.getTrackFormat(i);
                String mime = tf.getString(MediaFormat.KEY_MIME);
                if (mime != null && mime.startsWith("video/")) { vi = i; vf = tf; break; }
            }
            if (vi < 0) return false;
            vx.selectTrack(vi);
            if (outMp4.exists()) outMp4.delete();
            mux = new MediaMuxer(outMp4.getAbsolutePath(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);
            int vt = mux.addTrack(vf);
            int at = mux.addTrack(outFmt);
            mux.start();
            muxStarted = true;
            int cap = vf.containsKey(MediaFormat.KEY_MAX_INPUT_SIZE) ? Math.max(vf.getInteger(MediaFormat.KEY_MAX_INPUT_SIZE), 1 << 20) : (8 << 20);
            ByteBuffer vb = ByteBuffer.allocate(cap);
            MediaCodec.BufferInfo bi = new MediaCodec.BufferInfo();
            int ai = 0;
            while (true) {
                vb.clear();
                int n = vx.readSampleData(vb, 0);
                if (n < 0) break;
                long vts = vx.getSampleTime();
                // вперемешку по времени: сначала звук, который раньше этого кадра
                while (ai < chunks.size() && meta.get(ai)[0] <= vts) {
                    byte[] c = chunks.get(ai);
                    bi.set(0, c.length, meta.get(ai)[0], (int) meta.get(ai)[1]);
                    mux.writeSampleData(at, ByteBuffer.wrap(c), bi);
                    ai++;
                }
                int fl = (vx.getSampleFlags() & MediaExtractor.SAMPLE_FLAG_SYNC) != 0 ? MediaCodec.BUFFER_FLAG_KEY_FRAME : 0;
                bi.set(0, n, vts, fl);
                mux.writeSampleData(vt, vb, bi);
                vx.advance();
            }
            while (ai < chunks.size()) {
                byte[] c = chunks.get(ai);
                bi.set(0, c.length, meta.get(ai)[0], (int) meta.get(ai)[1]);
                mux.writeSampleData(at, ByteBuffer.wrap(c), bi);
                ai++;
            }
            mux.stop();
            muxStarted = false;
            return true;
        } catch (Throwable e) {
            android.util.Log.e("PrismLab", "audio mux failed", e);
            return false;
        } finally {
            try { if (f != null) f.close(); } catch (Throwable ignored) { }
            try { if (enc != null) { enc.stop(); enc.release(); } } catch (Throwable ignored) { }
            try { vx.release(); } catch (Throwable ignored) { }
            try { if (mux != null) { if (muxStarted) mux.stop(); mux.release(); } } catch (Throwable ignored) { }
        }
    }
}
