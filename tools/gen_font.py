#!/usr/bin/env python3
"""Шрифты PrismLab.

  python3 tools/gen_font.py                      # пересобрать встроенный Inter Medium -> engine/font_data.inc
  python3 tools/gen_font.py MyFont.ttf           # сделать пакет MyFont.pfont для приложения (любой .ttf / .otf)
  python3 tools/gen_font.py MyFont.otf out.pfont [--name "Моё имя"] [--size 44]

Готовый .pfont можно положить в папку fonts приложения (Android/data/dev.prismlab.app/files/fonts) и выбрать в
Настройки -> Шрифт. На телефоне то же самое делает кнопка «Добавить шрифт»: она берёт .ttf/.otf и сама строит пакет.

В пакет попадают: латиница, цифры, кириллица (включая Ё/ё), знаки ° × ± … — · № « » ’ – • ← → ↑ ↓ − ⌫ ▸ ▾ и < >.
Шрифт без кириллицы подойдёт для английского интерфейса; русские буквы в нём заменятся на «?».
Встроенный Inter: SIL OFL 1.1 (The Inter Project Authors)."""
import os
import struct
import sys
import zlib

from PIL import Image, ImageDraw, ImageFont

SIZE = 44
BUILTIN = '/usr/share/fonts/opentype/inter/Inter-Medium.otf'
CHARS = [chr(c) for c in range(32, 127)]
CHARS += [chr(c) for c in range(0x410, 0x450)] + ['Ё', 'ё']
CHARS += list('°×±…—·№«»’–•←→↑↓−⌫▸▾')


def has_glyph(font, ch):
    """True, если в шрифте есть настоящий глиф (а не пустая «рамка»/notdef)."""
    if ch == ' ':
        return True
    try:
        m = font.getmask(ch)
        nd = font.getmask('\uffff')
        return m.size[0] > 0 and (m.getbbox() is not None) and bytes(m) != bytes(nd) or ch in ' '
    except Exception:
        return False


def rasterize(path, size, check=True):
    f = ImageFont.truetype(path, size)
    asc, desc = f.getmetrics()
    W = 1024
    x = y = 2
    rowh = 0
    pad = 2
    glyphs = []
    img = Image.new('L', (W, 2048), 0)
    d = ImageDraw.Draw(img)
    for ch in CHARS:
        if check and not has_glyph(f, ch):
            continue
        adv = f.getlength(ch)
        bb = f.getbbox(ch, anchor='ls')
        if ch == ' ' or bb[2] <= bb[0]:
            glyphs.append((ord(ch), 0, 0, 0, 0, 0.0, 0.0, adv))
            continue
        gw, gh = bb[2] - bb[0], bb[3] - bb[1]
        if x + gw + pad > W:
            x = 2
            y += rowh + pad
            rowh = 0
        d.text((x - bb[0], y - bb[1]), ch, font=f, fill=255, anchor='ls')
        glyphs.append((ord(ch), x, y, gw, gh, float(bb[0]), float(bb[1]), adv))
        x += gw + pad
        rowh = max(rowh, gh)
    H = (y + rowh + 2 + 3) // 4 * 4
    return img.crop((0, 0, W, H)), glyphs, float(asc), float(desc)


def write_inc(path_inc, img, glyphs, asc, desc, size):
    W, H = img.size
    comp = zlib.compress(img.tobytes(), 9)
    with open(path_inc, 'w') as o:
        o.write('// Сгенерировано tools/gen_font.py. Inter Medium (SIL OFL 1.1), размер %d px.\n' % size)
        o.write('static const int kFontAtlasW = %d, kFontAtlasH = %d, kFontSize = %d;\n' % (W, H, size))
        o.write('static const float kFontAscent = %.2ff, kFontDescent = %.2ff;\n' % (asc, desc))
        o.write('struct GlyphInfo { int code; short x, y, w, h; float xoff, yoff, adv; };\n')
        o.write('static const GlyphInfo kGlyphs[] = {\n')
        for g in glyphs:
            o.write('  {%d,%d,%d,%d,%d,%.1ff,%.1ff,%.3ff},\n' % (g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7]))
        o.write('};\nstatic const int kGlyphCount = %d;\n' % len(glyphs))
        o.write('static const unsigned kFontZSize = %d;\nstatic const unsigned char kFontZ[] = {' % len(comp))
        for i, b in enumerate(comp):
            if i % 24 == 0:
                o.write('\n')
            o.write('%d,' % b)
        o.write('\n};\n')


def write_pfont(path, img, glyphs, asc, desc, size, name):
    W, H = img.size
    nb = name.encode('utf8')[:200]
    out = bytearray(b'PFNT')
    out += struct.pack('<IIIIffII', 1, W, H, size, asc, desc, len(glyphs), len(nb))
    out += nb
    for g in glyphs:
        out += struct.pack('<ihhhhfff', g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7])
    out += zlib.compress(img.tobytes(), 9)
    with open(path, 'wb') as f:
        f.write(out)


def main(argv):
    args = [a for a in argv[1:] if not a.startswith('--')]
    opts = {}
    it = iter(argv[1:])
    for a in it:
        if a.startswith('--'):
            opts[a[2:]] = next(it, '')
            if opts[a[2:]] in args:
                args.remove(opts[a[2:]])
    size = int(opts.get('size', SIZE))
    if not args:
        img, glyphs, asc, desc = rasterize(BUILTIN, SIZE, check=False)
        root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        write_inc(os.path.join(root, 'engine', 'font_data.inc'), img, glyphs, asc, desc, SIZE)
        print('встроенный шрифт: атлас', img.size, 'глифов', len(glyphs))
        return 0
    src = args[0]
    out = args[1] if len(args) > 1 else os.path.splitext(src)[0] + '.pfont'
    name = opts.get('name') or os.path.splitext(os.path.basename(src))[0]
    img, glyphs, asc, desc = rasterize(src, size)
    codes = {g[0] for g in glyphs}
    cyr = all(c in codes for c in list(range(0x410, 0x450)) + [0x401, 0x451])
    lat = all(ord(c) in codes for c in 'AZaz')
    dig = all(ord(c) in codes for c in '0123456789')
    sym = all(c in codes for c in (0xB0, ord('<'), ord('>')))
    write_pfont(out, img, glyphs, asc, desc, size, name)
    print(out, 'глифов', len(glyphs), 'кириллица' if cyr else 'БЕЗ кириллицы', 'латиница' if lat else 'БЕЗ латиницы',
          'цифры' if dig else 'БЕЗ цифр', '° < >' if sym else 'нет ° < >')
    return 0 if (lat and dig) else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv))
