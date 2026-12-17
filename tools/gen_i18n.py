#!/usr/bin/env python3
"""Собирает engine/i18n_en.inc из tools/i18n/en_*.py (русская строка -> английская).

  python3 tools/gen_i18n.py          # пересобрать словарь
  python3 tools/gen_i18n.py --check  # показать русские строки интерфейса, которых нет в словаре

Чтобы добавить язык-перевод для новой надписи, допишите пару в любой tools/i18n/en_*.py (или новый файл en_N.py)
и запустите скрипт. Ключ - ровно та строка, что стоит в коде в кавычках."""
import glob
import importlib.util
import os
import re
import sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = {}
for f in sorted(glob.glob(os.path.join(root, 'tools', 'i18n', 'en_*.py'))):
    spec = importlib.util.spec_from_file_location(os.path.basename(f)[:-3], f)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    for k, v in m.D.items():
        D[k.strip()] = v.strip()

# все русские строки в коде интерфейса
strs = {}
for f in sorted(glob.glob(os.path.join(root, 'engine', '*.cpp')) + glob.glob(os.path.join(root, 'engine', '*.h'))):
    t = re.sub(r'//[^\n]*', '', open(f, encoding='utf8').read())
    for m in re.finditer(r'R?"((?:[^"\\\n]|\\.)*)"', t):
        s = m.group(1)
        if re.search('[А-Яа-яЁё]', s):
            s = s.replace('\\n', '\n').replace('\\"', '"').replace('\\\\', '\\')
            strs[s] = f

if '--check' in sys.argv:
    miss = [s for s in strs if s.strip() not in D]
    for s in miss:
        print(os.path.basename(strs[s]), repr(s))
    print(len(miss), 'без перевода из', len(strs))
    sys.exit(1 if miss else 0)

def esc(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n') + '"'

rows = []
for s in sorted(strs):
    en = D.get(s.strip())
    if en is None:
        continue
    lead = s[:len(s) - len(s.lstrip())]
    trail = s[len(s.rstrip()):]
    rows.append((s, lead + en + trail))
# переводы без найденного в коде ключа тоже полезны (строки, собранные в других местах)
code_keys = {s.strip() for s in strs}
for k, v in sorted(D.items()):
    if k not in code_keys:
        rows.append((k, v))
with open(os.path.join(root, 'engine', 'i18n_en.inc'), 'w', encoding='utf8') as f:
    f.write('// Создано tools/gen_i18n.py из tools/i18n/en_*.py. Не править руками.\n')
    for k, v in rows:
        f.write('{%s, %s},\n' % (esc(k), esc(v)))
print(len(rows), 'строк в словаре')
