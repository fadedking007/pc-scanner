#!/usr/bin/env python3
"""PC Scanner for Flipper Zero (Linux and Mac). Needs only Python 3, nothing to install.

Reads usage and temperatures once a second and sends them over USB to the PC Scanner app.
Run:  python3 pc_scanner_mac_linux.py
"""
import glob, os, platform, re, select, shutil, subprocess, sys, termios, time, tty

MAC = sys.platform == "darwin"
NVIDIA = shutil.which("nvidia-smi")


def run(*cmd):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=4).stdout
    except Exception:
        return ""


def read(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return ""


def clean(text, n):
    text = re.sub(r"\(R\)|\(TM\)|CPU|Processor|\d+-Core|@.*$|\*|GeForce|Graphics", "", text)
    return re.sub(r"\s+", " ", re.sub(r"[^\x20-\x7e]", "", text)).strip()[:n]


class Rates:
    """Turns ever-growing counters into per-second rates."""

    def __init__(self):
        self.last = {}

    def __call__(self, name, value):
        now = time.monotonic()
        old, self.last[name] = self.last.get(name), (now, value)
        return (value - old[1]) / (now - old[0]) if old and now > old[0] and value >= old[1] else None


rate = Rates()
cpu_last = None


def linux():
    global cpu_last
    r = {}
    t = list(map(int, read("/proc/stat").splitlines()[0].split()[1:9]))
    if cpu_last:
        total, idle = sum(t) - sum(cpu_last), t[3] + t[4] - cpu_last[3] - cpu_last[4]
        r["cpu"] = 100 * (total - idle) / total if total else 0
    cpu_last = t
    temps = {}
    for d in glob.glob("/sys/class/hwmon/hwmon*"):
        for f in glob.glob(d + "/temp*_input"):
            v = read(f)
            if v.lstrip("-").isdigit():
                temps.setdefault(read(d + "/name"), []).append(int(v) / 1000)
    for name in ("coretemp", "k10temp", "zenpower", "cpu_thermal", "acpitz"):
        if name in temps:
            r["ctemp"] = max(temps[name])
            break
    if "amdgpu" in temps:
        r["gtemp"] = temps["amdgpu"][0]
    for f in glob.glob("/sys/class/drm/card*/device/gpu_busy_percent"):
        r["gpu"] = max(r.get("gpu", 0), int(read(f) or 0))
    mem = dict(re.findall(r"(\w+):\s+(\d+)", read("/proc/meminfo")))
    memory(r, int(mem["MemTotal"]) / 1024, int(mem.get("MemAvailable", mem["MemFree"])) / 1024)
    busy = []
    for line in read("/proc/diskstats").splitlines():
        f = line.split()
        if re.fullmatch(r"sd[a-z]+|nvme\d+n\d+|vd[a-z]+|mmcblk\d+", f[2]):
            busy.append(rate("disk" + f[2], int(f[12])))
    busy = [b / 10 for b in busy if b is not None]
    if busy:
        r["busy"] = max(busy)
    rx = tx = 0
    for line in read("/proc/net/dev").splitlines()[2:]:
        name, f = line.split(":")
        if name.strip() != "lo":
            f = f.split()
            rx, tx = max(rx, int(f[0])), max(tx, int(f[8]))
    network(r, rx, tx)
    mhz = [float(x) for x in re.findall(r"cpu MHz\s*:\s*([\d.]+)", read("/proc/cpuinfo"))]
    if mhz:
        r["mhz"] = max(mhz)
    r["up"] = float(read("/proc/uptime").split()[0]) / 60
    r["procs"] = sum(d.isdigit() for d in os.listdir("/proc"))
    for f in glob.glob("/sys/class/power_supply/BAT*/capacity"):
        r["bat"] = int(read(f))
    return r


def mac():
    r = {}
    m = re.search(r"([\d.]+)% idle", run("top", "-l", "1", "-n", "0"))
    if m:
        r["cpu"] = 100 - float(m[1])
    vm = run("vm_stat")
    page = int((re.search(r"page size of (\d+)", vm) or [0, 4096])[1])
    pages = {k: int(v) for k, v in re.findall(r"(.+?):\s+(\d+)\.", vm)}
    total = int(run("sysctl", "-n", "hw.memsize") or 0) / 2**20
    free = sum(pages.get("Pages " + k, 0) for k in ("free", "inactive", "speculative")) * page / 2**20
    if total:
        memory(r, total, free)
    rx = tx = 0
    for line in run("netstat", "-ibn").splitlines()[1:]:
        f = line.split()
        if len(f) >= 11 and f[2].startswith("<Link") and not f[0].startswith("lo"):
            rx, tx = max(rx, int(f[6])), max(tx, int(f[9]))
    network(r, rx, tx)
    m = re.search(r'"Device Utilization %"=(\d+)', run("ioreg", "-r", "-c", "IOAccelerator"))
    if m:
        r["gpu"] = int(m[1])
    m = re.search(r"sec = (\d+)", run("sysctl", "-n", "kern.boottime"))
    if m:
        r["up"] = (time.time() - int(m[1])) / 60
    m = re.search(r"(\d+)%", run("pmset", "-g", "batt"))
    if m:
        r["bat"] = int(m[1])
    r["procs"] = len(run("ps", "-A", "-o", "pid=").splitlines())
    return r


def memory(r, total_mb, free_mb):
    r["ram"] = 100 * (total_mb - free_mb) / total_mb
    r["ramu"], r["ramt"] = (total_mb - free_mb) / 102.4, total_mb / 102.4


def network(r, rx, tx):
    down, up = rate("rx", rx), rate("tx", tx)
    if down is not None:
        r["down"], r["upl"] = down / 1024, (up or 0) / 1024


def everything():
    r = mac() if MAC else linux()
    d = shutil.disk_usage("/")
    r["full"] = 100 * d.used / (d.used + d.free)
    if NVIDIA:
        q = "utilization.gpu,temperature.gpu,power.draw,memory.used,memory.total,fan.speed"
        f = [x.strip() for x in run(NVIDIA, "--query-gpu=" + q, "--format=csv,noheader,nounits").split("\n")[0].split(",")]
        for key, text, k in zip(("gpu", "gtemp", "watts", "vu", "vt", "fan"), f, (1, 1, 1, 0.009765625, 0.009765625, 1)):
            try:
                r[key] = float(text) * k
            except ValueError:
                pass
    return r


# Same order as the app expects
ORDER = "cpu ctemp gpu gtemp ram ramu ramt busy full down upl mhz watts vu vt fan up bat procs".split()


def packet(body):
    x = 0
    for b in body.encode("ascii", "replace"):
        x ^= b
    return f"{body}*{x:02X}\n".encode("ascii", "replace")


def names():
    if MAC:
        cpu, gpu = run("sysctl", "-n", "machdep.cpu.brand_string"), ""
        m = re.search(r"Chipset Model: (.+)", run("system_profiler", "SPDisplaysDataType"))
        gpu = m[1] if m else ""
    else:
        m = re.search(r"model name\s*:\s*(.+)", read("/proc/cpuinfo"))
        cpu = m[1] if m else platform.machine()
        m = re.search(r"(?:VGA|3D|Display).*?: (.+)", run("lspci")) if shutil.which("lspci") else None
        gpu = run(NVIDIA, "--query-gpu=name", "--format=csv,noheader").split("\n")[0] if NVIDIA else (m[1] if m else "")
    return [("H", platform.node().split(".")[0], 20), ("C", cpu, 26), ("G", gpu, 26)]


def find_port():
    if len(sys.argv) > 1:
        return sys.argv[1]
    hits = glob.glob("/dev/cu.usbmodemflip*") if MAC else glob.glob("/dev/serial/by-id/*[Ff]lipper*")
    # With the app open there are two ports, and the second is the app's
    return sorted(hits)[-1] if hits else None


def main():
    print("PC SCANNER for Flipper Zero\nOn the Flipper, open Apps > USB > PC Scanner. Press Ctrl+C to stop.\n")
    who, fd, tick, heard = names(), None, 0, 0.0
    while True:
        start, r, status = time.monotonic(), everything(), "Plug in the Flipper"
        if fd is None and find_port():
            try:
                fd = os.open(find_port(), os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
                tty.setraw(fd, termios.TCSANOW)
                tick, heard = 0, 0.0
            except PermissionError:
                status = "No permission: add yourself to the 'dialout' group"
            except OSError:
                status = "Flipper is busy: close qFlipper"
        if fd is not None:
            try:
                if select.select([fd], [], [], 0)[0] and b"PCSCAN" in os.read(fd, 4096):
                    heard = time.monotonic()
                live = heard and time.monotonic() - heard < 8
                if live or tick % 3 == 0:
                    os.write(fd, packet("S," + ",".join(str(max(-1, round(r[k])) if k in r else -1) for k in ORDER)))
                if tick % 10 == 1:
                    for tag, text, n in who:
                        os.write(fd, packet(f"{tag},{clean(text, n)}"))
                tick += 1
                status = "Connected" if live else "Open PC Scanner on the Flipper"
            except OSError:
                os.close(fd)
                fd, status = None, "Reconnecting..."
        show = lambda k, u: f"{r[k]:.0f}{u}" if k in r else "--"
        line = f"CPU {show('cpu', '%')} {show('ctemp', 'C')} | GPU {show('gpu', '%')} {show('gtemp', 'C')} | RAM {show('ram', '%')} | {status}"
        print("\r" + line[:100].ljust(100), end="", flush=True)
        time.sleep(max(0.05, 1 - (time.monotonic() - start)))


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nStopped.")
