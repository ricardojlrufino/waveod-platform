#!/usr/bin/env python3
"""Stability, performance and xruns of the running wavebox. Runs on the box (soak.sh sends it); standard library only.
It reads /root/wavebox/box.log (a report every 10 s), /proc and the temperature; it does not touch the program.

  soak.py SECONDS          watches only
  soak.py SECONDS load     the time in five parts: nothing, CPU, memory, disk, all three (each at least 25 s)

Exit: 0 = passed, 1 = failed, 2 = could not measure."""
import multiprocessing as mp, os, re, subprocess, sys, tempfile, time

LOG = "/root/wavebox/box.log"
BLOCK_US = 1333          # 64 frames at 48 kHz
HOT, STOP = 80.0, 84.0   # the box slows down at 85: the load is dropped before that


# ---- the load: ordinary processes, each one ends by itself at its deadline ----------------------------------------
def burn_cpu(end):
    x = 1
    while time.time() < end:
        for _ in range(20000):
            x = (x * 1103515245 + 12345) & 0x7FFFFFFF


def burn_memory(end):
    a = bytearray(16 << 20)          # bigger than the caches: every copy goes to the RAM the audio also uses
    b = bytearray(16 << 20)
    while time.time() < end:
        b[:] = a


def burn_disk(end):
    chunk = os.urandom(1 << 20)
    with tempfile.TemporaryFile(dir="/root/wavebox") as f:      # no name: gone even if this is killed
        while time.time() < end:
            f.seek(0)
            for _ in range(16):
                f.write(chunk)
            f.flush()
            os.fsync(f.fileno())
            time.sleep(0.5)          # about 20 MB/s at most: a load, not wear


LOADS = {"base": [], "cpu": [burn_cpu] * 4, "memory": [burn_memory] * 2, "disk": [burn_disk],
         "all": [burn_cpu] * 4 + [burn_memory, burn_disk]}


# ---- what is read --------------------------------------------------------------------------------------------------
def pid():
    r = subprocess.run(["pgrep", "-x", "wavebox"], capture_output=True, text=True).stdout.split()
    return int(r[0]) if r else None


def temperature():
    try:
        return int(open("/sys/class/thermal/thermal_zone0/temp").read()) / 1000
    except OSError:
        return 0.0


def audio_thread(p):
    """The real-time thread that has run the most: the one of the card. Its schedstat file, and its core."""
    best = (-1, None, None)
    for t in os.listdir(f"/proc/{p}/task"):
        d = f"/proc/{p}/task/{t}/"
        f = open(d + "stat").read().rsplit(")", 1)[1].split()
        ran = int(open(d + "schedstat").read().split()[0])
        if int(f[38]) == 1 and ran > best[0]:          # policy 1 = SCHED_FIFO
            best = (ran, d + "schedstat", int(f[36]))
    return best[1:]


def usage(thread):
    """(clock ns, ns the audio thread ran, [(total, idle) ticks of each other core]). The audio's own core is left out: the
    kernel samples it every 4 ms, exactly 3 blocks, always at the same point of a block, and the figure means nothing."""
    path, core = thread
    others = []
    for l in open("/proc/stat"):
        m = re.match(r"cpu(\d+)", l)
        if m and int(m[1]) != core:
            v = [int(x) for x in l.split()[1:9]]
            others.append((sum(v), v[3] + v[4]))
    return time.monotonic_ns(), int(open(path).read().split()[0]), others


def percent(a, b):
    """The audio thread's share of its core, then the other cores' use."""
    return [100 * (b[1] - a[1]) / max(1, b[0] - a[0])] + [100 * (1 - (y[1] - x[1]) / max(1, y[0] - x[0])) for x, y in zip(a[2], b[2])]


def rss_mb(p):
    try:
        return int(re.search(r"VmRSS:\s+(\d+)", open(f"/proc/{p}/status").read())[1]) / 1024
    except (OSError, TypeError):
        return 0.0


class Log:
    """The lines written since the last call. The log is cut to zero when wavebox starts."""
    def __init__(self):
        self.f = open(LOG, errors="replace")
        self.f.seek(0, 2)
        self.part = ""

    def lines(self):
        if os.fstat(self.f.fileno()).st_size < self.f.tell():
            self.f.seek(0)
            self.part = ""
        text = self.part + self.f.read()
        *done, self.part = text.split("\n")
        return done


class Count:
    """A counter that starts again at 0 when the card or the program does."""
    def __init__(self):
        self.last, self.total = None, 0

    def see(self, n):
        new = 0 if self.last is None else n - self.last if n >= self.last else n
        self.last = n
        self.total += new
        return new


def last_report(pattern):
    found = re.findall(pattern, open(LOG, errors="replace").read(), re.M)
    return int(found[-1]) if found else None


def shown(use):
    return f"{use[0]:7.1f}  " + " ".join(f"{u:3.0f}" for u in use[1:]) if use else ""


