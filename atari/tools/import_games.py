#!/usr/bin/env python3
"""Copy the Atari ROMs and games from atari800/ into disk_files/atari/.

The f64OS file system has these limits:
  - a file name has 15 characters or fewer,
  - a directory holds 64 entries (one of them is '..').
So each game gets a short name, and each leaf directory holds 60 files or
fewer. The catalogs in /atari/cat/<type>/<letter>.txt give the long name
and the Forth command that starts each game.

Usage (from the repository root):
  python3 atari/tools/import_games.py [--src atari800] [--types cart,cas,xex,atr]
                                      [--letters AB] [--clean]

The copies are not for git: .gitignore excludes them.
"""
import argparse, os, re, shutil, sys

PER_DIR = 60
TYPES = {
    'cart': ('.', ('.bin', '.car', '.rom')),
    'cas':  ('.', ('.cas',)),
    'xex':  ('Games [XEX] (2448)', ('.xex', '.com', '.exe', '.obj')),
    'atr':  ('Games [ATR] (5084)', ('.atr', '.xfd')),
}
ROMS = {'ATARIXL.ROM': 'atarixl.rom', 'ATARIOSB.ROM': 'atariosb.rom',
        'ATARIBAS.ROM': 'ataribas.rom'}


def short_name(title, ext, used):
    base = re.sub(r'\(.*', '', title)            # drop "(year)(publisher)..."
    base = re.sub(r'[^a-z0-9]', '', base.lower()) or 'game'
    stem = base[:15 - len(ext)]
    name = stem + ext
    n = 1
    while name in used:
        suffix = str(n)
        name = stem[:15 - len(ext) - len(suffix)] + suffix + ext
        n += 1
    used.add(name)
    return name


def command(title):
    osb = '[OSb]' in title
    basic = '[Basic]' in title or '[BASIC]' in title
    if osb and basic:
        return 'ATARI-B800'
    if osb:
        return 'ATARI-800'
    if basic:
        return 'ATARI-BASIC'
    return 'ATARI'


def letter_of(title):
    c = title[:1].upper()
    return c.lower() if c.isalpha() else '0'


def collect(src, kind):
    sub, exts = TYPES[kind]
    root = os.path.join(src, sub)
    out = []
    if sub == '.':
        for f in sorted(os.listdir(root)):
            p = os.path.join(root, f)
            if os.path.isfile(p) and f.lower().endswith(exts):
                out.append(p)
    else:
        for dirpath, _, names in os.walk(root):
            for f in sorted(names):
                if f.lower().endswith(exts):
                    out.append(os.path.join(dirpath, f))
        out.sort(key=lambda p: os.path.basename(p).lower())
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--src', default='atari800')
    ap.add_argument('--dst', default=os.path.join('disk_files', 'atari'))
    ap.add_argument('--types', default='cart,cas,xex,atr')
    ap.add_argument('--letters', default='', help='only titles that start with these letters (0 = digits)')
    ap.add_argument('--clean', action='store_true', help='remove old game copies first')
    a = ap.parse_args()

    os.makedirs(os.path.join(a.dst, 'roms'), exist_ok=True)
    for src_name, dst_name in ROMS.items():
        p = os.path.join(a.src, 'OS', src_name)
        if os.path.isfile(p):
            shutil.copyfile(p, os.path.join(a.dst, 'roms', dst_name))
            print('ROM  %s -> /atari/roms/%s' % (src_name, dst_name))
        else:
            print('ROM  %s not found' % p, file=sys.stderr)

    letters = a.letters.lower()
    total = 0
    for kind in [t for t in a.types.split(',') if t]:
        kdir = os.path.join(a.dst, kind)
        cdir = os.path.join(a.dst, 'cat', kind)
        if a.clean:
            for d in (kdir, cdir):
                if os.path.isdir(d) and os.path.abspath(d).startswith(os.path.abspath(a.dst)):
                    shutil.rmtree(d)
        groups = {}
        for p in collect(a.src, kind):
            title = os.path.basename(p)
            l = letter_of(title)
            if letters and l not in letters:
                continue
            groups.setdefault(l, []).append(p)
        for l, paths in sorted(groups.items()):
            lines = []
            for i in range(0, len(paths), PER_DIR):
                chunk = paths[i:i + PER_DIR]
                part = str(i // PER_DIR + 1)
                d = os.path.join(kdir, l, part)
                os.makedirs(d, exist_ok=True)
                used = set()
                for p in chunk:
                    title = os.path.basename(p)
                    ext = os.path.splitext(title)[1].lower()
                    name = short_name(os.path.splitext(title)[0], ext, used)
                    shutil.copyfile(p, os.path.join(d, name))
                    fpath = '/atari/%s/%s/%s/%s' % (kind, l, part, name)
                    lines.append('%-12s %-32s %s' % (command(title), fpath, title))
                    total += 1
            os.makedirs(cdir, exist_ok=True)
            with open(os.path.join(cdir, l + '.txt'), 'w', newline='\n',
                      encoding='ascii', errors='replace') as f:
                f.write('\n'.join(lines) + '\n')
            print('%-4s %s: %d files' % (kind, l, len(paths)))
    print('%d games copied to %s' % (total, a.dst))


if __name__ == '__main__':
    main()
