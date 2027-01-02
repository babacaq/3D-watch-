package dev.mobile3d.engine;

import android.app.ActivityManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.os.SystemClock;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;

/**
 * Фоновый рендер MP4. Живёт в отдельном процессе ":render": сворачивание приложения и погашенный экран его не трогают.
 * Нативный код (android_render.cpp) создаёт свой EGL-контекст с pbuffer, открывает копию проекта и присылает кадры сюда,
 * а они уходят в тот же VideoExporter, что и при обычном экспорте.
 * Ход и результат пишутся в файл render_status.txt, откуда их читает окно приложения.
 */
public class RenderForegroundService extends Service {
    static final String ACTION_START = "dev.prismlab.app.RENDER_START";
    static final String ACTION_CANCEL = "dev.prismlab.app.RENDER_CANCEL";
    static final String EXTRA_DATA = "data", EXTRA_JOB = "job", EXTRA_TOTAL = "total", EXTRA_ENGLISH = "en";
    static final String PROCESS_SUFFIX = ":render";

    private static final String CHANNEL_PROGRESS = "render_progress";
    private static final String CHANNEL_DONE = "render_done";
    private static final int ID_PROGRESS = 71;
    private static final int ID_DONE = 72;
    private static final String STATUS_FILE = "render_status.txt";

    private final Handler main = new Handler(Looper.getMainLooper());
    private volatile boolean cancelRequested = false;
    private Thread worker;
    private VideoExporter video;
    private PowerManager.WakeLock wakeLock;
    private boolean english = false;
    private boolean finished = false;
    private int total = 1;
    private long lastNotifyAt = 0, lastStatusAt = 0;
    private volatile int framesDone = 0;

    /** Пока процесс жив, раз в 2 с обновляет файл состояния: по этому окно приложения видит, что рендер идёт. */
    private final Runnable heartbeat = new Runnable() {
        @Override
        public void run() {
            synchronized (RenderForegroundService.this) {
                if (finished || worker == null) return;
                writeStatus(RenderForegroundService.this, "run\t" + framesDone + "\t" + total);
            }
            main.postDelayed(this, 2000);
        }
    };

    private native String nativeRender(String dataDir, String jobPath);

    // ---------------------------------------------------------------- файл состояния (общий для двух процессов)
    static synchronized void writeStatus(Context ctx, String line) {
        try {
            File tmp = new File(ctx.getFilesDir(), STATUS_FILE + "." + android.os.Process.myPid());
            try (FileOutputStream os = new FileOutputStream(tmp)) {
                os.write(line.getBytes(StandardCharsets.UTF_8));
            }
            if (!tmp.renameTo(new File(ctx.getFilesDir(), STATUS_FILE))) tmp.delete();
        } catch (Throwable e) {
            android.util.Log.e("PrismLab", "render status write failed", e);
        }
    }

    static String readStatus(Context ctx) {
        File f = new File(ctx.getFilesDir(), STATUS_FILE);
        if (!f.exists()) return null;
        try (FileInputStream in = new FileInputStream(f)) {
            byte[] buf = new byte[4096];
            int n = 0, r;
            while (n < buf.length && (r = in.read(buf, n, buf.length - n)) > 0) n += r;
            return new String(buf, 0, n, StandardCharsets.UTF_8);
        } catch (Throwable e) {
            return null;
        }
    }

    /** Когда файл состояния обновлялся в последний раз (мс), 0 - файла нет. */
    static long statusTime(Context ctx) {
        return new File(ctx.getFilesDir(), STATUS_FILE).lastModified();
    }

    static void clearStatus(Context ctx) {
        new File(ctx.getFilesDir(), STATUS_FILE).delete();
    }