# ---- the test ------------------------------------------------------------------------------------------------------
def main():
    seconds = int(sys.argv[1]) if len(sys.argv) > 1 else 60
    load = "load" in sys.argv[2:]
    phases = list(LOADS) if load else ["base"]
    each = max(25, seconds // len(phases)) if load else max(15, seconds)
    p = pid()
    if not p:
        print("wavebox is not running")
        return 2
    log, card, av = Log(), Count(), Count()
    card.last = last_report(r"^audio: \d+ blocks, (\d+) xruns")
    av.last = last_report(r"^av queue:.* (\d+) xruns")
    rss0 = rss_mb(p)
    seen = {k: {"worst": [], "xruns": 0, "av": 0, "late": 0, "gone": 0, "temp": 0.0, "cpu": []} for k in phases}
    restarts = blocks = 0
    first_blocks = first_at = None
    children, hot = [], False
    thread = audio_thread(p)
    was, t0 = usage(thread), time.time()
    print(f"{'time':>6} {'part':<7} {'worst us':>8} {'of block':>8} {'xruns':>5} {'AV':>3} {'late':>4} {'temp':>5}  audio %  other cores %",
          flush=True)
    for n, name in enumerate(phases):
        s, start = seen[name], t0 + n * each
        end = start + each
        children = [mp.Process(target=f, args=(end,), daemon=True) for f in LOADS[name]]
        for c in children:
            c.start()
        late = 0
        while time.time() < end:
            time.sleep(1)
            t = temperature()
            s["temp"] = max(s["temp"], t)
            if t >= STOP and children:
                print(f"{t:.0f} C: the load is stopped")
                for c in children:
                    c.terminate()
                children, hot = [], True
            q = pid()
            if q != p:                                  # gone, or another one; None while it starts
                if q:
                    restarts += 1
                    first_blocks = None
                    print(f"{time.time() - t0:6.0f} wavebox started again (pid {p} -> {q})", flush=True)
                    p = q
                    rss0 = rss_mb(p)
                    time.sleep(2)
                    thread = audio_thread(p)
                    was = usage(thread)
            for l in log.lines():
                if l.startswith("late block"):
                    late += 1
                    s["late"] += 1
                elif "the card is gone" in l:
                    s["gone"] += 1
                    print(f"{time.time() - t0:6.0f} {l}", flush=True)
                elif m := re.match(r"av queue:.* (\d+) xruns", l):
                    k = av.see(int(m[1]))
                    s["av"] += k
                    if k:
                        print(f"{time.time() - t0:6.0f} {k} xruns on the AV output", flush=True)
                elif m := re.match(r"audio: (\d+) blocks, (\d+) xruns, worst block (\d+)", l):
                    now, worst = time.time(), int(m[3])
                    blocks = int(m[1])
                    if first_blocks is None:
                        first_blocks, first_at = blocks, now
                    k = card.see(int(m[2]))
                    s["xruns"] += k
                    s["worst"].append(worst)
                    try:
                        is_ = usage(thread)
                        use, was = percent(was, is_), is_
                    except OSError:                     # the last report of a wavebox that has just stopped
                        use = []
                    if use:
                        s["cpu"].append(use)
                    print(f"{now - t0:6.0f} {name:<7} {worst:8} {100 * worst / BLOCK_US:7.0f}% {k:5} {av.total:3} {late:4} {t:5.1f}  "
                          + shown(use), flush=True)
                    late = 0
                    last_at = now
        for c in children:
            c.join(3)

    # ---- the summary
    print(f"\n{'part':<7} {'reports':>7} {'worst us':>8} {'median':>7} {'xruns':>5} {'AV':>3} {'late':>4} {'gone':>4} {'max C':>5}  audio %  other cores %")
    for name, s in seen.items():
        w = sorted(s["worst"])
        use = [sum(c) / len(c) for c in zip(*s["cpu"])] if s["cpu"] else []
        print(f"{name:<7} {len(w):7} {w[-1] if w else 0:8} {w[len(w) // 2] if w else 0:7} {s['xruns']:5} {s['av']:3} {s['late']:4} "
              f"{s['gone']:4} {s['temp']:5.1f}  " + shown(use))
    total = {k: sum(s[k] for s in seen.values()) for k in ("xruns", "av", "late", "gone")}
    reports = sum(len(s["worst"]) for s in seen.values())
    if not reports:
        print("no report in the log: could not measure")
        return 2
    if first_blocks is not None and last_at - first_at > 280:      # the log is read once a second: shorter says nothing
        rate = (blocks - first_blocks) / (last_at - first_at)
        print(f"pace: {rate:.1f} blocks/s of 750.0")
    print(f"memory: {rss0:.1f} -> {rss_mb(p):.1f} MB")
    bad = []
    if total["xruns"]:
        bad.append(f"{total['xruns']} xruns on the card")
    if total["av"]:
        bad.append(f"{total['av']} xruns on the AV output")
    if total["gone"]:
        bad.append(f"the card was lost {total['gone']} times")
    if restarts:
        bad.append(f"wavebox started again {restarts} times")
    if not pid():
        bad.append("wavebox is not running any more")
    notes = []
    if total["late"]:
        notes.append(f"{total['late']} reports of a block over its time")
    if hot or max(s["temp"] for s in seen.values()) >= HOT:
        notes.append("hot")
    print(("FAILED: " + "; ".join(bad) if bad else "PASSED") + (f"  (watch: {'; '.join(notes)})" if notes else ""))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
