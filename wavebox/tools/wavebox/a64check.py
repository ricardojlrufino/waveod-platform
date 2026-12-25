#!/usr/bin/env python3
"""Checks translated modules (a64xlate.py) against the GP-150 module in the emulator, bit by bit.
    python3 a64check.py [-j 5] FIRMWARE.bin [NAME ...]  (all the modules when no name; -j N: N groups in parallel)
needs: unicorn, capstone (a venv), docker with the wavebox image (the assembler and qemu-aarch64-static)."""
import math, os, random, shutil, struct, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.environ.get('GP150_DIR') or os.path.join(HERE, '..', '..', '..', 'waveod-gp150'), 'tools', 'gp150'))
sys.path.insert(0, HERE)
import a64xlate
from core.project import GP150
from core.emu import ModuleEmu, BLOCK

IMG = 'wavebox'
BLOCKS, FRAMES = 24, 64
# not translated: the box uses its own NAM / IR engines instead of these (and None is empty)
SKIP = ('None', 'CAB IR', 'NS ClONE')


def sh_docker(d, cmd):
    return subprocess.run(['docker', 'run', '--rm', '-u', '%d:%d' % (os.getuid(), os.getgid()), '-v', d + ':/w', '-w', '/w',
                           IMG, 'sh', '-ec', cmd], capture_output=True, text=True)


def build_runner(d):
    if os.environ.get('A64_RECORD'):
        waveod = os.environ.get('WAVEOD_DIR') or os.path.join(HERE, '..', '..', '..', 'waveod')
        for f in ('a64load.c', 'a64load.h'):
            shutil.copy(os.path.join(waveod, 'src', 'platform', 'linux', f), d)
        shutil.copy(os.path.join(HERE, 'a64lrun.c'), d)
        r = sh_docker(d, 'aarch64-linux-gnu-gcc -static -O1 -o a64lrun a64lrun.c a64load.c')
        if r.returncode:
            raise SystemExit(r.stderr)
    r = sh_docker(d, 'aarch64-linux-gnu-gcc -static -O1 -o a64run a64run.c')
    if r.returncode:
        raise SystemExit(r.stderr)


def signal(n, seed):
    rnd = random.Random(seed)
    x = []
    for i in range(n):
        t = i / 48000.0
        v = 0.4 * math.sin(2 * math.pi * 196 * t) + 0.2 * math.sin(2 * math.pi * 1250 * t) + 0.05 * (rnd.random() * 2 - 1)
        x.append(v)
    return x


def check(P, mi, pos, e, work):
    w = P.windows[mi]
    tag = 'm'
    asm, x = a64xlate.render(e.name, e.code, w.code, e.init, e.process, e.const, w.sram, work, tag)
    open(os.path.join(work, tag + '.s'), 'w').write(asm)
    r = sh_docker(work, 'aarch64-linux-gnu-as -o m.o m.s && aarch64-linux-gnu-objcopy -O binary -j .text m.o m.bin')
    if r.returncode:
        return 'asm: ' + ' | '.join(l[:110] for l in r.stderr.strip().splitlines()[1:6])
    runner = ['./a64run', 'm.bin']
    if os.environ.get('A64_RECORD'):                 # through the record and the box's loader, as installed
        import a64pack
        blk = {0: 'pre', 1: 'wah', 2: 'drive', 4: 'amp', 5: 'gate', 7: 'eq', 8: 'mod', 9: 'delay', 10: 'reverb'}.get(mi)
        if blk is None:
            return 'not a block of the box'
        open(os.path.join(work, 'm.va64'), 'wb').write(a64pack.record(e, blk, open(os.path.join(work, 'm.bin'), 'rb').read()))
        runner = ['./a64lrun', 'm.va64']
    rounds = []
    # parameter sets: the defaults, then two random ones
    rnd = random.Random(7)
    sets = [[p.default for p in e.params]] + [[rnd.uniform(p.min, p.max) for p in e.params] for _ in range(2)]
    for s, vals in enumerate(sets):
        em = ModuleEmu(e, w, None, measure=False)
        em.slots = [0.0] * 15
        for p, v in zip(e.params, vals):
            em.slots[p.idx] = v
        em.init()
        L = signal(BLOCKS * FRAMES, s)
        R = [v * 0.7 for v in signal(BLOCKS * FRAMES, s + 11)]
        exp = []
        for b in range(BLOCKS):
            l, rr = em.process(L[b * FRAMES:(b + 1) * FRAMES], R[b * FRAMES:(b + 1) * FRAMES])
            for a, c in zip(l, rr):
                exp += [a, c]
        inter = []
        for a, c in zip(L, R):
            inter += [a, c]
        open(os.path.join(work, 'k.bin'), 'wb').write(struct.pack('<15f', *em.slots))
        open(os.path.join(work, 'in.bin'), 'wb').write(struct.pack('<%df' % len(inter), *inter))
        r = subprocess.run(['qemu-aarch64-static', *runner, 'k.bin', 'in.bin', 'out.bin', str(FRAMES), str(BLOCKS)], cwd=work, capture_output=True, text=True)
        if r.returncode:
            return 'run: rc %d %s' % (r.returncode, r.stderr.strip()[:100])
        got = struct.unpack('<%df' % len(exp), open(os.path.join(work, 'out.bin'), 'rb').read())
        eb = struct.pack('<%df' % len(exp), *exp)
        gb = struct.pack('<%df' % len(exp), *got)
        if eb != gb:
            bad = sum(1 for a, b in zip(exp, got) if struct.pack('<f', a) != struct.pack('<f', b))
            mx = max((abs(a - b) for a, b in zip(exp, got) if math.isfinite(a) and math.isfinite(b)), default=0)
            rounds.append('set %d: %d of %d samples differ (max %.3g)' % (s, bad, len(exp), mx))
            if os.environ.get('A64_SHOW'):
                print('  first', [(round(a, 5), round(b, 5)) for a, b in list(zip(exp, got))[:6]], 'knobs', [round(v, 2) for v in em.slots[:6]], 'work', work)
    return 'OK' if not rounds else '; '.join(rounds)


