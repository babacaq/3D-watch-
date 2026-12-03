package dev.mobile3d.engine;

import android.content.Context;
import android.graphics.Bitmap;
import android.media.MediaMetadataRetriever;
import android.net.Uri;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.List;

/**
 * Работа с видеофайлами пользователя. Идёт в фоновом потоке и сообщает о ходе работы строками
 * (формат: тип TAB назначение TAB данные), которые нативный код забирает через MainActivity.takeVideoResult():
 *   prog  назначение  процент  текст
 *   ok    назначение  путь     имя файла
 *   err   назначение  сообщение
 * Назначение: 0 - кадры для экрана/телевизора (.pvid), 1 - позы человека для R6 (.ppse).
 */
final class VideoJobs {
    interface Sink { void post(String line); }

    static final int PURPOSE_SCREEN = 0, PURPOSE_POSE = 1;
    private static final int MAX_SECONDS_SCREEN = 30, MAX_SECONDS_POSE = 20;
    private static final String POSE_MODEL = "pose_landmarker_lite.task";

    private VideoJobs() { }

    private static String line(String kind, int purpose, String a, String b) {
        return kind + "\t" + purpose + "\t" + a + (b == null ? "" : "\t" + b);
    }

    private static int num(String s, int def) {
        try { return s == null ? def : Integer.parseInt(s.trim()); } catch (Exception e) { return def; }
    }

