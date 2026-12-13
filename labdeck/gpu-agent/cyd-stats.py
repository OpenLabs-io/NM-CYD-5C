#!/usr/bin/env python3
"""cyd-stats v2: read-only host stats for the CYD desk panel. GET /stats -> JSON.

Samples every 10 s in the background: CPU, GPU (amdgpu sysfs), temps, network, and which
process is actually using the GPU (per-process drm-engine-gfx time from /proc/*/fdinfo) --
catches games however they were launched (Steam, Proton/Wine, Lutris, standalone).
"""
import glob, json, os, re, shutil, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

IGNORE = {"Xwayland", "kwin_wayland", "plasmashell", "xdg-desktop-por", "kded6", "ksmserver", "krunner", "sddm-greeter",
          "Discord", "brave", "firefox", "chrome", "code", "electron", "steamwebhelper", "spectacle", "dolphin", "konsole"}

def rd(p, conv=int):
    try:
        return conv(open(p).read().strip())
    except Exception:
        return None

def hwdir(name):
    for h in glob.glob("/sys/class/hwmon/hwmon*"):
        if rd(h + "/name", str) == name:
            return h
    return None

GPU_HW = hwdir("amdgpu")
GPU_DEV = next((d for d in glob.glob("/sys/class/drm/card*/device") if os.path.exists(d + "/gpu_busy_percent")), None)
IFACE = next((l.split(":")[0].strip() for l in open("/proc/net/dev").readlines()[2:]
              if l.split(":")[0].strip().startswith(("en", "eth"))), "enp6s0")

def cpu_raw():
    v = list(map(int, open("/proc/stat").readline().split()[1:]))
    return v[3] + v[4], sum(v)

def net_raw():
    for l in open("/proc/net/dev"):
        if l.split(":")[0].strip() == IFACE:
            f = l.split(":")[1].split()
            return int(f[0]), int(f[8])
    return 0, 0

def gpu_procs():
    """pid -> (name, total gfx engine ns) for processes we can see."""
    out = {}
    for fd in glob.glob("/proc/[0-9]*/fdinfo/*"):
        try:
            t = open(fd).read()
        except Exception:
            continue
        m = re.search(r"^drm-engine-gfx:\s+(\d+)", t, re.M)
        if not m:
            continue
        pid = fd.split("/")[2]
        cid = re.search(r"^drm-client-id:\s+(\d+)", t, re.M)
        key = (pid, cid.group(1) if cid else fd)
        out[key] = int(m.group(1))
    procs = {}
    for (pid, _), ns in out.items():
        procs[pid] = procs.get(pid, 0) + ns
    return procs

def pname(pid):
    cmd = (rd(f"/proc/{pid}/cmdline", str) or "").replace("\0", " ")
    exe = re.findall(r"([^/\\ ]+)\.exe\b", cmd, re.I)
    if exe:
        return exe[-1][:22]
    return (rd(f"/proc/{pid}/comm", str) or "?")[:22]

S = {"lock": threading.Lock(), "hist": [], "now": {}, "top": None}

def sampler():
    pc, pn, pg, pt = cpu_raw(), net_raw(), gpu_procs(), time.time()
    while True:
        time.sleep(10)
        c, n, g, t = cpu_raw(), net_raw(), gpu_procs(), time.time()
        dt = max(t - pt, 1)
        cpu = round(100 * (1 - (c[0] - pc[0]) / max(1, c[1] - pc[1])), 1)
        rx, tx = (n[0] - pn[0]) * 8 / dt / 1e6, (n[1] - pn[1]) * 8 / dt / 1e6
        # busiest GPU process over the interval (share of wall time)
        best, bshare = None, 0.0
        for pid, ns in g.items():
            d = ns - pg.get(pid, ns)
            share = d / (dt * 1e9)
            if share > bshare:
                best, bshare = pid, share
        top = None
        if best and bshare > 0.05:
            nm = pname(best)
            top = {"n": nm, "pct": round(min(bshare, 1) * 100), "game": nm not in IGNORE and "ollama" not in nm.lower() and "python" not in nm.lower()}
        busy = rd(GPU_DEV + "/gpu_busy_percent") if GPU_DEV else None
        gtemp = (rd(GPU_HW + "/temp1_input") or 0) / 1000 if GPU_HW else None
        watts = round((rd(GPU_HW + "/power1_average") or rd(GPU_HW + "/power1_input") or 0) / 1e6) if GPU_HW else None
        k = hwdir("k10temp")
        ctemp = (rd(k + "/temp1_input") or 0) / 1000 if k else None
        now = {"cpu": cpu, "ctemp": ctemp, "gb": busy, "gt": gtemp, "w": watts, "rx": round(rx, 2), "tx": round(tx, 2)}
        with S["lock"]:
            S["now"], S["top"] = now, top
            S["hist"].append(now)
            S["hist"] = S["hist"][-360:]
        pc, pn, pg, pt = c, n, g, t

