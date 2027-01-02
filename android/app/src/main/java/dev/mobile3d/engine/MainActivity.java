package dev.mobile3d.engine;

import android.Manifest;
import android.app.NativeActivity;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.SystemClock;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import android.view.WindowManager;
import android.view.View;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * Окно целиком рисует нативный код (C++/OpenGL ES). Java нужна для:
 *  - выбора файлов через системный диалог (OBJ+MTL+текстуры, GLTF+BIN, GLB, STL) и «Открыть с помощью»;
 *    файлы копируются в папку приложения, а нативный код забирает пути через takePending();
 *  - сохранения скриншотов в галерею (Pictures/PrismLab) и записи MP4 (Movies/PrismLab) через VideoExporter.
 */
public class MainActivity extends NativeActivity {
    private static final int REQ_PICK = 1001;
    private static final int REQ_DIR = 1002;
    private static final int REQ_VIDEO = 1003;
    private static final int REQ_NOTIFY = 1004;
    private long bgStartedAt = 0, bgCheckedAt = 0;
    private int videoPurpose = 0;
    private volatile boolean videoBusy = false;
    private final List<String> videoResults = new ArrayList<>();
    ExportDir exportDir;
    private final List<String> pending = new ArrayList<>();
    private VideoExporter video;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        exportDir = new ExportDir(this);
        video = new VideoExporter(this, exportDir);
        if (android.os.Build.VERSION.SDK_INT >= 28) {
            getWindow().getAttributes().layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        }
        requestMaxRefreshRate();
        handleIntent(getIntent());
    }

    /** Просит у системы режим экрана с наибольшей частотой (120/144 Гц) при том же разрешении. На устройстве не проверялось. */
    private void requestMaxRefreshRate() {
        try {
            android.view.Display d = getWindowManager().getDefaultDisplay();
            android.view.Display.Mode cur = d.getMode();
            android.view.Display.Mode best = cur;
            for (android.view.Display.Mode m : d.getSupportedModes()) {
                if (m.getPhysicalWidth() == cur.getPhysicalWidth() && m.getPhysicalHeight() == cur.getPhysicalHeight()
                        && m.getRefreshRate() > best.getRefreshRate() + 0.5f) best = m;
            }
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.preferredDisplayModeId = best.getModeId();
            lp.preferredRefreshRate = best.getRefreshRate();
            getWindow().setAttributes(lp);
        } catch (Throwable ignored) { }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handleIntent(intent);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            getWindow().getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
    }

    /** Из C++: короткое сообщение поверх окна. */
    public void toast(final String msg) {
        runOnUiThread(() -> Toast.makeText(this, msg, Toast.LENGTH_SHORT).show());
    }

    /** Из C++: сохранить PNG в Pictures/PrismLab. */
    public boolean savePng(String name, byte[] png) {
        if (exportDir.write(name, "image/png", png)) return true;
        try {
            ContentResolver cr = getContentResolver();
            ContentValues cv = new ContentValues();
            cv.put(MediaStore.Images.Media.DISPLAY_NAME, name);
            cv.put(MediaStore.Images.Media.MIME_TYPE, "image/png");
            cv.put(MediaStore.Images.Media.RELATIVE_PATH, Environment.DIRECTORY_PICTURES + "/PrismLab");
            cv.put(MediaStore.Images.Media.IS_PENDING, 1);
            Uri uri = cr.insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, cv);
            if (uri == null) return false;
            try (OutputStream os = cr.openOutputStream(uri)) {
                if (os == null) return false;
                os.write(png);
            }
            ContentValues done = new ContentValues();
            done.put(MediaStore.Images.Media.IS_PENDING, 0);
            cr.update(uri, done, null, null);
            return true;
        } catch (Throwable e) {
            android.util.Log.e("PrismLab", "save png failed", e);
            return false;
        }
    }

    /** Из C++: сохранить любой файл (GLB и т.п.) в Загрузки/PrismLab. */
    public boolean saveFile(String name, byte[] data, String mime) {
        if (exportDir.write(name, mime, data)) return true;
        try {
            ContentResolver cr = getContentResolver();
            ContentValues cv = new ContentValues();
            cv.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
            cv.put(MediaStore.MediaColumns.MIME_TYPE, mime);
            cv.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/PrismLab");
            cv.put(MediaStore.MediaColumns.IS_PENDING, 1);
            Uri uri = cr.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, cv);
            if (uri == null) return false;
            try (OutputStream os = cr.openOutputStream(uri)) {
                if (os == null) return false;
                os.write(data);
            }
            ContentValues done = new ContentValues();
            done.put(MediaStore.MediaColumns.IS_PENDING, 0);
            cr.update(uri, done, null, null);
            return true;
        } catch (Throwable e) {
            android.util.Log.e("PrismLab", "save file failed", e);
            return false;
        }
    }

    public boolean videoBegin(int w, int h, int fps, int mbps, String name) { return video.begin(w, h, fps, mbps, name); }
    public boolean videoFrame(java.nio.ByteBuffer rgba, int w, int h, int index) { return video.frame(rgba, w, h, index); }
    public boolean videoEnd() { return video.end(); }
    public void videoAudio(String wavPath) { video.attachAudio(wavPath); }
    public void videoCancel() { video.cancel(); }

    /** Из C++: запустить фоновый рендер (RenderForegroundService) по файлу задания. */
    public boolean bgStart(String dataDir, String jobPath, int total, boolean english) {
        try {
            RenderDiag.start(this, "версия " + appVersion() + ", кадров " + total);
            RenderForegroundService.writeStatus(this, "run\t0\t" + total);
            bgStartedAt = SystemClock.elapsedRealtime();
            Intent i = new Intent(this, RenderForegroundService.class).setAction(RenderForegroundService.ACTION_START)
                    .putExtra(RenderForegroundService.EXTRA_DATA, dataDir)
                    .putExtra(RenderForegroundService.EXTRA_JOB, jobPath)
                    .putExtra(RenderForegroundService.EXTRA_TOTAL, total)
                    .putExtra(RenderForegroundService.EXTRA_ENGLISH, english);
            startForegroundService(i);
        } catch (Throwable e) {
            android.util.Log.e("PrismLab", "cannot start the render service", e);
            RenderDiag.log(this, "сервис не запустился", e);
            RenderForegroundService.clearStatus(this);
            return false;
        }
        // Android 13+: без этого разрешения уведомление с прогрессом не видно (сам рендер всё равно идёт)
        if (android.os.Build.VERSION.SDK_INT >= 33
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            runOnUiThread(() -> requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, REQ_NOTIFY));
        }
        return true;
    }

    /** Из C++: ход фонового рендера "run\tготово\tвсего", итог "ok\tтекст" / "fail\tтекст" (отдаётся один раз) или "". */
    public String bgStatus() {
        String s = RenderForegroundService.readStatus(this);
        if (s == null) return "";
        if (s.startsWith("run")) {
            long now = SystemClock.elapsedRealtime();
            // процесс рендера мог убить телефон: проверяем, что он жив (на запуск даём 15 секунд)
            if (now - bgStartedAt < 15000 || now - bgCheckedAt < 2000) return s;
            bgCheckedAt = now;
            // живой процесс обновляет файл каждые 2 с; список процессов - запасная проверка
            if (System.currentTimeMillis() - RenderForegroundService.statusTime(this) < 10000) return s;
            if (RenderForegroundService.processAlive(this)) return s;
            String again = RenderForegroundService.readStatus(this);  // вдруг он только что дописал итог
            if (again != null && !again.startsWith("run")) {
                s = again;
            } else {
                String[] r = RenderDiag.report(this, "Процесс рендера пропал без результата. Последнее состояние: " + s.replace('\t', ' '));
                s = "fail\tФоновый рендер прерван: " + r[0] + "." + saveReport(r[1]);
            }
        } else if (s.startsWith("fail") && !s.contains("отмен") && !s.contains("cancel")) {
            String[] r = RenderDiag.report(this, "Сервис сообщил об ошибке: " + s.replace('\t', ' '));
            s = s + (s.endsWith(".") ? "" : ".") + saveReport(r[1]);
        }
        RenderForegroundService.clearStatus(this);
        return s;
    }

    /** Отчёт о неудачном рендере - в выбранную папку экспорта или в Загрузки/PrismLab. Возвращает приписку для окна. */
    private String saveReport(String text) {
        String name = "PrismLab_report_" + new java.text.SimpleDateFormat("HHmmss", java.util.Locale.US).format(new java.util.Date()) + ".txt";
        boolean ok = saveFile(name, text.getBytes(java.nio.charset.StandardCharsets.UTF_8), "text/plain");
        return ok ? " Отчёт сохранён: " + name + " (Загрузки/PrismLab или папка экспорта)" : "";
    }

    /** Из C++: отменить фоновый рендер. */
    public void bgCancel() {
        try {
            startService(new Intent(this, RenderForegroundService.class).setAction(RenderForegroundService.ACTION_CANCEL));
        } catch (Throwable e) {
            android.util.Log.e("PrismLab", "cannot cancel the render", e);
        }
    }

    @Override
    public void onRequestPermissionsResult(int req, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(req, permissions, results);
        if (req == REQ_NOTIFY && results.length > 0 && results[0] != PackageManager.PERMISSION_GRANTED) {
            Toast.makeText(this, "Уведомления запрещены: рендер идёт, но прогресса в шторке не будет", Toast.LENGTH_LONG).show();
        }
    }

    /** Из C++: версия приложения (versionName из сборки). */
    public String appVersion() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (Throwable e) {
            return "";
        }
    }

    /** Из C++: выбрать папку для экспорта. */
    public void pickExportDir() {
        runOnUiThread(() -> {
            try {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
                startActivityForResult(i, REQ_DIR);
            } catch (Exception e) {
                Toast.makeText(this, "На этом устройстве нет выбора папки", Toast.LENGTH_LONG).show();
            }
        });
    }

    /** Из C++: вернуть папку по умолчанию. */
    public void resetExportDir() { exportDir.clear(); }

    /** Из C++: как называется выбранная папка (пустая строка: по умолчанию). */
    public String exportDirName() { return exportDir.label(); }

    /** Вызывается из C++ (кнопка «Импорт»). */
    public void openPicker() {
        runOnUiThread(() -> {
            try {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("*/*");
                i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
                startActivityForResult(i, REQ_PICK);
            } catch (Exception e) {
                Toast.makeText(this, "Не удалось открыть выбор файлов", Toast.LENGTH_LONG).show();
            }
        });
    }

    /** Из C++: выбрать файл. purpose: 0 - видео для экрана/ТВ, 1 - видео с движениями для R6, 2 - звук/музыка, 3 - картинка (маска крови), 4 - картинка (текстура). */
    public void pickMedia(final int purpose) {
        runOnUiThread(() -> {
            if (videoBusy) { Toast.makeText(this, "Предыдущий файл ещё обрабатывается", Toast.LENGTH_SHORT).show(); return; }
            try {
                videoPurpose = purpose;
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType(purpose == VideoJobs.PURPOSE_AUDIO ? "audio/*" : ((purpose == VideoJobs.PURPOSE_FILE || purpose == VideoJobs.PURPOSE_FONT) ? "*/*" : (purpose == VideoJobs.PURPOSE_VIDEOREF ? "video/*" : (purpose >= VideoJobs.PURPOSE_IMAGE_MASK ? "image/*" : "video/*"))));
                startActivityForResult(i, REQ_VIDEO);
            } catch (Exception e) {
                Toast.makeText(this, "Не удалось открыть выбор видео", Toast.LENGTH_LONG).show();
            }
        });
    }

    /** Из C++: строки о ходе и итоге разбора видео (см. VideoJobs) или null. */
    public synchronized String takeMediaResult() {
        if (videoResults.isEmpty()) return null;
        StringBuilder sb = new StringBuilder();
        for (String p : videoResults) sb.append(p).append('\n');
        videoResults.clear();
        return sb.toString();
    }

    private synchronized void postVideoLine(String line) {
        // ход работы: храним только последнюю строку prog, чтобы очередь не росла
        if (line.startsWith("prog") && !videoResults.isEmpty() && videoResults.get(videoResults.size() - 1).startsWith("prog")) videoResults.remove(videoResults.size() - 1);
        videoResults.add(line);
        if (!line.startsWith("prog")) videoBusy = false;
    }

    private void startVideoJob(final Uri uri, final int purpose) {
        videoBusy = true;
        final String label = displayName(uri);
        new Thread(() -> {
            File base = getExternalFilesDir(null);
            if (base == null) base = getFilesDir();
            File dir = new File(base, purpose == VideoJobs.PURPOSE_FONT ? "fonts" : purpose == VideoJobs.PURPOSE_VIDEOREF ? "videorefs" : purpose == VideoJobs.PURPOSE_SCREEN ? "videos" : (purpose == VideoJobs.PURPOSE_POSE ? "poses" : (purpose == VideoJobs.PURPOSE_AUDIO ? "audio" : (purpose == VideoJobs.PURPOSE_FILE ? "imports" : "images"))));
            if (!dir.mkdirs() && !dir.isDirectory()) { postVideoLine("err\t" + purpose + "\tНет места для файлов"); return; }
            String stem = purpose == VideoJobs.PURPOSE_FILE ? label.replaceAll("[^\\p{L}\\p{N}._ -]", "_") : label.replaceAll("[^A-Za-z0-9._-]", "_");
            if (stem.length() > 40) stem = stem.substring(0, 40);
            String ext = (purpose == VideoJobs.PURPOSE_SCREEN || purpose == VideoJobs.PURPOSE_VIDEOREF) ? ".pvid" : (purpose == VideoJobs.PURPOSE_POSE ? ".ppse" : (purpose == VideoJobs.PURPOSE_AUDIO ? ".wav" : (purpose == VideoJobs.PURPOSE_FILE ? ".prismpack" : (purpose == VideoJobs.PURPOSE_FONT ? ".pfont" : ""))));
            if (purpose == VideoJobs.PURPOSE_IMAGE_MASK || purpose == VideoJobs.PURPOSE_IMAGE_TEX) ext = stem.toLowerCase().endsWith(".jpg") || stem.toLowerCase().endsWith(".jpeg") ? ".jpg" : ".png";
            File out = new File(dir, System.currentTimeMillis() + "_" + stem + ext);
            postVideoLine("prog\t" + purpose + "\t0\tЧитаю файл…");
            if (purpose == VideoJobs.PURPOSE_FONT) FontJob.pack(this, uri, label, out, this::postVideoLine);
            else if (purpose == VideoJobs.PURPOSE_VIDEOREF) VideoRefJob.pack(this, uri, label, out, this::postVideoLine);
            else if (purpose == VideoJobs.PURPOSE_SCREEN) VideoJobs.packVideo(this, uri, label, out, this::postVideoLine);
            else if (purpose == VideoJobs.PURPOSE_POSE) VideoJobs.extractPoseFromVideo(this, uri, label, out, this::postVideoLine);
            else if (purpose == VideoJobs.PURPOSE_AUDIO) AudioJobs.decodeToWav(this, uri, label, out, this::postVideoLine);
            else VideoJobs.copyImage(this, uri, label, out, purpose, this::postVideoLine);
        }, "video-job").start();
    }

    /** Вызывается из C++ несколько раз в секунду. Возвращает пути скопированных файлов через \n или null. */
    public synchronized String takePending() {
        if (pending.isEmpty()) return null;
        StringBuilder sb = new StringBuilder();
        for (String p : pending) sb.append(p).append('\n');
        pending.clear();
        return sb.toString();
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req == REQ_DIR) {
            if (res == RESULT_OK) {
                exportDir.onPicked(data);
                Toast.makeText(this, "Папка экспорта: " + exportDir.label(), Toast.LENGTH_SHORT).show();
            }
            return;
        }
        if (req == REQ_VIDEO) {
            if (res == RESULT_OK && data != null && data.getData() != null) startVideoJob(data.getData(), videoPurpose);
            return;
        }
        if (req != REQ_PICK || res != RESULT_OK || data == null) return;
        List<Uri> uris = new ArrayList<>();
        ClipData cd = data.getClipData();
        if (cd != null) for (int i = 0; i < cd.getItemCount(); i++) uris.add(cd.getItemAt(i).getUri());
        else if (data.getData() != null) uris.add(data.getData());
        importUris(uris);
    }

    private void handleIntent(Intent intent) {
        if (intent == null || !Intent.ACTION_VIEW.equals(intent.getAction()) || intent.getData() == null) return;
        List<Uri> uris = new ArrayList<>();
        uris.add(intent.getData());
        importUris(uris);
    }

    private void importUris(final List<Uri> uris) {
        new Thread(() -> {
            File base = getExternalFilesDir(null);
            if (base == null) base = getFilesDir();
            File dir = new File(base, "models/" + System.currentTimeMillis());
            if (!dir.mkdirs() && !dir.isDirectory()) return;
            List<String> done = new ArrayList<>();
            for (Uri u : uris) {
                String name = displayName(u);
                File out = new File(dir, name);
                try (InputStream in = getContentResolver().openInputStream(u); OutputStream os = new FileOutputStream(out)) {
                    if (in == null) continue;
                    byte[] buf = new byte[1 << 16];
                    int n;
                    while ((n = in.read(buf)) > 0) os.write(buf, 0, n);
                    done.add(out.getAbsolutePath());
                } catch (Exception e) {
                    runOnUiThread(() -> Toast.makeText(this, "Не удалось прочитать файл: " + e.getMessage(), Toast.LENGTH_LONG).show());
                }
            }
            synchronized (this) {
                // модельные файлы идут первыми: остальное (mtl, bin, текстуры) нативный код найдёт рядом по имени
                pending.addAll(done);
            }
        }, "import").start();
    }

    private String displayName(Uri u) {
        String name = null;
        if ("content".equals(u.getScheme())) {
            try (Cursor c = getContentResolver().query(u, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                if (c != null && c.moveToFirst()) name = c.getString(0);
            } catch (Exception ignored) { }
        }
        if (name == null) name = u.getLastPathSegment();
        if (name == null) name = "model.bin";
        name = name.replace('/', '_').replace('\\', '_');
        return name;
    }
}