    static boolean processAlive(Context ctx) {
        try {
            ActivityManager am = (ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
            String name = ctx.getPackageName() + PROCESS_SUFFIX;
            for (ActivityManager.RunningAppProcessInfo p : am.getRunningAppProcesses()) {
                if (name.equals(p.processName)) return true;
            }
            return false;
        } catch (Throwable e) {
            return true;  // не смогли проверить: не объявляем рендер прерванным
        }
    }

    // ---------------------------------------------------------------- жизненный цикл сервиса
    @Override
    public IBinder onBind(Intent intent) { return null; }

    @Override
    public void onCreate() {
        super.onCreate();
        // необработанная ошибка Java в этом процессе попадёт в журнал рендера
        final Thread.UncaughtExceptionHandler previous = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((t, e) -> {
            RenderDiag.log(this, "необработанная ошибка в потоке " + t.getName(), e);
            if (previous != null) previous.uncaughtException(t, e);
        });
        RenderDiag.log(this, "сервис создан, pid " + android.os.Process.myPid());
    }

    @Override
    public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        RenderDiag.log(this, "телефон просит освободить память, уровень " + level);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent == null ? null : intent.getAction();
        if (ACTION_CANCEL.equals(action)) {
            cancelRequested = true;
            RenderDiag.log(this, "нажата отмена");
            if (worker == null) {  // отменять уже нечего: закрываем зависшее состояние
                String s = readStatus(this);
                if (s != null && s.startsWith("run")) writeStatus(this, "fail\t" + text("Экспорт отменён", "Export cancelled"));
                stopSelf(startId);
            } else {
                showProgress(0, true);
                // если рендер завис и не отвечает на отмену, через 20 с останавливаем процесс принудительно
                main.postDelayed(() -> finish("fail\t" + text("Экспорт отменён", "Export cancelled"), null), 20000);
            }
            return START_NOT_STICKY;
        }
        if (!ACTION_START.equals(action)) {
            if (worker == null) stopSelf(startId);
            return START_NOT_STICKY;
        }
        if (worker != null) {  // рендер уже идёт: только подтверждаем foreground
            goForeground();
            return START_NOT_STICKY;
        }
        english = intent.getBooleanExtra(EXTRA_ENGLISH, false);
        total = Math.max(1, intent.getIntExtra(EXTRA_TOTAL, 1));
        createChannels();
        RenderDiag.log(this, "команда запуска, кадров " + total);
        if (!goForeground()) {
            finished = true;
            writeStatus(this, "fail\t" + text("Android не дал запустить фоновый сервис", "Android refused to start the background service"));
            stopSelf(startId);
            return START_NOT_STICKY;
        }
        getSystemService(NotificationManager.class).cancel(ID_DONE);
        acquireWakeLock();
        final String dataDir = intent.getStringExtra(EXTRA_DATA);
        final String jobPath = intent.getStringExtra(EXTRA_JOB);
        worker = new Thread(null, () -> render(dataDir, jobPath), "prism-render", 8L << 20);
        worker.start();
        main.postDelayed(heartbeat, 2000);
        return START_NOT_STICKY;
    }

    /** Android 15+: у фоновых сервисов есть лимит времени; по его окончании сервис обязан остановиться сам. */
    @Override
    public void onTimeout(int startId, int fgsType) {
        cancelRequested = true;
        RenderDiag.log(this, "onTimeout, тип " + fgsType);
        synchronized (this) {
            finished = true;
            writeStatus(this, "fail\t" + text("Android остановил рендер: закончился лимит фоновой работы", "Android stopped the render: background time limit"));
        }
        releaseWakeLock();
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
    }

    @Override
    public void onDestroy() {
        cancelRequested = true;
        RenderDiag.log(this, "сервис остановлен, finished=" + finished);
        releaseWakeLock();
        super.onDestroy();
        // Следующий рендер начнётся в чистом процессе (свежие настройки, папка экспорта и графика).
        // Если поток ещё дописывает файл, процесс не трогаем.
        if (finished || worker == null) android.os.Process.killProcess(android.os.Process.myPid());
    }

    // ---------------------------------------------------------------- рабочий поток
    private void render(String dataDir, String jobPath) {
        String result;
        try {
            RenderDiag.log(this, "загрузка библиотеки");
            System.loadLibrary("prismlab");
            RenderDiag.log(this, "библиотека загружена, создаётся кодер и графика");
            video = new VideoExporter(this, new ExportDir(this));
            result = nativeRender(dataDir == null ? "" : dataDir, jobPath == null ? "" : jobPath);
        } catch (Throwable e) {
            android.util.Log.e("PrismLab", "background render failed", e);
            RenderDiag.log(this, "ошибка фонового рендера", e);
            result = "fail\t" + text("Фоновый рендер остановился из-за ошибки", "The background render stopped with an error");
        }
        Uri saved = null;
        if (video != null) {
            saved = video.savedUri();
            video.cancel();  // освобождает кодер и временный файл, если что-то осталось
        }
        final String line = result == null ? "fail\t" : result;
        final Uri uri = saved;
        main.post(() -> finish(line, uri));
    }

    private void finish(String result, Uri uri) {
        if (finished) return;
        boolean ok = result.startsWith("ok\t");
        RenderDiag.log(this, "итог: " + result.replace('\t', ' '));
        synchronized (this) {
            finished = true;
            writeStatus(this, result);
        }
        releaseWakeLock();
        stopForeground(STOP_FOREGROUND_REMOVE);
        if (!cancelRequested || ok) notifyDone(ok, result.substring(result.indexOf('\t') + 1), uri);
        stopSelf();
    }

    // ---------------------------------------------------------------- вызывается из C++
    public boolean videoBegin(int w, int h, int fps, int mbps, String name) { return video.begin(w, h, fps, mbps, name); }
    public boolean videoFrame(ByteBuffer rgba, int w, int h, int index) { return video.frame(rgba, w, h, index); }
    public boolean videoEnd() { return video.end(); }
    public void videoAudio(String wavPath) { video.attachAudio(wavPath); }
    public void videoCancel() { video.cancel(); }
    public boolean isCancelled() { return cancelRequested; }
    public void onStage(String line) { RenderDiag.log(this, line); }

