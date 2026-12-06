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
 * (формат: тип TAB назначение TAB данные), которые нативный код забирает через MainActivity.takeMediaResult():
 *   prog  назначение  процент  текст
 *   ok    назначение  путь     имя файла
 *   err   назначение  сообщение
 * Назначение: 0 - кадры для экрана/телевизора (.pvid), 1 - позы человека для R6 (.ppse).
 */
final class VideoJobs {
    interface Sink { void post(String line); }

    static final int PURPOSE_SCREEN = 0, PURPOSE_POSE = 1, PURPOSE_AUDIO = 2, PURPOSE_IMAGE_MASK = 3, PURPOSE_IMAGE_TEX = 4, PURPOSE_FILE = 5;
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

    // ---------------- картинки (маска крови, текстуры) ----------------

    static void copyImage(Context ctx, Uri uri, String label, File out, int purpose, Sink sink) {
        try (java.io.InputStream in = ctx.getContentResolver().openInputStream(uri); OutputStream os = new FileOutputStream(out)) {
            if (in == null) { sink.post(line("err", purpose, "Не удалось открыть файл", null)); return; }
            byte[] buf = new byte[1 << 16];
            long total = 0;
            int n;
            while ((n = in.read(buf)) > 0) {
                total += n;
                if (total > (purpose == PURPOSE_FILE ? 400L : 40L) * 1024 * 1024) { sink.post(line("err", purpose, "Файл больше " + (purpose == PURPOSE_FILE ? 400 : 40) + " МБ", null)); out.delete(); return; }
                os.write(buf, 0, n);
            }
        } catch (Throwable e) {
            sink.post(line("err", purpose, "Не удалось скопировать файл: " + e.getMessage(), null));
            return;
        }
        sink.post(line("ok", purpose, out.getAbsolutePath(), label));
    }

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
            sink.post(line("prog", PURPOSE_SCREEN, "99", "Достаю звук…"));
            AudioJobs.extractToWav(ctx, uri, new File(out.getAbsolutePath() + ".wav"), MAX_SECONDS_SCREEN);  // нет звука - не страшно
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

    static final int MAX_TRACKS = 4;
    private static final int REC = 3 + 33 * 4;  // cx, cy, h + 33 точек по (x, y, z, видимость)

