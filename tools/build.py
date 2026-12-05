#!/usr/bin/env python3
"""Builds the Walker port without bash or MSYS2: the same steps as build.sh, written in Python so that the
launcher can run it with the downloaded toolchain (see bootstrap.ps1).

    build.py [--disks <adf|zip|folder> ...] [--out DIR] [--launcher-only] [--toolchain DIR]

  --disks          first prepare the game data from your own disks (tools/prepare.py): data/ and raw/
  --out DIR        where walker.exe, the launcher, SDL2.dll and data/ go (default: game/ in the repository)
  --launcher-only  only compile the launcher (it holds nothing from the game); used by the bootstrap
  --toolchain DIR  the folder bootstrap.ps1 filled (default: toolchain/ in the repository); without it
                   gcc and SDL2 are taken from the MSYS2 installation (C:\\msys64\\mingw64)

Progress is printed as "[step/total] text" lines, which the launcher shows.
"""
import argparse
import concurrent.futures
import glob
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UNITS = "gm gameover logo frontend nwalker ends speech nwlev1 nwlev2 nwlev3 nwlev4".split()
MAIN_SRC = "main hw display blitter audio native_gm input rnc state crt".split()


def say(step, total, text):
    print(f'[{step}/{total}] {text}', flush=True)


def die(text):
    print('error:', text, flush=True)
    sys.exit(1)


def find_tools(tc):
    """returns (gcc folder, SDL2 folder with include/ lib/ bin/)"""
    gcc_dirs = [os.path.join(tc, 'mingw64', 'bin'), r'C:\msys64\mingw64\bin']
    gcc = next((d for d in gcc_dirs if os.path.exists(os.path.join(d, 'gcc.exe'))), None)
    sdl = None
    for pat in (os.path.join(tc, 'SDL2-*', 'x86_64-w64-mingw32'),):
        hits = sorted(glob.glob(pat))
        if hits:
            sdl = hits[-1]
    if sdl is None and os.path.isdir(r'C:\msys64\mingw64\include\SDL2'):
        sdl = r'C:\msys64\mingw64'
    if not gcc:
        die('no C compiler found (run Walker.bat to download the toolchain)')
    if not sdl:
        die('SDL2 development files not found (run Walker.bat to download the toolchain)')
    return gcc, sdl


def run(cmd, env, what):
    r = subprocess.run(cmd, cwd=ROOT, env=env, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout + r.stderr, flush=True)
        die(f'{what} failed')
    return r


