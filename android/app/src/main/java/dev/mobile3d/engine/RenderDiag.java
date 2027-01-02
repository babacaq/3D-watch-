package dev.mobile3d.engine;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.os.Build;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.PrintWriter;
import java.io.StringWriter;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * Диагностика фонового рендера. Процесс ":render" пишет этапы в render_log.txt; если он пропал, не оставив результата,
 * окно приложения добавляет к журналу причину завершения, которую сообщает Android, и сохраняет всё в один отчёт.
 */
final class RenderDiag {
    private static final String LOG_FILE = "render_log.txt";
    private static final int LOG_LIMIT = 64 * 1024;

    private RenderDiag() { }

    /** Новый журнал (его начинает окно приложения перед запуском сервиса). */
    static synchronized void start(Context ctx, String header) {
        write(ctx, "start=" + System.currentTimeMillis() + "\n" + header + "\n", false);
    }

    static synchronized void log(Context ctx, String line) {
        File f = new File(ctx.getFilesDir(), LOG_FILE);
        if (f.length() > LOG_LIMIT) return;
        String time = new SimpleDateFormat("HH:mm:ss.SSS", Locale.US).format(new Date());
        write(ctx, time + " " + line + "\n", true);
    }

    static void log(Context ctx, String line, Throwable e) {
        StringWriter s = new StringWriter();
        e.printStackTrace(new PrintWriter(s));
        log(ctx, line + "\n" + s);
    }

    private static void write(Context ctx, String text, boolean append) {
        try (FileOutputStream os = new FileOutputStream(new File(ctx.getFilesDir(), LOG_FILE), append)) {
            os.write(text.getBytes(StandardCharsets.UTF_8));
        } catch (Throwable ignored) { }
    }

    static String read(Context ctx) {
        try (FileInputStream in = new FileInputStream(new File(ctx.getFilesDir(), LOG_FILE))) {
            byte[] buf = new byte[LOG_LIMIT + 8192];
            int n = 0, r;
            while (n < buf.length && (r = in.read(buf, n, buf.length - n)) > 0) n += r;
            return new String(buf, 0, n, StandardCharsets.UTF_8);
        } catch (Throwable e) {
            return "";
        }
    }

    private static long startedAt(String log) {
        try {
            if (log.startsWith("start=")) return Long.parseLong(log.substring(6, log.indexOf('\n')).trim());
        } catch (Throwable ignored) { }
        return 0;
    }

    /** Запись Android о том, как завершился процесс ":render" в этот запуск (Android 11+). */
    private static ApplicationExitInfo lastExit(Context ctx, long since) {
        if (Build.VERSION.SDK_INT < 30 || since <= 0) return null;
        try {
            ActivityManager am = (ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
            String name = ctx.getPackageName() + RenderForegroundService.PROCESS_SUFFIX;
            for (ApplicationExitInfo i : am.getHistoricalProcessExitReasons(ctx.getPackageName(), 0, 32)) {
                if (name.equals(i.getProcessName()) && i.getTimestamp() >= since - 2000) return i;  // список идёт от новых к старым
            }
        } catch (Throwable ignored) { }
        return null;
    }

    private static String shortReason(ApplicationExitInfo i) {
        if (i == null) return "причина неизвестна";
        switch (i.getReason()) {
            case ApplicationExitInfo.REASON_CRASH_NATIVE: return "сбой в коде рендера (сигнал " + i.getStatus() + ")";
            case ApplicationExitInfo.REASON_CRASH: return "ошибка в Java-коде";
            case ApplicationExitInfo.REASON_LOW_MEMORY: return "не хватило памяти";
            case ApplicationExitInfo.REASON_SIGNALED: return "телефон завершил процесс (сигнал " + i.getStatus() + ")";
            case ApplicationExitInfo.REASON_ANR: return "процесс перестал отвечать";
            case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE: return "телефон остановил процесс за расход ресурсов";
            case ApplicationExitInfo.REASON_USER_REQUESTED:
            case ApplicationExitInfo.REASON_USER_STOPPED: return "приложение остановили (вручную или очисткой телефона)";
            case ApplicationExitInfo.REASON_EXIT_SELF: return "процесс завершился сам (код " + i.getStatus() + ")";
            default: return "телефон остановил процесс (код " + i.getReason() + ")";
        }
    }

    /** Читаемые куски из трассы сбоя (для нативного сбоя это двоичный файл с именами библиотек и функций). */
    private static String trace(ApplicationExitInfo i) {
        if (i == null || Build.VERSION.SDK_INT < 30) return "";
        try (InputStream in = i.getTraceInputStream()) {
            if (in == null) return "";
            byte[] buf = new byte[512 * 1024];
            int n = 0, r;
            while (n < buf.length && (r = in.read(buf, n, buf.length - n)) > 0) n += r;
            List<String> out = new ArrayList<>();
            StringBuilder run = new StringBuilder();
            for (int k = 0; k <= n && out.size() < 120; k++) {
                int c = k < n ? buf[k] & 255 : 0;
                if (c >= 32 && c < 127) { run.append((char) c); continue; }
                String s = run.toString();
                run.setLength(0);
                if (s.length() < 4) continue;
                String low = s.toLowerCase(Locale.US);
                if (low.contains(".so") || low.contains("eng") || low.contains("sig") || low.contains("abort")
                        || low.contains("egl") || low.contains("prism") || low.contains("java")) {
                    if (!out.contains(s)) out.add(s.length() > 200 ? s.substring(0, 200) : s);
                }
            }
            return String.join("\n", out);
        } catch (Throwable e) {
            return "";
        }
    }

    /** Итог для окна: короткая причина и полный текст отчёта. */
    static String[] report(Context ctx, String headline) {
        String log = read(ctx);
        ApplicationExitInfo info = lastExit(ctx, startedAt(log));
        String reason = shortReason(info);
        StringBuilder s = new StringBuilder();
        s.append("PrismLab: отчёт о фоновом рендере\n").append(headline).append('\n');
        s.append("Телефон: ").append(Build.MANUFACTURER).append(' ').append(Build.MODEL).append(", Android API ").append(Build.VERSION.SDK_INT).append('\n');
        s.append("Причина по данным Android: ").append(reason).append('\n');
        if (info != null) {
            s.append("reason=").append(info.getReason()).append(" status=").append(info.getStatus())
                    .append(" importance=").append(info.getImportance()).append(" pss=").append(info.getPss())
                    .append(" rss=").append(info.getRss()).append('\n');
            if (info.getDescription() != null) s.append("description=").append(info.getDescription()).append('\n');
        }
        s.append("\n--- этапы ---\n").append(log);
        String t = trace(info);
        if (!t.isEmpty()) s.append("\n--- трасса ---\n").append(t).append('\n');
        return new String[]{reason, s.toString()};
    }
}
