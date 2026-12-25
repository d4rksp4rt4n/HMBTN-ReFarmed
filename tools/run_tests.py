#!/usr/bin/env python3
"""Build and run the runtime unit tests (GTE, GPU, SPU, memory-card file system).
They test the hardware/BIOS reimplementation only and need no game files.

usage: python tools/run_tests.py
"""
import glob, os, platform, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RT = os.path.join(ROOT, 'runtime')
OUT = os.path.join(ROOT, 'build', 'tests')

if platform.system() == 'Windows':
    CC = [os.path.join(ROOT, 'deps', 'llvm-mingw', 'bin', 'clang.exe')]
    EXE = '.exe'
else:
    CC = os.environ.get('CC', 'cc').split()
    EXE = ''

# test -> runtime sources it needs (None = the whole runtime except main + frontend)
TESTS = {
    'gte_test': ['gte.c'],
    'edgefill_test': ['mapgen.c', 'gte.c'],      # includes edgefill.c itself
    'gpu_test': ['gpu.c', 'gpu_replay.c', 'gpu_replay2.c', 'gpu_replay3.c',
                 'gpu_band1.c', 'gpu_band2.c', 'gpu_band3.c', 'gpu_band4.c', 'gpu_view2.c',
                 'gpu_view2_band1.c', 'gpu_view2_band2.c', 'gpu_view2_band3.c', 'gpu_view2_band4.c',
                 'gpu_view2_replay1.c', 'gpu_view2_replay2.c', 'gpu_view2_replay3.c', 'workers.c', 'cpu_place.c',
                 'texpack.c', 'cdpak.c'],
    'spu_test': ['spu.c'],
    'memcard_fs_test': None,
}


def sdl_dyn_missing():
    """SDL functions platform_sdl.c calls that runtime/sdl_dyn.h doesn't load: on Linux, where SDL2 is
    loaded with dlopen, each one is an undefined reference when the game is linked"""
    import re
    dyn = open(os.path.join(RT, 'sdl_dyn.h'), encoding='utf-8').read()
    loaded = set(re.findall(r'X\((SDL_\w+)\)', dyn)) & set(re.findall(r'#define (SDL_\w+) dyn_\1\b', dyn))
    called = set(re.findall(r'\b(SDL_\w+)\s*\(', open(os.path.join(RT, 'platform_sdl.c'), encoding='utf-8').read()))
    return sorted(f for f in called - loaded if not f[4:].isupper() and f != 'SDL_zero')   # macros


def fetch_fallback():
    """fetch_deps.py tries the next source when one is down or sends the wrong file, and fails cleanly
    when all do (fake downloads, nothing leaves this PC); '' when it does"""
    import contextlib, hashlib, io, shutil, tempfile, zipfile
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import fetch_deps as f
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w') as z:
        z.writestr('t-1/a.txt', 'a')
    good = buf.getvalue()
    tried = []

    def fake(url, path):
        tried.append(url)
        if 'dead' in url:
            raise OSError('mirror down')
        with open(path, 'wb') as out:
            out.write(b'wrong' if 'bad' in url else good)
    saved = f.download, f.DEPS, f.ZIG_LINUX, f.sources, sys.argv
    dest = tempfile.mkdtemp()
    try:
        f.download, sys.argv = fake, ['fetch_deps.py', '--linux', '--dest', dest]
        dep = dict(name='t', top='t-1', linux=True, url='https://x/t-1.zip', sha256=hashlib.sha256(good).hexdigest())
        f.DEPS, f.ZIG_LINUX = [dep], dep         # (Windows takes DEPS, Linux and macOS ZIG_LINUX)
        f.sources = lambda url: ['https://dead/t', 'https://bad/t', url]
        with contextlib.redirect_stdout(io.StringIO()):
            f.main()
            if tried != ['https://dead/t', 'https://bad/t', 'https://x/t-1.zip'] or os.listdir(dest) != ['t']:
                return 'did not fall back: %s' % tried
            shutil.rmtree(os.path.join(dest, 't'))
            f.sources = lambda url: ['https://dead/t', 'https://bad/t']
            try:
                f.main()
                return 'no error when every source failed'
            except SystemExit:
                pass
        return '' if os.listdir(dest) == [] else 'left %s behind' % os.listdir(dest)
    finally:
        f.download, f.DEPS, f.ZIG_LINUX, f.sources, sys.argv = saved
        shutil.rmtree(dest, ignore_errors=True)


def main():
    os.makedirs(OUT, exist_ok=True)
    everything = [f for f in sorted(glob.glob(os.path.join(RT, '*.c')))
                  if os.path.basename(f) not in ('main.c', 'platform_sdl.c', 'netplay.c')]
    failed = []
    missing = sdl_dyn_missing()
    print('%-16s %s  %s' % ('sdl_dyn', 'FAIL' if missing else 'ok  ',
                            'not in runtime/sdl_dyn.h: ' + ', '.join(missing) if missing else 'every SDL call is loaded'))
    if missing:
        failed.append('sdl_dyn')
    problem = fetch_fallback()
    print('%-16s %s  %s' % ('fetch_fallback', 'FAIL' if problem else 'ok  ',
                            problem or 'a dead or wrong mirror is skipped'))
    if problem:
        failed.append('fetch_fallback')
    for name, deps in TESTS.items():
        srcs = [os.path.join(RT, 'tests', name + '.c')]
        srcs += everything if deps is None else [os.path.join(RT, d) for d in deps]
        exe = os.path.join(OUT, name + EXE)
        cmd = CC + ['-std=gnu11', '-O2', '-w', '-I' + RT] + srcs + ['-o', exe]
        if platform.system() != 'Windows':
            cmd += ['-lm', '-lpthread']
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode:
            print(r.stdout + r.stderr)
            failed.append(name + ' (build)')
            continue
        r = subprocess.run([exe] + ([OUT] if name == 'spu_test' else []), cwd=OUT, capture_output=True, text=True)
        last = (r.stdout.strip().splitlines() or [''])[-1]
        print('%-16s %s  %s' % (name, 'ok  ' if r.returncode == 0 else 'FAIL', last))
        if r.returncode:
            failed.append(name)
    if failed:
        sys.exit('failed: ' + ', '.join(failed))


if __name__ == '__main__':
    main()