    /** Размеры кадра после поворота и длительность. */
    private static int[] probe(MediaMetadataRetriever r) {
        int w = num(r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH), 0);
        int h = num(r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT), 0);
        int rot = num(r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_ROTATION), 0);
        int ms = num(r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION), 0);
        if (rot == 90 || rot == 270) { int t = w; w = h; h = t; }
        return new int[]{w, h, ms};
    }

    private static void le32(ByteBuffer b, long v) { b.putInt((int) v); }

    // ---------------- кадры для экрана ----------------

    static void packVideo(Context ctx, Uri uri, String label, File out, Sink sink) {
        MediaMetadataRetriever r = new MediaMetadataRetriever();
        try {
            r.setDataSource(ctx, uri);
            int[] info = probe(r);
            if (info[0] <= 0 || info[1] <= 0 || info[2] <= 0) { sink.post(line("err", PURPOSE_SCREEN, "Не удалось прочитать видео (формат не поддерживается)", null)); return; }
            final int fps = 12;
            int ms = Math.min(info[2], MAX_SECONDS_SCREEN * 1000);
            int count = Math.max(1, (int) Math.round(ms / 1000.0 * fps));
            float k = Math.min(1f, 480f / Math.max(info[0], info[1]));
            int dw = Math.max(2, Math.round(info[0] * k)), dh = Math.max(2, Math.round(info[1] * k));
            File tmp = new File(out.getParentFile(), out.getName() + ".part");
            long[] off = new long[count + 1];
            int done = 0;
            try (RandomAccessFile f = new RandomAccessFile(tmp, "rw")) {
                f.setLength(0);
                f.write(new byte[36]);  // заголовок допишем в конце
                int w0 = 0, h0 = 0;
                ByteArrayOutputStream bo = new ByteArrayOutputStream(1 << 16);
                for (int i = 0; i < count; i++) {
                    long tUs = (long) (i * 1000000.0 / fps);
                    Bitmap bm = r.getScaledFrameAtTime(tUs, MediaMetadataRetriever.OPTION_CLOSEST, dw, dh);
                    if (bm == null) bm = r.getFrameAtTime(tUs, MediaMetadataRetriever.OPTION_CLOSEST);
                    if (bm == null) {
                        if (done == 0) { sink.post(line("err", PURPOSE_SCREEN, "Не удалось получить кадры видео", null)); tmp.delete(); return; }
                        break;  // дальше кадров нет: оставляем что есть
                    }
                    if (w0 == 0) { w0 = bm.getWidth(); h0 = bm.getHeight(); }
                    if (bm.getWidth() != w0 || bm.getHeight() != h0) {
                        Bitmap s = Bitmap.createScaledBitmap(bm, w0, h0, true);
                        bm.recycle();
                        bm = s;
                    }
                    bo.reset();
                    bm.compress(Bitmap.CompressFormat.JPEG, 82, bo);
                    bm.recycle();
                    off[i] = f.getFilePointer();
                    f.write(bo.toByteArray());
                    done++;
                    if (i % 6 == 0) sink.post(line("prog", PURPOSE_SCREEN, String.valueOf(i * 100 / count), "Кадр " + (i + 1) + " из " + count));
                }
                off[done] = f.getFilePointer();
                long idxOff = f.getFilePointer();
                ByteBuffer tb = ByteBuffer.allocate((done + 1) * 8).order(ByteOrder.LITTLE_ENDIAN);
                for (int i = 0; i <= done; i++) tb.putLong(off[i]);
                f.write(tb.array());
                ByteBuffer hd = ByteBuffer.allocate(36).order(ByteOrder.LITTLE_ENDIAN);
                hd.put((byte) 'P').put((byte) 'V').put((byte) 'I').put((byte) 'D');
                le32(hd, 1); le32(hd, 1); le32(hd, done); le32(hd, fps * 1000L); le32(hd, w0); le32(hd, h0);
                hd.putLong(idxOff);
                f.seek(0);
                f.write(hd.array());
            }
            if (out.exists() && !out.delete()) { /* заменим переименованием ниже */ }
            if (!tmp.renameTo(out)) { sink.post(line("err", PURPOSE_SCREEN, "Не удалось сохранить кадры видео", null)); return; }
            sink.post(line("ok", PURPOSE_SCREEN, out.getAbsolutePath(), label));
        } catch (Throwable e) {
            sink.post(line("err", PURPOSE_SCREEN, "Не удалось разобрать видео: " + e.getMessage(), null));
        } finally {
            try { r.release(); } catch (Throwable ignored) { }
        }
    }

    // ---------------- позы человека (MediaPipe PoseLandmarker) ----------------

    private static float asFloat(Object o, float def) {
        if (o instanceof Number) return ((Number) o).floatValue();
        if (o instanceof java.util.Optional) { java.util.Optional<?> op = (java.util.Optional<?>) o; return op.isPresent() ? asFloat(op.get(), def) : def; }
        return def;
    }

    /**
     * Читает pose_world_landmarks первого человека: result.worldLandmarks().get(0) - 33 точки.
     * Через рефлексию, чтобы сборка не зависела от мелких отличий версий MediaPipe (Optional или float у visibility).
     */
    private static boolean readWorldLandmarks(Object result, float[] pts) throws Exception {
        if (result == null) return false;
        Object all = result.getClass().getMethod("worldLandmarks").invoke(result);
        if (!(all instanceof List) || ((List<?>) all).isEmpty()) return false;
        Object first = ((List<?>) all).get(0);
        if (!(first instanceof List) || ((List<?>) first).size() < 33) return false;
        List<?> p = (List<?>) first;
        for (int j = 0; j < 33; j++) {
            Object l = p.get(j);
            Class<?> c = l.getClass();
            pts[j * 4] = asFloat(c.getMethod("x").invoke(l), 0f);
            pts[j * 4 + 1] = asFloat(c.getMethod("y").invoke(l), 0f);
            pts[j * 4 + 2] = asFloat(c.getMethod("z").invoke(l), 0f);
            pts[j * 4 + 3] = asFloat(c.getMethod("visibility").invoke(l), 1f);
        }
        return true;
    }

    /**
     * extractPoseFromVideo(videoPath): идёт по кадрам видео, на каждом зовёт PoseLandmarker.detectForVideo
     * и сохраняет pose_world_landmarks (33 точки, метры, начало в центре таза) в файл .ppse для нативного retargetPoseToR6.
     */
    static void extractPoseFromVideo(Context ctx, Uri uri, String label, File out, Sink sink) {
        MediaMetadataRetriever r = new MediaMetadataRetriever();
        com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarker landmarker = null;
        try {
            r.setDataSource(ctx, uri);
            int[] info = probe(r);
            if (info[0] <= 0 || info[1] <= 0 || info[2] <= 0) { sink.post(line("err", PURPOSE_POSE, "Не удалось прочитать видео (формат не поддерживается)", null)); return; }
            try {
                com.google.mediapipe.tasks.core.BaseOptions base = com.google.mediapipe.tasks.core.BaseOptions.builder().setModelAssetPath(POSE_MODEL).build();
                com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarker.PoseLandmarkerOptions opts =
                        com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarker.PoseLandmarkerOptions.builder()
                                .setBaseOptions(base)
                                .setRunningMode(com.google.mediapipe.tasks.vision.core.RunningMode.VIDEO)
                                .setNumPoses(1)
                                .build();
                landmarker = com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarker.createFromOptions(ctx, opts);
            } catch (Throwable e) {
                sink.post(line("err", PURPOSE_POSE, "Нет модели распознавания позы в приложении (" + POSE_MODEL + "). Её скачивает сборка; пересоберите приложение с доступом к сети. " + e.getMessage(), null));
                return;
            }
            final int fps = 15;
            int ms = Math.min(info[2], MAX_SECONDS_POSE * 1000);
            int count = Math.max(1, (int) Math.round(ms / 1000.0 * fps));
            float k = Math.min(1f, 640f / Math.max(info[0], info[1]));
            int dw = Math.max(2, Math.round(info[0] * k)), dh = Math.max(2, Math.round(info[1] * k));
            ByteBuffer body = ByteBuffer.allocate(count * (4 + 33 * 16)).order(ByteOrder.LITTLE_ENDIAN);
            int found = 0, written = 0;
            for (int i = 0; i < count; i++) {
                long tUs = (long) (i * 1000000.0 / fps);
                Bitmap bm = r.getScaledFrameAtTime(tUs, MediaMetadataRetriever.OPTION_CLOSEST, dw, dh);
                if (bm == null) break;
                if (bm.getConfig() != Bitmap.Config.ARGB_8888) {
                    Bitmap c = bm.copy(Bitmap.Config.ARGB_8888, false);
                    bm.recycle();
                    bm = c;
                }
                boolean ok = false;
                float[] pts = new float[33 * 4];
                try {
                    com.google.mediapipe.framework.image.MPImage img = new com.google.mediapipe.framework.image.BitmapImageBuilder(bm).build();
                    // метка времени должна расти; мс от начала видео
                    com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarkerResult res = landmarker.detectForVideo(img, tUs / 1000L);
                    ok = readWorldLandmarks(res, pts);
                } finally {
                    bm.recycle();
                }
                body.putInt(ok ? 1 : 0);
                for (int j = 0; j < 33 * 4; j++) body.putFloat(ok ? pts[j] : 0f);
                written++;
                if (ok) found++;
                if (i % 3 == 0) sink.post(line("prog", PURPOSE_POSE, String.valueOf(i * 100 / count), "Кадр " + (i + 1) + " из " + count));
            }
            if (written == 0 || found == 0) { sink.post(line("err", PURPOSE_POSE, "Человек в видео не найден. Нужен человек в кадре целиком, лицом к камере", null)); return; }
            ByteBuffer hd = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN);
            hd.put((byte) 'P').put((byte) 'P').put((byte) 'S').put((byte) 'E');
            le32(hd, 1); le32(hd, written); le32(hd, fps * 1000L);
            File tmp = new File(out.getParentFile(), out.getName() + ".part");
            try (OutputStream os = new FileOutputStream(tmp)) {
                os.write(hd.array());
                os.write(body.array(), 0, written * (4 + 33 * 16));
            }
            if (out.exists() && !out.delete()) { /* заменим переименованием */ }
            if (!tmp.renameTo(out)) { sink.post(line("err", PURPOSE_POSE, "Не удалось сохранить позы", null)); return; }
            sink.post(line("ok", PURPOSE_POSE, out.getAbsolutePath(), label));
        } catch (Throwable e) {
            sink.post(line("err", PURPOSE_POSE, "Не удалось распознать позу: " + e.getMessage(), null));
        } finally {
            try { if (landmarker != null) landmarker.close(); } catch (Throwable ignored) { }
            try { r.release(); } catch (Throwable ignored) { }
        }
    }
}