def newer(src, dst):
    return not os.path.exists(dst) or os.path.getmtime(src) > os.path.getmtime(dst)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--disks', nargs='+')
    ap.add_argument('--out', default=os.path.join(ROOT, 'game'))
    ap.add_argument('--launcher-only', action='store_true')
    ap.add_argument('--toolchain', default=os.path.join(ROOT, 'toolchain'))
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    gcc_dir, sdl = find_tools(a.toolchain)
    env = dict(os.environ)
    env['PATH'] = gcc_dir + os.pathsep + env.get('PATH', '')
    gcc = os.path.join(gcc_dir, 'gcc.exe')
    inc = ['-I' + os.path.join(sdl, 'include')]
    libs = ['-L' + os.path.join(sdl, 'lib')]
    py = sys.executable
    os.makedirs(os.path.join(ROOT, 'build', 'obj'), exist_ok=True)

    total = 3 if a.launcher_only else 5
    step = 0

    if a.launcher_only:
        # the launcher: pure Win32, nothing from the game. (A normal build leaves it alone: it is the program
        # that runs this build, and a running exe cannot be overwritten.)
        say(1, total, 'compiling the launcher')
        run([gcc, '-O2', '-mwindows', '-o', os.path.join(out, 'Walker Launcher.exe'), os.path.join(ROOT, 'src', 'launcher.c'),
             '-static-libgcc', '-lcomctl32', '-lcomdlg32'], env, 'launcher compile')
        say(3, total, 'launcher ready')
        return 0

    if a.disks:
        step += 1
        say(step, total, 'reading your disks and unpacking the game files')
        r = subprocess.run([py, '-I', os.path.join(ROOT, 'tools', 'prepare.py')] + a.disks, cwd=ROOT, env=env,
                           capture_output=True, text=True)
        print(r.stdout, flush=True)
        if r.returncode:
            print(r.stderr, flush=True)
            die('the disks could not be used (see above)')
    else:
        step += 1
        say(step, total, 'using the prepared game files')
    if not (os.path.exists(os.path.join(ROOT, 'data', 'gmanager.ppp')) and os.path.exists(os.path.join(ROOT, 'raw', 'gmanager.ppp.bin'))):
        die('game data missing: choose your Walker disks first')

    # entry points found while playing (learned_entries.txt next to walker.exe)
    played = os.path.join(out, 'learned_entries.txt')
    ent = os.path.join(ROOT, 'tools', 'recomp', 'entries_learned.txt')
    if os.path.exists(played) and os.path.getsize(played) > 0:
        lines = set(open(ent).read().split('\n')) | set(open(played).read().split('\n'))
        open(ent, 'w', newline='\n').write('\n'.join(sorted(x for x in lines if x)) + '\n')
        shutil.move(played, os.path.join(ROOT, 'build', 'learned_entries.merged'))

    step += 1
    say(step, total, 'translating the game code (recompiler)')
    wrapper = ("import sys,runpy; sys.path.insert(0, r'%s'); sys.argv = ['recomp.py', '--out', 'gen_all'] + %r; "
               "runpy.run_path(r'%s', run_name='__main__')") % (os.path.join(ROOT, 'tools', 'recomp'), UNITS,
                                                                os.path.join(ROOT, 'tools', 'recomp', 'recomp.py'))
    run([py, '-c', wrapper], env, 'the recompiler')

    step += 1
    say(step, total, 'compiling the game (a few minutes)')
    gf = ['-O1', '-D_WIN32_WINNT=0x0A00', '-I' + os.path.join(ROOT, 'src', 'rt'), '-Wno-unused-label', '-Wno-unused-variable', '-Wno-unused-but-set-variable']
    cf = ['-O2', '-D_WIN32_WINNT=0x0A00', '-I' + os.path.join(ROOT, 'src'), '-I' + os.path.join(ROOT, 'src', 'rt')] + inc
    jobs, objs = [], []
    rt_h = os.path.join(ROOT, 'src', 'rt', 'rt.h')
    for u in UNITS:
        src = os.path.join(ROOT, 'gen_all', u + '.c')
        o = os.path.join(ROOT, 'build', 'obj', f'gen_{u}.o')
        objs.append(o)
        if newer(src, o) or newer(rt_h, o):
            jobs.append([gcc] + gf + ['-c', src, '-o', o])
    for s in MAIN_SRC + ['rt/cpu']:
        src = os.path.join(ROOT, 'src', s + '.c')
        o = os.path.join(ROOT, 'build', 'obj', os.path.basename(s) + '.o')
        objs.append(o)
        jobs.append([gcc] + cf + ['-c', src, '-o', o])

    def compile_one(cmd):
        r = subprocess.run(cmd, cwd=ROOT, env=env, capture_output=True, text=True)
        return cmd[-1], r

    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 2) as ex:
        for name, r in ex.map(compile_one, jobs):
            if r.returncode:
                print(r.stdout + r.stderr, flush=True)
                die(f'compiling {os.path.basename(name)} failed')

    step += 1
    say(step, total, 'linking walker.exe')
    run([gcc, '-o', os.path.join(out, 'walker.exe')] + objs + libs +
        ['-lmingw32', '-lSDL2main', '-lSDL2', '-static-libgcc', '-Wl,--disable-dynamicbase,--disable-high-entropy-va'], env, 'linking')
    dll = os.path.join(sdl, 'bin', 'SDL2.dll')
    if os.path.exists(dll):
        shutil.copy2(dll, out)
    os.makedirs(os.path.join(out, 'data'), exist_ok=True)
    names = [l.split()[0] for l in open(os.path.join(ROOT, 'tools', 'rnc_keys.txt')) if l.strip()]
    for n in names + ['disk1', 'disk2', 'disk3']:       # only the files the port reads (disk1-3: the disk markers)
        shutil.copy2(os.path.join(ROOT, 'data', n), os.path.join(out, 'data', n))
    open(os.path.join(out, 'cleanup.pending'), 'w').write('the launcher deletes the build leftovers once the game has started')
    say(total, total, 'done: ' + os.path.join(out, 'walker.exe'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
