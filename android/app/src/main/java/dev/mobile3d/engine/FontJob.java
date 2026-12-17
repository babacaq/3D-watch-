package dev.mobile3d.engine;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.fonts.Font;
import android.graphics.fonts.FontFamily;
import android.net.Uri;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.zip.Deflater;

/**
 * Менеджер шрифтов: берёт любой .ttf/.otf и строит пакет .pfont (атлас глифов, как делает tools/gen_font.py).
 * Формат пакета описан в engine/ui.cpp (parsePack). В пакет идут латиница, цифры, кириллица, ° < > и значки интерфейса.
 * Не проверялось на устройстве: при любой ошибке в приложение придёт сообщение, а шрифт останется прежним.
 */
final class FontJob {
    private static final int SIZE = 44, ATLAS_W = 1024, ATLAS_MAX_H = 2048, PAD = 2;

    private FontJob() { }

    private static String charset() {
        StringBuilder sb = new StringBuilder();
        for (int c = 32; c < 127; c++) sb.append((char) c);
        for (int c = 0x410; c < 0x450; c++) sb.append((char) c);
        sb.append('Ё').append('ё');
        sb.append("°×±…—·№«»’–•←→↑↓−⌫▸▾");
        return sb.toString();
    }

    static void pack(Context ctx, Uri uri, String label, File out, VideoJobs.Sink sink) {
        final int P = VideoJobs.PURPOSE_FONT;
        File tmp = new File(ctx.getCacheDir(), "font_in_" + System.nanoTime());
        try {
            sink.post(VideoJobs.line("prog", P, "10", "Читаю шрифт…"));
            try (InputStream in = ctx.getContentResolver().openInputStream(uri); FileOutputStream fo = new FileOutputStream(tmp)) {
                if (in == null) { sink.post(VideoJobs.line("err", P, "Не удалось открыть файл", null)); return; }
                byte[] buf = new byte[65536];
                long total = 0;
                int n;
                while ((n = in.read(buf)) > 0) {
                    total += n;
                    if (total > 40L * 1024 * 1024) { sink.post(VideoJobs.line("err", P, "Файл шрифта больше 40 МБ", null)); return; }
                    fo.write(buf, 0, n);
                }
            }
            Typeface tf;
            try {
                Font font = new Font.Builder(tmp).build();  // бросает исключение, если это не шрифт
                tf = new Typeface.CustomFallbackBuilder(new FontFamily.Builder(font).build()).build();
            } catch (Exception e) {
                sink.post(VideoJobs.line("err", P, "Это не шрифт .ttf/.otf или файл повреждён", null));
                return;
            }
            Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
            paint.setTypeface(tf);
            paint.setTextSize(SIZE);
            paint.setColor(Color.WHITE);
            Paint.FontMetrics fm = paint.getFontMetrics();

            sink.post(VideoJobs.line("prog", P, "30", "Рисую буквы…"));
            Bitmap bmp = Bitmap.createBitmap(ATLAS_W, ATLAS_MAX_H, Bitmap.Config.ARGB_8888);
            Canvas cv = new Canvas(bmp);
            String cs = charset();
            ArrayList<float[]> glyphs = new ArrayList<>();  // code, x, y, w, h, xoff, yoff, adv
            int x = 2, y = 2, rowH = 0;
            Rect r = new Rect();
            boolean hasA = false, hasDigit = true;
            for (int i = 0; i < cs.length(); i++) {
                String ch = cs.substring(i, i + 1);
                char c = ch.charAt(0);
                if (c != ' ' && !paint.hasGlyph(ch)) continue;  // в шрифте нет такой буквы: в приложении будет «?»
                float adv = paint.measureText(ch);
                paint.getTextBounds(ch, 0, 1, r);
                if (c == ' ' || r.width() <= 0 || r.height() <= 0) { glyphs.add(new float[]{c, 0, 0, 0, 0, 0, 0, adv}); continue; }
                int gw = r.width() + 2, gh = r.height() + 2;  // запас по пикселю на сглаживание
                int xoff = r.left - 1, yoff = r.top - 1;
                if (x + gw + PAD > ATLAS_W) { x = 2; y += rowH + PAD; rowH = 0; }
                if (y + gh + 2 > ATLAS_MAX_H) { sink.post(VideoJobs.line("err", P, "Шрифт слишком крупный для атласа", null)); return; }
                cv.drawText(ch, x - xoff, y - yoff, paint);
                glyphs.add(new float[]{c, x, y, gw, gh, xoff, yoff, adv});
                x += gw + PAD;
                rowH = Math.max(rowH, gh);
                if (c == 'A' || c == 'a') hasA = true;
            }
            for (char d = '0'; d <= '9'; d++) {
                boolean f = false;
                for (float[] g : glyphs) if ((int) g[0] == d) { f = true; break; }
                hasDigit &= f;
            }
            if (!hasA || !hasDigit) { sink.post(VideoJobs.line("err", P, "В шрифте нет латиницы или цифр", null)); return; }
            int H = (y + rowH + 2 + 3) / 4 * 4;
            sink.post(VideoJobs.line("prog", P, "70", "Собираю пакет…"));
            int[] px = new int[ATLAS_W * H];
            bmp.getPixels(px, 0, ATLAS_W, 0, 0, ATLAS_W, H);
            byte[] a8 = new byte[ATLAS_W * H];
            for (int i = 0; i < a8.length; i++) a8[i] = (byte) (px[i] >>> 24);
            bmp.recycle();

            String name = label == null ? "Font" : label;
            int dot = name.lastIndexOf('.');
            if (dot > 0) name = name.substring(0, dot);
            if (name.length() > 40) name = name.substring(0, 40);
            byte[] nb = name.getBytes(StandardCharsets.UTF_8);
            ByteBuffer hd = ByteBuffer.allocate(36 + nb.length + glyphs.size() * 24).order(ByteOrder.LITTLE_ENDIAN);
            hd.put(new byte[]{'P', 'F', 'N', 'T'});
            hd.putInt(1).putInt(ATLAS_W).putInt(H).putInt(SIZE).putFloat(-fm.ascent).putFloat(fm.descent).putInt(glyphs.size()).putInt(nb.length);
            hd.put(nb);
            for (float[] g : glyphs) {
                hd.putInt((int) g[0]).putShort((short) g[1]).putShort((short) g[2]).putShort((short) g[3]).putShort((short) g[4]);
                hd.putFloat(g[5]).putFloat(g[6]).putFloat(g[7]);
            }
            Deflater df = new Deflater(9);
            df.setInput(a8);
            df.finish();
            ByteArrayOutputStream z = new ByteArrayOutputStream();
            byte[] chunk = new byte[65536];
            while (!df.finished()) z.write(chunk, 0, df.deflate(chunk));
            df.end();
            File part = new File(out.getParentFile(), out.getName() + ".part");
            try (FileOutputStream fo = new FileOutputStream(part)) {
                fo.write(hd.array());
                fo.write(z.toByteArray());
            }
            if (!part.renameTo(out)) { sink.post(VideoJobs.line("err", P, "Не удалось сохранить шрифт", null)); return; }
            sink.post(VideoJobs.line("ok", P, out.getAbsolutePath(), name));
        } catch (Throwable e) {
            sink.post(VideoJobs.line("err", P, "Не удалось добавить шрифт: " + e.getMessage(), null));
        } finally {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
        }
    }
}