def series(key, n=30):
    h = S["hist"]
    if not h:
        return []
    step = max(1, len(h) // n)
    out = []
    for i in range(0, len(h), step):
        vals = [x.get(key) for x in h[i:i + step] if x.get(key) is not None]
        out.append(round(sum(vals) / len(vals), 1) if vals else -1)
    return out[-n:]

def gpu_info():
    """AMD GPU via amdgpu sysfs. Keys match the optional status agent the feed also accepts."""
    if not GPU_DEV:
        return None
    h = next(iter(glob.glob(GPU_DEV + "/hwmon/hwmon*")), None)
    def hv(f, div=1000):
        v = rd(f"{h}/{f}") if h else None
        return None if v is None else v / div
    used, total = rd(GPU_DEV + "/mem_info_vram_used"), rd(GPU_DEV + "/mem_info_vram_total")
    sclk = None
    try:
        for l in open(GPU_DEV + "/pp_dpm_sclk"):
            if "*" in l:
                sclk = int(re.search(r"(\d+)\s*Mhz", l, re.I).group(1))
    except Exception:
        pass
    w = hv("power1_average", 1e6)
    if w is None:
        w = hv("power1_input", 1e6)
    return {"gpu_busy": rd(GPU_DEV + "/gpu_busy_percent"),
            "vram_used_gb": round(used / 1e9, 1) if used else None, "vram_total_gb": round(total / 1e9, 1) if total else None,
            "watts": round(w) if w is not None else None, "temp_c": hv("temp1_input"), "temp_junction_c": hv("temp2_input"),
            "fan_rpm": rd(f"{h}/fan1_input") if h else None, "sclk_mhz": sclk}

def mem():
    m = {}
    for l in open("/proc/meminfo"):
        k, v = l.split(":"); m[k] = int(v.split()[0])
    return round((m["MemTotal"] - m["MemAvailable"]) / 1048576, 1), round(m["MemTotal"] / 1048576, 1), \
           round((m["SwapTotal"] - m["SwapFree"]) / 1048576, 1)

def drivetemps():
    return [round(rd(h + "/temp1_input") / 1000) for h in sorted(glob.glob("/sys/class/hwmon/hwmon*"))
            if rd(h + "/name", str) == "drivetemp" and rd(h + "/temp1_input")]

def stats():
    used, tot, swap = mem()
    du = shutil.disk_usage("/")
    rmount = []
    if os.path.ismount("/mnt/raid"):
        d = shutil.disk_usage("/mnt/raid")
        rmount.append({"m": "/mnt/raid", "pct": round(100 * d.used / d.total), "free": round(d.free / 1e12, 2)})
    nv = hwdir("nvme")
    with S["lock"]:
        now, top = dict(S["now"]), S["top"]
        hist = {k: series(k) for k in ("cpu", "gb", "gt", "w", "rx", "tx")}
    return dict(now, load=round(os.getloadavg()[0], 2), ram=used, ramt=tot, swap=swap,
                disk=round(100 * du.used / du.total), diskfree=round(du.free / 1e12, 2),
                nvme=(rd(nv + "/temp1_input") or 0) / 1000 if nv else None, rmount=rmount, hdd=drivetemps(),
                top=top, hist=hist, cores=os.cpu_count(), gpu=gpu_info(), ts=int(time.time()))

class H(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path != "/stats":
            self.send_response(404); self.end_headers(); return
        b = json.dumps(stats()).encode()
        self.send_response(200); self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def log_message(self, *a):
        pass

if __name__ == "__main__":
    threading.Thread(target=sampler, daemon=True).start()
    ThreadingHTTPServer(("0.0.0.0", 9103), H).serve_forever()
