package dev.mobile3d.engine;

import android.content.Context;
import android.graphics.Bitmap;
import android.media.Image;
import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.net.Uri;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayDeque;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;

/**
 * Видео-референс для вьюпорта: аппаратный декодер MediaCodec (без FFmpeg) разбирает видео на кадры с родной
 * частотой, до 720p, и пишет пакет .pvid (JPEG-кадры). Сжатие кадров идёт в нескольких потоках, поэтому
 * декодер не ждёт. Дальше нативный код держит весь пакет в RAM и распаковывает окно кадров вокруг текущего.
 * Не проверялось на устройстве: если декодер видео не запустится, придёт сообщение об ошибке.
 */
final class VideoRefJob {
    private static final int MAX_SIDE = 1280;     // 720p
    private static final int MAX_SECONDS = 60;
    private static final int MAX_FRAMES = 2400;

    private VideoRefJob() { }

    static void pack(Context ctx, Uri uri, String label, File out, VideoJobs.Sink sink) {
        MediaExtractor ex = new MediaExtractor();
        MediaCodec codec = null;
        ExecutorService pool = null;
        File tmp = new File(out.getParentFile(), out.getName() + ".part");
        try {
            ex.setDataSource(ctx, uri, null);
            int track = -1;
            MediaFormat fmt = null;
            for (int i = 0; i < ex.getTrackCount(); i++) {
                MediaFormat f = ex.getTrackFormat(i);
                String mime = f.getString(MediaFormat.KEY_MIME);
                if (mime != null && mime.startsWith("video/")) { track = i; fmt = f; break; }
            }
            if (track < 0 || fmt == null) { sink.post(VideoJobs.line("err", VideoJobs.PURPOSE_VIDEOREF, "В файле нет видео", null)); return; }
            ex.selectTrack(track);
            int srcW = fmt.getInteger(MediaFormat.KEY_WIDTH), srcH = fmt.getInteger(MediaFormat.KEY_HEIGHT);
            int rot = fmt.containsKey("rotation-degrees") ? fmt.getInteger("rotation-degrees") : 0;
            rot = ((rot % 360) + 360) % 360;
            boolean swap = rot == 90 || rot == 270;
            int dispW = swap ? srcH : srcW, dispH = swap ? srcW : srcH;
            float k = Math.min(1f, MAX_SIDE / (float) Math.max(dispW, dispH));
            final int dw = Math.max(2, Math.round(dispW * k) & ~1), dh = Math.max(2, Math.round(dispH * k) & ~1);
            double fps = 30.0;
            try {
                if (fmt.containsKey(MediaFormat.KEY_FRAME_RATE)) {
                    try { fps = fmt.getInteger(MediaFormat.KEY_FRAME_RATE); } catch (Throwable t) { fps = fmt.getFloat(MediaFormat.KEY_FRAME_RATE); }
                }
            } catch (Throwable ignored) { }
            if (!(fps >= 1.0 && fps <= 240.0)) fps = 30.0;
            long durUs = fmt.containsKey(MediaFormat.KEY_DURATION) ? fmt.getLong(MediaFormat.KEY_DURATION) : 0;
            long limitUs = MAX_SECONDS * 1000000L;

            codec = MediaCodec.createDecoderByType(fmt.getString(MediaFormat.KEY_MIME));  // система сама берёт аппаратный декодер
            codec.configure(fmt, null, null, 0);
            codec.start();

            int threads = Math.max(1, Math.min(4, Runtime.getRuntime().availableProcessors() - 1));
            pool = Executors.newFixedThreadPool(threads);
            ArrayDeque<Future<byte[]>> queue = new ArrayDeque<>();
            long[] off = new long[MAX_FRAMES + 2];
            int done = 0;
            final int fRot = rot;

            try (RandomAccessFile f = new RandomAccessFile(tmp, "rw")) {
                f.setLength(0);
                f.write(new byte[36]);
                MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
                boolean inEos = false, outEos = false;
                long lastProg = 0;
                while (!outEos && done + queue.size() < MAX_FRAMES) {
                    if (!inEos) {
                        int ii = codec.dequeueInputBuffer(5000);
                        if (ii >= 0) {
                            ByteBuffer ib = codec.getInputBuffer(ii);
                            int n = ib == null ? -1 : ex.readSampleData(ib, 0);
                            long ts = ex.getSampleTime();
                            if (n < 0 || ts > limitUs) {
                                codec.queueInputBuffer(ii, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                                inEos = true;
                            } else {
                                codec.queueInputBuffer(ii, 0, n, ts, 0);
                                ex.advance();
                            }
                        }
                    }
                    int oi = codec.dequeueOutputBuffer(info, 5000);
                    if (oi >= 0) {
                        if (info.size > 0 && (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                            Image img = codec.getOutputImage(oi);
                            if (img != null) {
                                final int[] px = toArgb(img, dw, dh, fRot);
                                img.close();
                                queue.add(pool.submit(() -> jpeg(px, dw, dh)));
                            }
                        }
                        if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) outEos = true;
                        codec.releaseOutputBuffer(oi, false);
                    }
                    while (queue.size() > threads * 6) { off[done] = f.getFilePointer(); f.write(queue.poll().get()); done++; }
                    long now = System.currentTimeMillis();
                    if (now - lastProg > 300) {
                        lastProg = now;
                        long t = ex.getSampleTime();
                        int pct = durUs > 0 && t >= 0 ? (int) Math.min(95, t * 100 / Math.min(durUs, limitUs)) : 50;
                        sink.post(VideoJobs.line("prog", VideoJobs.PURPOSE_VIDEOREF, String.valueOf(pct), "Кадров: " + (done + queue.size())));
                    }
                }
                while (!queue.isEmpty()) { off[done] = f.getFilePointer(); f.write(queue.poll().get()); done++; }
                if (done == 0) { tmp.delete(); sink.post(VideoJobs.line("err", VideoJobs.PURPOSE_VIDEOREF, "Не удалось получить кадры видео", null)); return; }
                off[done] = f.getFilePointer();
                long idxOff = f.getFilePointer();
                ByteBuffer tb = ByteBuffer.allocate((done + 1) * 8).order(ByteOrder.LITTLE_ENDIAN);
                for (int i = 0; i <= done; i++) tb.putLong(off[i]);
                f.write(tb.array());
                ByteBuffer hd = ByteBuffer.allocate(36).order(ByteOrder.LITTLE_ENDIAN);
                hd.put((byte) 'P').put((byte) 'V').put((byte) 'I').put((byte) 'D');
                VideoJobs.le32(hd, 1); VideoJobs.le32(hd, 1); VideoJobs.le32(hd, done);
                VideoJobs.le32(hd, Math.round(fps * 1000.0)); VideoJobs.le32(hd, dw); VideoJobs.le32(hd, dh);
                hd.putLong(idxOff);
                f.seek(0);
                f.write(hd.array());
            }
            if (out.exists() && !out.delete()) { /* заменим переименованием */ }
            if (!tmp.renameTo(out)) { sink.post(VideoJobs.line("err", VideoJobs.PURPOSE_VIDEOREF, "Не удалось сохранить кадры видео", null)); return; }
            sink.post(VideoJobs.line("ok", VideoJobs.PURPOSE_VIDEOREF, out.getAbsolutePath(), label));
        } catch (Throwable e) {
            tmp.delete();
            sink.post(VideoJobs.line("err", VideoJobs.PURPOSE_VIDEOREF, "Не удалось разобрать видео: " + e, null));
        } finally {
            try { if (codec != null) { codec.stop(); codec.release(); } } catch (Throwable ignored) { }
            try { ex.release(); } catch (Throwable ignored) { }
            if (pool != null) pool.shutdownNow();
        }
    }

    private static byte[] jpeg(int[] px, int w, int h) throws IOException {
        Bitmap bm = Bitmap.createBitmap(px, w, h, Bitmap.Config.ARGB_8888);
        ByteArrayOutputStream bo = new ByteArrayOutputStream(1 << 17);
        bm.compress(Bitmap.CompressFormat.JPEG, 88, bo);
        bm.recycle();
        return bo.toByteArray();
    }

    /** YUV_420_888 -> ARGB с уменьшением и поворотом. BT.709, ограниченный диапазон. */
    private static int[] toArgb(Image img, int dw, int dh, int rot) {
        android.graphics.Rect crop = img.getCropRect();
        int cw = crop.width(), ch = crop.height();
        Image.Plane[] pl = img.getPlanes();
        ByteBuffer yb = pl[0].getBuffer(), ub = pl[1].getBuffer(), vb = pl[2].getBuffer();
        int ys = pl[0].getRowStride(), yp = pl[0].getPixelStride();
        int us = pl[1].getRowStride(), up = pl[1].getPixelStride();
        int vs = pl[2].getRowStride(), vp = pl[2].getPixelStride();
        int[] out = new int[dw * dh];
        for (int y = 0; y < dh; y++) {
            float v = (y + 0.5f) / dh;
            for (int x = 0; x < dw; x++) {
                float u = (x + 0.5f) / dw;
                float su, sv;
                switch (rot) {
                    case 90: su = v; sv = 1f - u; break;
                    case 180: su = 1f - u; sv = 1f - v; break;
                    case 270: su = 1f - v; sv = u; break;
                    default: su = u; sv = v;
                }
                int sx = Math.min(cw - 1, Math.max(0, (int) (su * cw))) + crop.left;
                int sy = Math.min(ch - 1, Math.max(0, (int) (sv * ch))) + crop.top;
                int Y = yb.get(sy * ys + sx * yp) & 0xFF;
                int U = (ub.get((sy >> 1) * us + (sx >> 1) * up) & 0xFF) - 128;
                int V = (vb.get((sy >> 1) * vs + (sx >> 1) * vp) & 0xFF) - 128;
                float yy = 1.164f * (Y - 16);
                int r = clamp((int) (yy + 1.793f * V));
                int g = clamp((int) (yy - 0.213f * U - 0.533f * V));
                int b = clamp((int) (yy + 2.112f * U));
                out[y * dw + x] = 0xFF000000 | (r << 16) | (g << 8) | b;
            }
        }
        return out;
    }

    private static int clamp(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }
}