    public void onProgress(int done, int all) {
        total = Math.max(1, all);
        framesDone = done;
        long now = SystemClock.elapsedRealtime();
        if (now - lastStatusAt >= 250) {
            lastStatusAt = now;
            synchronized (this) {
                if (!finished) writeStatus(this, "run\t" + done + "\t" + total);
            }
        }
        // Android отбрасывает слишком частые обновления уведомлений: не чаще раза в 0,7 с
        if (now - lastNotifyAt >= 700 || done >= total) {
            lastNotifyAt = now;
            main.post(() -> { if (!finished) showProgress(done, false); });
        }
    }

    // ---------------------------------------------------------------- уведомления
    private String text(String ru, String en) { return english ? en : ru; }

    private void createChannels() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        NotificationChannel p = new NotificationChannel(CHANNEL_PROGRESS, text("Ход рендера", "Render progress"), NotificationManager.IMPORTANCE_LOW);
        NotificationChannel d = new NotificationChannel(CHANNEL_DONE, text("Рендер завершён", "Render finished"), NotificationManager.IMPORTANCE_DEFAULT);
        nm.createNotificationChannel(p);
        nm.createNotificationChannel(d);
    }

    private PendingIntent openApp() {
        Intent i = new Intent(this, MainActivity.class).setAction(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        return PendingIntent.getActivity(this, 1, i, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    private Notification progressNotification(int done, boolean stopping) {
        int percent = (int) Math.min(100, done * 100L / total);
        String line = stopping ? text("Останавливаю рендер…", "Stopping the render…")
                : text("Рендер видео: " + percent + "% (кадр " + done + " / " + total + ")",
                       "Rendering video: " + percent + "% (frame " + done + " / " + total + ")");
        Notification.Builder b = new Notification.Builder(this, CHANNEL_PROGRESS)
                .setSmallIcon(android.R.drawable.stat_sys_download)
                .setContentTitle(line)
                .setProgress(total, Math.min(done, total), stopping)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setContentIntent(openApp());
        if (Build.VERSION.SDK_INT >= 31) b.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        if (!stopping) {
            PendingIntent cancel = PendingIntent.getService(this, 2,
                    new Intent(this, RenderForegroundService.class).setAction(ACTION_CANCEL),
                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
            b.addAction(new Notification.Action.Builder((android.graphics.drawable.Icon) null,
                    text("Отменить рендер", "Cancel render"), cancel).build());
        }
        return b.build();
    }

    private int lastDone = 0;

    private void showProgress(int done, boolean stopping) {
        if (stopping) done = lastDone;
        else if (cancelRequested) return;
        lastDone = done;
        getSystemService(NotificationManager.class).notify(ID_PROGRESS, progressNotification(done, stopping));
    }

    private boolean goForeground() {
        Notification n = progressNotification(lastDone, false);
        // Android 15+: mediaProcessing, раньше: dataSync (этот тип есть на всех версиях, начиная с minSdk)
        if (Build.VERSION.SDK_INT >= 35) {
            try {
                startForeground(ID_PROGRESS, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROCESSING);
                RenderDiag.log(this, "foreground: mediaProcessing");
                return true;
            } catch (Throwable e) {
                android.util.Log.w("PrismLab", "mediaProcessing refused, trying dataSync", e);
                RenderDiag.log(this, "mediaProcessing отклонён", e);
            }
        }
        try {
            startForeground(ID_PROGRESS, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
            RenderDiag.log(this, "foreground: dataSync");
            return true;
        } catch (Throwable e) {
            android.util.Log.e("PrismLab", "startForeground failed", e);
            RenderDiag.log(this, "startForeground не удался", e);
            return false;
        }
    }

    private void notifyDone(boolean ok, String message, Uri uri) {
        PendingIntent tap = openApp();
        if (ok && uri != null) {
            Intent view = new Intent(Intent.ACTION_VIEW).setDataAndType(uri, "video/mp4")
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            tap = PendingIntent.getActivity(this, 3, view, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        }
        String line = ok ? text("Рендер завершён! Нажмите, чтобы открыть видео", "Render finished! Tap to open the video")
                : text("Рендер не выполнен: " + message, "The render failed");
        Notification n = new Notification.Builder(this, CHANNEL_DONE)
                .setSmallIcon(android.R.drawable.stat_sys_download_done)
                .setContentTitle("PrismLab")
                .setContentText(line)
                .setStyle(new Notification.BigTextStyle().bigText(line))
                .setContentIntent(tap)
                .setAutoCancel(true)
                .build();
        getSystemService(NotificationManager.class).notify(ID_DONE, n);
    }

    // ---------------------------------------------------------------- процессор не засыпает
    private void acquireWakeLock() {
        try {
            PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
            wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "PrismLab:render");
            wakeLock.setReferenceCounted(false);
            wakeLock.acquire(6 * 60 * 60 * 1000L);
        } catch (Throwable e) {
            android.util.Log.w("PrismLab", "wake lock failed", e);
        }
    }

    private void releaseWakeLock() {
        try { if (wakeLock != null && wakeLock.isHeld()) wakeLock.release(); } catch (Throwable ignored) { }
        wakeLock = null;
    }
}