    /**
     * Читает всех найденных людей: для каждого {cx, cy, h, 33 x (x, y, z, vis)}, где точки - pose_world_landmarks (метры),
     * а cx, cy, h - положение и высота человека в кадре (0..1) по плоским точкам landmarks. Через рефлексию, чтобы сборка
     * не зависела от мелких отличий версий MediaPipe (Optional или float у visibility).
     */
    private static List<float[]> readAllPoses(Object result) throws Exception {
        List<float[]> out = new ArrayList<>();
        if (result == null) return out;
        Object all = result.getClass().getMethod("worldLandmarks").invoke(result);
        if (!(all instanceof List)) return out;
        Object flat = null;
        try { flat = result.getClass().getMethod("landmarks").invoke(result); } catch (Throwable ignored) { }
        List<?> wl = (List<?>) all;
        for (int k = 0; k < wl.size() && out.size() < MAX_TRACKS; k++) {
            Object first = wl.get(k);
            if (!(first instanceof List) || ((List<?>) first).size() < 33) continue;
            List<?> p = (List<?>) first;
            float[] rec = new float[REC];
            for (int j = 0; j < 33; j++) {
                Object l = p.get(j);
                Class<?> c = l.getClass();
                rec[3 + j * 4] = asFloat(c.getMethod("x").invoke(l), 0f);
                rec[3 + j * 4 + 1] = asFloat(c.getMethod("y").invoke(l), 0f);
                rec[3 + j * 4 + 2] = asFloat(c.getMethod("z").invoke(l), 0f);
                rec[3 + j * 4 + 3] = asFloat(c.getMethod("visibility").invoke(l), 1f);
            }
            rec[0] = 0.5f; rec[1] = 0.5f; rec[2] = 0f;
            if (flat instanceof List && k < ((List<?>) flat).size() && ((List<?>) flat).get(k) instanceof List) {
                List<?> q = (List<?>) ((List<?>) flat).get(k);
                if (q.size() >= 33) {
                    float sx = 0, sy = 0, minY = 1e9f, maxY = -1e9f;
                    int[] core = {11, 12, 23, 24};
                    for (int j = 0; j < 33; j++) {
                        Object l = q.get(j);
                        Class<?> c = l.getClass();
                        float y = asFloat(c.getMethod("y").invoke(l), 0.5f);
                        minY = Math.min(minY, y);
                        maxY = Math.max(maxY, y);
                    }
                    for (int j : core) {
                        Object l = q.get(j);
                        Class<?> c = l.getClass();
                        sx += asFloat(c.getMethod("x").invoke(l), 0.5f);
                        sy += asFloat(c.getMethod("y").invoke(l), 0.5f);
                    }
                    rec[0] = Math.max(0f, Math.min(1f, sx / 4f));
                    rec[1] = Math.max(0f, Math.min(1f, sy / 4f));
                    rec[2] = Math.max(0f, Math.min(1f, maxY - minY));
                }
            }
            out.add(rec);
        }
        return out;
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
                                .setNumPoses(MAX_TRACKS)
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
            float[][][] rec = new float[MAX_TRACKS][count][];  // [человек][кадр] -> запись или null
            float[] lastX = new float[MAX_TRACKS], lastY = new float[MAX_TRACKS];
            int nt = 0, written = 0;
            for (int i = 0; i < count; i++) {
                long tUs = (long) (i * 1000000.0 / fps);
                Bitmap bm = r.getScaledFrameAtTime(tUs, MediaMetadataRetriever.OPTION_CLOSEST, dw, dh);
                if (bm == null) break;
                if (bm.getConfig() != Bitmap.Config.ARGB_8888) {
                    Bitmap c = bm.copy(Bitmap.Config.ARGB_8888, false);
                    bm.recycle();
                    bm = c;
                }
                List<float[]> det;
                try {
                    com.google.mediapipe.framework.image.MPImage img = new com.google.mediapipe.framework.image.BitmapImageBuilder(bm).build();
                    // метка времени должна расти; мс от начала видео
                    com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarkerResult res = landmarker.detectForVideo(img, tUs / 1000L);
                    det = readAllPoses(res);
                } finally {
                    bm.recycle();
                }
                // связываем найденных людей с дорожками по близости в кадре (жадно: самая близкая пара первой)
                boolean[] dUsed = new boolean[det.size()], tUsed = new boolean[MAX_TRACKS];
                while (true) {
                    float best = 0.3f;
                    int bd = -1, bt = -1;
                    for (int d = 0; d < det.size(); d++) {
                        if (dUsed[d]) continue;
                        for (int t = 0; t < nt; t++) {
                            if (tUsed[t]) continue;
                            float dx = det.get(d)[0] - lastX[t], dy = det.get(d)[1] - lastY[t];
                            float dist = (float) Math.sqrt(dx * dx + dy * dy);
                            if (dist < best) { best = dist; bd = d; bt = t; }
                        }
                    }
                    if (bd < 0) break;
                    dUsed[bd] = true; tUsed[bt] = true;
                    rec[bt][i] = det.get(bd);
                    lastX[bt] = det.get(bd)[0]; lastY[bt] = det.get(bd)[1];
                }
                for (int d = 0; d < det.size(); d++) {
                    if (dUsed[d] || nt >= MAX_TRACKS) continue;
                    rec[nt][i] = det.get(d);
                    lastX[nt] = det.get(d)[0]; lastY[nt] = det.get(d)[1];
                    tUsed[nt] = true;
                    nt++;
                }
                written++;
                if (i % 3 == 0) sink.post(line("prog", PURPOSE_POSE, String.valueOf(i * 100 / count), "Кадр " + (i + 1) + " из " + count));
            }
            if (written == 0 || nt == 0) { sink.post(line("err", PURPOSE_POSE, "Человек в видео не найден. Нужен человек в кадре целиком, лицом к камере", null)); return; }
            // дорожки: сначала те, где человек виден дольше всего; случайные ложные срабатывания (меньше 10% кадров) отбрасываем
            int[] valid = new int[nt];
            for (int t = 0; t < nt; t++) for (int i = 0; i < written; i++) if (rec[t][i] != null) valid[t]++;
            List<Integer> order = new ArrayList<>();
            for (int t = 0; t < nt; t++) order.add(t);
            final int[] vv = valid;
            java.util.Collections.sort(order, (x, y) -> vv[y] - vv[x]);
            List<Integer> keep = new ArrayList<>();
            for (int t : order) if (keep.isEmpty() || valid[t] >= Math.max(3, written / 10)) keep.add(t);
            ByteBuffer body = ByteBuffer.allocate(written * keep.size() * (4 + REC * 4)).order(ByteOrder.LITTLE_ENDIAN);
            for (int i = 0; i < written; i++) {
                for (int t : keep) {
                    float[] e = rec[t][i];
                    body.putInt(e != null ? 1 : 0);
                    for (int j = 0; j < REC; j++) body.putFloat(e != null ? e[j] : (j < 2 ? 0.5f : 0f));
                }
            }
            ByteBuffer hd = ByteBuffer.allocate(20).order(ByteOrder.LITTLE_ENDIAN);
            hd.put((byte) 'P').put((byte) 'P').put((byte) 'S').put((byte) '2');
            le32(hd, 2); le32(hd, written); le32(hd, fps * 1000L); le32(hd, keep.size());
            File tmp = new File(out.getParentFile(), out.getName() + ".part");
            try (OutputStream os = new FileOutputStream(tmp)) {
                os.write(hd.array());
                os.write(body.array(), 0, body.position());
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
