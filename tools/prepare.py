#!/usr/bin/env python3
"""Prepares the game data for the port from the user's own copy of Walker.

    prepare.py <disk1.adf> [disk2.adf disk3.adf] | <folder>   [--data DIR] [--raw DIR]

Input: the ADF disk images (standard AmigaDOS disks, also inside .zip files), or a folder that holds them or the already
extracted game files (for example a WHDLoad installation's data folder).

What it does:
  1. reads the ADFs and collects the 25 game files (gmanager.ppp ... speech.ppp; names are matched
     without regard to case, in any sub-folder);
  2. checks each one: RNC header and CRC (the files are RNC ProPack, each with its own key, see
     rnc_keys.txt);
  3. copies them to DATA (default: data/ next to this repository's root) - the folder walker.exe reads;
  4. unpacks them to RAW (default: raw/) - the input of the recompiler (tools/recomp).
  5. compares the files with known_files.txt (SHA-256 of the release the recompiler was written for) and
     says so when they differ.
Nothing is sent anywhere and nothing is written outside DATA and RAW.
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import adf


DISK_MARKERS = ['disk1', 'disk2', 'disk3']


def read_keys():
    keys = {}
    with open(os.path.join(HERE, 'rnc_keys.txt')) as f:
        for line in f:
            p = line.split()
            if len(p) == 2:
                keys[p[0].lower()] = p[1]
    return keys


def read_known():
    known = {}
    path = os.path.join(HERE, 'known_files.txt')
    if os.path.exists(path):
        with open(path) as f:
            for line in f:
                p = line.split()
                if len(p) == 3:
                    known[p[0]] = (p[1], p[2])           # name -> (sha256 packed, sha256 unpacked)
    return known


def sha(path):
    with open(path, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()


def adfs_from_zip(path, work, depth=0):
    """.adf members of a zip (also zips inside zips, as in the common ADF collections); read, never run"""
    out = []
    try:
        z = zipfile.ZipFile(path) if isinstance(path, str) else zipfile.ZipFile(path)
    except zipfile.BadZipFile:
        print(f'  skipped: {path} is not a valid zip')
        return out
    for i in z.infolist():
        low = i.filename.lower()
        if low.endswith('.adf') and i.file_size == adf.ADF_SIZE:
            dst = os.path.join(work, 'zipped', f'{len(os.listdir(os.path.join(work, "zipped")))}_' + os.path.basename(i.filename))
            with open(dst, 'wb') as f:
                f.write(z.read(i))
            out.append(dst)
        elif low.endswith('.zip') and depth < 2 and i.file_size < 50 << 20:
            import io
            out += adfs_from_zip(io.BytesIO(z.read(i)), work, depth + 1)
    return out


def disk_note(path):
    """' (known good disk image)' when the disk's CRC32 and SHA-256 are in known_adfs.txt, else ''"""
    kp = os.path.join(HERE, 'known_adfs.txt')
    if not os.path.exists(kp):
        return ''
    try:
        with open(path, 'rb') as f:
            data = f.read()
    except OSError:
        return ''
    crc = f'{zlib.crc32(data) & 0xFFFFFFFF:08x}'
    digest = hashlib.sha256(data).hexdigest()
    with open(kp, encoding='utf-8') as f:
        for line in f:
            p = line.split()
            if len(p) >= 2 and not line.startswith('#') and p[0] == crc and p[1] == digest:
                return f'  [CRC32 {crc}: known good disk image]'
    return f'  [CRC32 {crc}: not in known_adfs.txt]'