def run_parallel(fw, want, jobs):
    """Splits the modules in `jobs` groups (round robin) and runs each group in its own process."""
    procs = [subprocess.Popen([sys.executable, '-u', os.path.abspath(__file__), '--shard', '%d/%d' % (k, jobs), fw] + want,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) for k in range(jobs)]
    import threading
    lines, lock = [], threading.Lock()

    def pump(p, k):
        for ln in p.stdout:
            if ln.startswith('ok ') and ', not ok ' in ln:
                continue
            with lock:
                lines.append(ln)
                print('[g%d] %s' % (k, ln), end='', flush=True)
    ts = [threading.Thread(target=pump, args=(p, k)) for k, p in enumerate(procs)]
    for t in ts: t.start()
    for t in ts: t.join()
    for p in procs: p.wait()
    n = len(lines)
    bad = sum(1 for ln in lines if not ln.rstrip().endswith(' OK') and ln[:2].isdigit())
    ok = sum(1 for ln in lines if ln[:2].isdigit() and ln.rstrip().endswith(' OK'))
    print('ok %d, not ok %d' % (ok, bad))
    sys.exit(1 if bad or any(p.returncode for p in procs) else 0)


def main():
    args = sys.argv[1:]
    shard = None
    jobs = 1
    while args and args[0] in ('--shard', '-j'):
        if args[0] == '--shard':
            k, n = args[1].split('/'); shard = (int(k), int(n))
        else:
            jobs = int(args[1])
        args = args[2:]
    if jobs > 1 and not shard:
        return run_parallel(args[0], args[1:], jobs)
    P = GP150.open(args[0])
    want = args[1:]
    work = tempfile.mkdtemp(prefix='a64chk')
    import shutil
    shutil.copy(os.path.join(HERE, 'a64run.c'), work)
    build_runner(work)
    ok = bad = 0
    idx = -1
    for mi, pos, e in P.library.entries():
        if want and e.name not in want:
            continue
        if e.name in SKIP:
            continue
        idx += 1
        if shard and idx % shard[1] != shard[0]:
            continue
        try:
            res = check(P, mi, pos, e, work)
        except a64xlate.Unsupported as ex:
            res = 'unsupported: %s' % ex
        except Exception as ex:
            res = 'error: %s: %s' % (type(ex).__name__, ex)
            if os.environ.get('A64_TB'):
                import traceback; traceback.print_exc()
        print('%02d/%02d %-16s %s' % (mi, pos, e.name, res), flush=True)
        ok += res == 'OK'
        bad += res != 'OK'
    print('ok %d, not ok %d' % (ok, bad))


if __name__ == '__main__':
    main()
