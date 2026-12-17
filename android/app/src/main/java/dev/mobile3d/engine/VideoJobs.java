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

    static final int PURPOSE_SCREEN = 0, PURPOSE_POSE = 1, PURPOSE_AUDIO = 2, PURPOSE_IMAGE_MASK = 3, PURPOSE_IMAGE_TEX = 4, PURPOSE_FILE = 5, PURPOSE_VIDEOREF = 6, PURPOSE_FONT = 7;
    private static final int MAX_SECONDS_SCREEN = 30, MAX_SECONDS_POSE = 20;
    private static final String POSE_MODEL = "pose_landmarker_lite.task";
    private static final String POSE_MODEL_HEAVY = "pose_landmarker_heavy.task";  // точнее lite: скачивается при сборке, если есть сеть

    private static boolean hasAsset(Context ctx, String name) {
        try (java.io.InputStream in = ctx.getAssets().open(name)) { return in != null; } catch (Throwable e) { return false; }
    }

    private static com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarker createLandmarker(Context ctx, String model) {
        com.google.mediapipe.tasks.core.BaseOptions base = com.google.mediapipe.tasks.core.BaseOptions.builder().setModelAssetPath(model).build();
        com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarker.PoseLandmarkerOptions opts =
                com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarker.PoseLandmarkerOptions.builder()
                        .setBaseOptions(base)
                        .setRunningMode(com.google.mediapipe.tasks.vision.core.RunningMode.VIDEO)
                        .setNumPoses(MAX_TRACKS)
                        // порог ниже обычного: в танце и при размытии поза иначе теряется на быстрых кадрах
                        .setMinPoseDetectionConfidence(0.4f)
                        .setMinPosePresenceConfidence(0.4f)
                        .setMinTrackingConfidence(0.4f)
                        .build();
        return com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarker.createFromOptions(ctx, opts);
    }

    private VideoJobs() { }

    static String line(String kind, int purpose, String a, String b) {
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

    static void le32(ByteBuffer b, long v) { b.putInt((int) v); }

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
    private static final int REC_X = REC + 5;     // в памяти к записи добавлены: рамка человека (minX, maxX, minY, maxY) и уверенность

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
            float[] rec = new float[REC_X];
            for (int j = 0; j < 33; j++) {
                Object l = p.get(j);
                Class<?> c = l.getClass();
                rec[3 + j * 4] = asFloat(c.getMethod("x").invoke(l), 0f);
                rec[3 + j * 4 + 1] = asFloat(c.getMethod("y").invoke(l), 0f);
                rec[3 + j * 4 + 2] = asFloat(c.getMethod("z").invoke(l), 0f);
                rec[3 + j * 4 + 3] = asFloat(c.getMethod("visibility").invoke(l), 1f);
            }
            rec[0] = 0.5f; rec[1] = 0.5f; rec[2] = 0f;
            rec[REC] = 0.25f; rec[REC + 1] = 0.75f; rec[REC + 2] = 0.1f; rec[REC + 3] = 0.9f;
            {   // уверенность: средняя видимость ключевых точек корпуса
                float sv = 0;
                int[] kp = {0, 11, 12, 23, 24, 25, 26};
                for (int j : kp) sv += rec[3 + j * 4 + 3];
                rec[REC + 4] = sv / kp.length;
            }
            if (flat instanceof List && k < ((List<?>) flat).size() && ((List<?>) flat).get(k) instanceof List) {
                List<?> q = (List<?>) ((List<?>) flat).get(k);
                if (q.size() >= 33) {
                    float sx = 0, sy = 0, minY = 1e9f, maxY = -1e9f, minX = 1e9f, maxX = -1e9f;
                    int[] core = {11, 12, 23, 24};
                    for (int j = 0; j < 33; j++) {
                        Object l = q.get(j);
                        Class<?> c = l.getClass();
                        float y = asFloat(c.getMethod("y").invoke(l), 0.5f);
                        float x = asFloat(c.getMethod("x").invoke(l), 0.5f);
                        minY = Math.min(minY, y);
                        maxY = Math.max(maxY, y);
                        minX = Math.min(minX, x);
                        maxX = Math.max(maxX, x);
                    }
                    rec[REC] = Math.max(0f, minX); rec[REC + 1] = Math.min(1f, maxX);
                    rec[REC + 2] = Math.max(0f, minY); rec[REC + 3] = Math.min(1f, maxY);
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

    /** Площадь рамки и пересечение двух рамок (minX, maxX, minY, maxY в записи с индекса REC). */
    private static float boxIou(float[] a, float[] b) {
        float ix = Math.max(0f, Math.min(a[REC + 1], b[REC + 1]) - Math.max(a[REC], b[REC]));
        float iy = Math.max(0f, Math.min(a[REC + 3], b[REC + 3]) - Math.max(a[REC + 2], b[REC + 2]));
        float inter = ix * iy;
        float aa = Math.max(1e-6f, (a[REC + 1] - a[REC]) * (a[REC + 3] - a[REC + 2]));
        float bb = Math.max(1e-6f, (b[REC + 1] - b[REC]) * (b[REC + 3] - b[REC + 2]));
        return inter / (aa + bb - inter);
    }

    /** MediaPipe с несколькими людьми нередко выдаёт двух «людей» на одном теле: из перекрывающихся оставляем более уверенного. */
    private static List<float[]> dedupeDetections(List<float[]> in) {
        List<float[]> out = new ArrayList<>();
        List<float[]> sorted = new ArrayList<>(in);
        java.util.Collections.sort(sorted, (x, y) -> Float.compare(y[REC + 4] * y[2], x[REC + 4] * x[2]));
        for (float[] e : sorted) {
            boolean dup = false;
            for (float[] o : out) {
                float iou = boxIou(e, o);
                float dx = e[0] - o[0], dy = e[1] - o[1];
                float near = (float) Math.sqrt(dx * dx + dy * dy);
                if (iou > 0.45f || near < 0.25f * Math.max(e[2], o[2])) { dup = true; break; }
            }
            if (!dup) out.add(e);
        }
        return out;
    }

    /** Если человек на этом кадре виден лучше, чем на прошлых, запоминает вырезку кадра с ним (для окна выбора). */
    private static void offerThumb(Bitmap[] thumb, float[] score, int t, Bitmap bm, float[] e) {
        float sc = e[REC + 4] * e[2];
        if (e[2] < 0.12f || sc <= score[t] * 1.15f) return;
        try {
            int W = bm.getWidth(), H = bm.getHeight();
            float w = e[REC + 1] - e[REC], h = e[REC + 3] - e[REC + 2];
            float mx = w * 0.25f + 0.02f, my = h * 0.12f + 0.02f;
            int x0 = Math.max(0, Math.min(W - 2, (int) ((e[REC] - mx) * W)));
            int x1 = Math.max(x0 + 1, Math.min(W, (int) ((e[REC + 1] + mx) * W)));
            int y0 = Math.max(0, Math.min(H - 2, (int) ((e[REC + 2] - my) * H)));
            int y1 = Math.max(y0 + 1, Math.min(H, (int) ((e[REC + 3] + my) * H)));
            if (x1 - x0 < 16 || y1 - y0 < 16) return;
            Bitmap c = Bitmap.createBitmap(bm, x0, y0, x1 - x0, y1 - y0);
            if (c == bm) c = bm.copy(Bitmap.Config.ARGB_8888, false);
            int side = Math.max(c.getWidth(), c.getHeight());
            if (side > 240) {
                float k = 240f / side;
                Bitmap sc2 = Bitmap.createScaledBitmap(c, Math.max(8, Math.round(c.getWidth() * k)), Math.max(8, Math.round(c.getHeight() * k)), true);
                if (sc2 != c) c.recycle();
                c = sc2;
            }
            if (thumb[t] != null) thumb[t].recycle();
            thumb[t] = c;
            score[t] = sc;
        } catch (Throwable ignored) { /* фото не получилось - не страшно */ }
    }

    private static int firstOf(float[][] r, int n) { for (int i = 0; i < n; i++) if (r[i] != null) return i; return -1; }
    private static int lastOf(float[][] r, int n) { for (int i = n - 1; i >= 0; i--) if (r[i] != null) return i; return -1; }

    /**
     * Склейка дорожек. Человек, пропавший на секунду и появившийся рядом, - тот же человек (дорожки не пересекаются по времени).
     * Две дорожки, которые почти всё время лежат друг на друге рамками, - один и тот же человек: лишняя помечается dead.
     */
    private static void mergeTracks(float[][][] rec, Bitmap[] thumb, float[] tscore, boolean[] dead, int nt, int n) {
        boolean again = true;
        while (again) {
            again = false;
            for (int a = 0; a < nt && !again; a++) {
                if (dead[a]) continue;
                int aLast = lastOf(rec[a], n);
                if (aLast < 0) continue;
                for (int b = 0; b < nt && !again; b++) {
                    if (b == a || dead[b]) continue;
                    int bFirst = firstOf(rec[b], n);
                    if (bFirst < 0 || bFirst <= aLast) continue;  // b должна начаться позже конца a
                    int gap = bFirst - aLast;
                    if (gap > 90) continue;
                    float[] ea = rec[a][aLast], eb = rec[b][bFirst];
                    float dx = ea[0] - eb[0], dy = ea[1] - eb[1];
                    float dist = (float) Math.sqrt(dx * dx + dy * dy);
                    float hs = Math.max(ea[2], eb[2]);
                    boolean sizeOk = ea[2] < 0.05f || eb[2] < 0.05f || (eb[2] / ea[2] > 0.5f && eb[2] / ea[2] < 2.0f);
                    if (dist < 0.3f + 0.2f * hs && sizeOk) {
                        for (int i = 0; i < n; i++) if (rec[b][i] != null) rec[a][i] = rec[b][i];
                        if (tscore[b] > tscore[a]) { if (thumb[a] != null) thumb[a].recycle(); thumb[a] = thumb[b]; tscore[a] = tscore[b]; thumb[b] = null; }
                        else if (thumb[b] != null) { thumb[b].recycle(); thumb[b] = null; }
                        dead[b] = true;
                        again = true;
                    }
                }
            }
        }
        // двойники: две дорожки с общими кадрами и почти совпадающими рамками
        for (int a = 0; a < nt; a++) {
            if (dead[a]) continue;
            for (int b = a + 1; b < nt; b++) {
                if (dead[b]) continue;
                int common = 0, both = 0;
                float sumIou = 0f;
                int ca = 0, cb = 0;
                for (int i = 0; i < n; i++) {
                    if (rec[a][i] != null) ca++;
                    if (rec[b][i] != null) cb++;
                    if (rec[a][i] != null && rec[b][i] != null) { common++; sumIou += boxIou(rec[a][i], rec[b][i]); both++; }
                }
                if (common >= 3 && sumIou / Math.max(1, both) > 0.5f) {
                    int loser = ca >= cb ? b : a;
                    int winner = loser == b ? a : b;
                    for (int i = 0; i < n; i++) if (rec[winner][i] == null && rec[loser][i] != null) rec[winner][i] = rec[loser][i];
                    rec[loser] = new float[n][];
                    dead[loser] = true;
                    if (thumb[loser] != null) { thumb[loser].recycle(); thumb[loser] = null; }
                    if (loser == a) break;
                }
            }
        }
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
                // сначала точная модель; если её нет или она не запустилась на этом телефоне - обычная
                if (hasAsset(ctx, POSE_MODEL_HEAVY)) {
                    try { landmarker = createLandmarker(ctx, POSE_MODEL_HEAVY); } catch (Throwable heavyFail) { landmarker = null; }
                }
                if (landmarker == null) landmarker = createLandmarker(ctx, POSE_MODEL);
            } catch (Throwable e) {
                sink.post(line("err", PURPOSE_POSE, "Нет модели распознавания позы в приложении (" + POSE_MODEL + "). Её скачивает сборка; пересоберите приложение с доступом к сети. " + e.getMessage(), null));
                return;
            }
            final int fps = 24;  // чаще кадров - плавнее быстрые движения
            int ms = Math.min(info[2], MAX_SECONDS_POSE * 1000);
            int count = Math.max(1, (int) Math.round(ms / 1000.0 * fps));
            float k = Math.min(1f, 832f / Math.max(info[0], info[1]));
            int dw = Math.max(2, Math.round(info[0] * k)), dh = Math.max(2, Math.round(info[1] * k));
            // Дорожек в памяти больше, чем людей: ложные куски потом склеиваются или отбрасываются
            final int MAXT = 12;
            float[][][] rec = new float[MAXT][count][];  // [дорожка][кадр] -> запись или null
            float[] lastX = new float[MAXT], lastY = new float[MAXT], lastH = new float[MAXT];
            int[] lastSeen = new int[MAXT];
            Bitmap[] thumb = new Bitmap[MAXT];
            float[] thumbScore = new float[MAXT];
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
                try {
                    com.google.mediapipe.framework.image.MPImage img = new com.google.mediapipe.framework.image.BitmapImageBuilder(bm).build();
                    // метка времени должна расти; мс от начала видео
                    com.google.mediapipe.tasks.vision.poselandmarker.PoseLandmarkerResult res = landmarker.detectForVideo(img, tUs / 1000L);
                    List<float[]> det = dedupeDetections(readAllPoses(res));
                    // связываем найденных людей с дорожками: ближайшая пара первой; допуск зависит от роста человека и от того, как давно его видели
                    boolean[] dUsed = new boolean[det.size()], tUsed = new boolean[MAXT];
                    while (true) {
                        float best = 1e9f;
                        int bd = -1, bt = -1;
                        for (int d = 0; d < det.size(); d++) {
                            if (dUsed[d]) continue;
                            float[] e = det.get(d);
                            for (int t = 0; t < nt; t++) {
                                if (tUsed[t]) continue;
                                int gap = i - lastSeen[t];
                                if (gap > 60) continue;  // потерян больше 4 секунд: считается другим человеком (потом может склеиться)
                                float dx = e[0] - lastX[t], dy = e[1] - lastY[t];
                                float dist = (float) Math.sqrt(dx * dx + dy * dy);
                                float gate = Math.max(0.18f, 0.8f * Math.max(lastH[t], e[2])) + 0.01f * Math.min(gap, 30);
                                if (lastH[t] > 0.05f && e[2] > 0.05f) {
                                    float ratio = e[2] / lastH[t];
                                    if (ratio < 0.45f || ratio > 2.2f) continue;  // совсем другой размер - другой человек
                                }
                                if (dist < gate && dist < best) { best = dist; bd = d; bt = t; }
                            }
                        }
                        if (bd < 0) break;
                        dUsed[bd] = true; tUsed[bt] = true;
                        float[] e = det.get(bd);
                        rec[bt][i] = e;
                        lastX[bt] = e[0]; lastY[bt] = e[1]; lastH[bt] = e[2]; lastSeen[bt] = i;
                        offerThumb(thumb, thumbScore, bt, bm, e);
                    }
                    for (int d = 0; d < det.size(); d++) {
                        if (dUsed[d] || nt >= MAXT) continue;
                        float[] e = det.get(d);
                        rec[nt][i] = e;
                        lastX[nt] = e[0]; lastY[nt] = e[1]; lastH[nt] = e[2]; lastSeen[nt] = i;
                        offerThumb(thumb, thumbScore, nt, bm, e);
                        nt++;
                    }
                } finally {
                    bm.recycle();
                }
                written++;
                if (i % 3 == 0) sink.post(line("prog", PURPOSE_POSE, String.valueOf(i * 100 / count), "Кадр " + (i + 1) + " из " + count));
            }
            if (written == 0 || nt == 0) { sink.post(line("err", PURPOSE_POSE, "Человек в видео не найден. Нужен человек в кадре целиком, лицом к камере", null)); return; }
            // 1) один человек, потерянный и найденный снова, становится одной дорожкой; 2) двойники (две дорожки на одном теле) отбрасываются
            boolean[] dead = new boolean[nt];
            mergeTracks(rec, thumb, thumbScore, dead, nt, written);
            int[] valid = new int[nt];
            for (int t = 0; t < nt; t++) for (int i = 0; i < written; i++) if (rec[t][i] != null) valid[t]++;
            List<Integer> order = new ArrayList<>();
            for (int t = 0; t < nt; t++) if (!dead[t] && valid[t] > 0) order.add(t);
            final int[] vv = valid;
            java.util.Collections.sort(order, (x, y) -> vv[y] - vv[x]);
            // средний рост человека на дорожке
            float[] avgH = new float[nt];
            for (int t : order) { float sh = 0; int c = 0; for (int i = 0; i < written; i++) if (rec[t][i] != null) { sh += rec[t][i][2]; c++; } avgH[t] = c > 0 ? sh / c : 0f; }
            List<Integer> keep = new ArrayList<>();
            for (int t : order) {
                if (keep.isEmpty()) { keep.add(t); continue; }
                int main = keep.get(0);
                boolean rare = valid[t] < Math.max(5, written * 15 / 100);                       // мелькнул и пропал: ложное срабатывание
                boolean weak = valid[t] < valid[main] * 35 / 100 && avgH[t] < avgH[main] * 0.6f;   // намного меньше и короче главного: фон, отражение, плакат
                if (!rare && !weak && keep.size() < MAX_TRACKS) keep.add(t);
            }
            // фото людей рядом с файлом поз: <файл>.p<N>.png (N - номер человека в выборе)
            for (int q = 0; q < MAXT; q++) { File old = new File(out.getAbsolutePath() + ".p" + q + ".png"); if (old.exists()) old.delete(); }
            for (int q = 0; q < keep.size(); q++) {
                Bitmap tb = thumb[keep.get(q)];
                if (tb == null) continue;
                try (OutputStream os = new FileOutputStream(new File(out.getAbsolutePath() + ".p" + q + ".png"))) {
                    tb.compress(Bitmap.CompressFormat.PNG, 100, os);
                } catch (Throwable ignored) { /* без фото выбор останется текстовым */ }
            }
            for (Bitmap tb : thumb) if (tb != null) tb.recycle();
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