def collect(inputs, work):
    """returns {lowercase base name: [paths]} of every file found in the inputs (a collection can hold several releases)"""
    pool = os.path.join(work, 'extracted')
    os.makedirs(pool)
    os.makedirs(os.path.join(work, 'zipped'))
    adfs, folders = [], []
    for p in inputs:
        if os.path.isdir(p):
            folders.append(p)
        elif p.lower().endswith('.adf'):
            adfs.append(p)
        elif p.lower().endswith('.zip'):
            adfs += adfs_from_zip(p, work)
        else:
            sys.exit(f'error: {p}: not an .adf, a .zip or a folder')
    for d in folders:
        for dp, _, fn in os.walk(d):
            for n in fn:
                if n.lower().endswith('.adf'):
                    adfs.append(os.path.join(dp, n))
                elif n.lower().endswith('.zip'):
                    adfs += adfs_from_zip(os.path.join(dp, n), work)
    found = {}
    for n, p in enumerate(sorted(set(adfs))):
        print(f'reading {os.path.basename(p)}' + disk_note(p))
        try:
            adf.extract(os.path.join(pool, f'disk{n + 1}'), [p], quiet=True)
        except adf.AdfError as e:
            print(f'  skipped: {e}')
    for root in [pool] + folders:
        for dp, _, fn in os.walk(root):
            for n in fn:
                found.setdefault(n.lower(), []).append(os.path.join(dp, n))
    return found


def build_rnctool(work):
    exe = os.path.join(work, 'rnctool' + ('.exe' if os.name == 'nt' else ''))
    cc = os.environ.get('CC', 'gcc')
    r = subprocess.run([cc, '-O2', '-o', exe, os.path.join(HERE, 'rnctool.c'), os.path.join(ROOT, 'src', 'rnc.c')],
                       capture_output=True, text=True)
    if r.returncode:
        sys.exit('error: cannot build the RNC unpacker (gcc needed):\n' + r.stderr)
    return exe


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('inputs', nargs='+')
    ap.add_argument('--data', default=os.path.join(ROOT, 'data'))
    ap.add_argument('--raw', default=os.path.join(ROOT, 'raw'))
    a = ap.parse_args()

    keys = read_keys()
    known = read_known()
    with tempfile.TemporaryDirectory() as work:
        found = collect(a.inputs, work)
        missing = [n for n in sorted(keys) if n not in found]
        if missing:
            print(f'\nerror: {len(missing)} of the {len(keys)} game files were not found: {", ".join(missing)}')
            print('Standard AmigaDOS disks hold them as ordinary files. If the ADFs have a custom track format, '
                  'the files cannot be read from them directly; use a WHDLoad installation (its data folder) instead.')
            return 1
        # the game asks for its disks by the small marker files disk1 / disk2 / disk3 in data/
        no_marker = [n for n in DISK_MARKERS if n not in found]
        if no_marker:
            print(f'\nerror: the disk marker files {", ".join(no_marker)} were not found: all three disks are needed')
            return 1
        tool = build_rnctool(work)
        os.makedirs(a.data, exist_ok=True)
        os.makedirs(a.raw, exist_ok=True)
        differ = []
        for n in sorted(keys):
            cands = found[n]
            good = [c for c in cands if n in known and sha(c) == known[n][0]]     # the release the recompiler knows
            src = (good or cands)[0]
            if len(cands) > 1 and good:
                print(f'  {n}: {len(cands)} copies found, using the one that matches the known release')
            with open(src, 'rb') as f:
                head = f.read(4)
            if head != b'RNC\x01':
                print(f'error: {n}: not an RNC ProPack file ({src})')
                return 1
            out = os.path.join(a.raw, n + '.bin')
            r = subprocess.run([tool, 'unp', src, keys[n], out], capture_output=True, text=True)
            if r.returncode:
                print(f'error: {n}: unpacking failed (wrong or damaged file?): {r.stderr.strip()}')
                return 1
            shutil.copyfile(src, os.path.join(a.data, n))
            if n in known and known[n] != (sha(src), sha(out)):
                differ.append(n)
        for n in DISK_MARKERS:
            shutil.copyfile(found[n][0], os.path.join(a.data, n))
        print(f'\nok: {len(keys)} files checked (RNC CRC) -> {a.data}  and unpacked -> {a.raw}')
        if known and differ:
            print(f'warning: {len(differ)} files differ from the release the recompiler was written for '
                  f'({", ".join(differ)}). It may fail or produce a game that does not run.')
        elif known:
            print('the files match the release the recompiler was written for.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
