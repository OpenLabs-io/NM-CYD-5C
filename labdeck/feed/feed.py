#!/usr/bin/env python3
"""cyd-feed v3: aggregates homelab status into one JSON for the CYD desk panel.

GET  /cyd                 -> everything (compact JSON)
POST /ha/toggle?e=<id>    -> toggle a whitelisted HA light/switch (HA_TOGGLE list)

Sources: Prometheus, Uptime Kuma status page, ntfy (read-only token), Jellyfin,
Pi-hole v6 (app password), qBittorrent, Home Assistant, Scrutiny, Caddy metrics.
Every source is optional: a missing credential yields {"err": "..."} for that block.
"""
import calendar, json, os, ssl, socket, time, threading, urllib.error, urllib.request, urllib.parse, http.cookiejar
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

E = os.environ.get
PROM = E("PROM_URL", "http://127.0.0.1:9090")
KUMA, KUMA_SLUG = E("KUMA_URL", "http://127.0.0.1:3001"), E("KUMA_SLUG", "home")
NTFY, NTFY_TOPIC, NTFY_TOKEN = E("NTFY_URL", "http://127.0.0.1:80"), E("NTFY_TOPIC", "alerts"), E("NTFY_TOKEN", "")
JF, JF_KEY = E("JF_URL", "http://127.0.0.1:8096"), E("JF_KEY", "")
PH, PH_PW = E("PIHOLE_URL", "http://127.0.0.1:80"), E("PIHOLE_PW", "")
QB, QB_USER, QB_PASS = E("QBIT_URL", "http://127.0.0.1:8080"), E("QBIT_USER", ""), E("QBIT_PASS", "")
HA, HA_TOKEN = E("HA_URL", "http://127.0.0.1:8123"), E("HA_TOKEN", "")
HA_TOGGLE = [x.strip() for x in E("HA_TOGGLE", "").split(",") if x.strip()]
HA_PINS = [x.strip() for x in E("HA_PINS", "").split(",") if x.strip()]
SCRUTINY = E("SCRUTINY_URL", "http://127.0.0.1:8080")
CERT_HOSTS = [x.strip() for x in E("CERT_HOSTS", "").split(",") if x.strip()]
BIND, PORT = E("BIND", "0.0.0.0"), int(E("PORT", "8898"))
DOMAIN_SUFFIX = E("DOMAIN_SUFFIX", "")             # e.g. ".example.com" - stripped from host names on screen
# Prometheus label values (node_exporter / cadvisor) for your host
WAN_IFACE = E("WAN_IFACE", "eth0")                 # host NIC facing the internet
CPU_TEMP_CHIP = E("CPU_TEMP_CHIP", "platform_coretemp_0")
BOARD_TEMP_CHIP = E("BOARD_TEMP_CHIP", "")         # optional extra hwmon chip shown as "board temp"
ZPOOL = E("ZPOOL", "tank")                         # ZFS pool name
DATA_MOUNT = E("DATA_MOUNT", "/")                  # main data filesystem shown as "Vault"
TORRENT_CONTAINER = E("TORRENT_CONTAINER", "gluetun")  # container whose traffic counts as torrents
CACHE_S = 5

# ---------------- helpers ----------------
def get(url, headers=None, timeout=4, data=None):
    req = urllib.request.Request(url, headers=headers or {}, data=data)
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()

def getj(url, headers=None, timeout=4):
    return json.loads(get(url, headers, timeout))

_ttl = {}
def cached(key, ttl, fn):
    now = time.time()
    hit = _ttl.get(key)
    if hit and now - hit[0] < ttl:
        return hit[1]
    v = fn()
    _ttl[key] = (now, v)
    return v

def safe(fn):
    try:
        return fn()
    except Exception as e:
        return {"err": type(e).__name__}

def r1(v, n=1):
    return None if v is None else round(v, n)

def downsample(vals, n=30):
    if len(vals) <= n:
        return vals
    step = len(vals) / n
    return [vals[int(i * step)] for i in range(n)]

# ---------------- prometheus ----------------
PROM_Q = {
    "cpu": '100*(1-avg(rate(node_cpu_seconds_total{mode="idle"}[2m])))',
    "load": "node_load1", "load5": "node_load5", "load15": "node_load15",
    "mem": "100*(1-node_memory_MemAvailable_bytes/node_memory_MemTotal_bytes)",
    "memgb": "(node_memory_MemTotal_bytes-node_memory_MemAvailable_bytes)/1e9",
    "memtot": "node_memory_MemTotal_bytes/1e9",
    "swap": "100*(1-node_memory_SwapFree_bytes/clamp_min(node_memory_SwapTotal_bytes,1))",
    "ctemp": f'max(node_hwmon_temp_celsius{{chip="{CPU_TEMP_CHIP}"}})',
    "ntemp": 'max(node_hwmon_temp_celsius{chip=~"nvme.*"})',
    "btemp": f'max(node_hwmon_temp_celsius{{chip="{BOARD_TEMP_CHIP}"}})',
    "pool": f'max(node_zfs_zpool_state{{zpool="{ZPOOL}",state="online"}})',
    "vault": f'100*(1-node_filesystem_avail_bytes{{mountpoint="{DATA_MOUNT}"}}/node_filesystem_size_bytes{{mountpoint="{DATA_MOUNT}"}})',
    "vaultfree": f'node_filesystem_avail_bytes{{mountpoint="{DATA_MOUNT}"}}/1e12',
    "root": '100*(1-node_filesystem_avail_bytes{mountpoint="/"}/node_filesystem_size_bytes{mountpoint="/"})',
    "arc": "node_zfs_arc_size/1e9",
    "archit": "100*rate(node_zfs_arc_hits[5m])/clamp_min(rate(node_zfs_arc_hits[5m])+rate(node_zfs_arc_misses[5m]),1)",
    "dread": "sum(rate(node_disk_read_bytes_total[2m]))/1e6",
    "dwrite": "sum(rate(node_disk_written_bytes_total[2m]))/1e6",
    "up": "time()-node_boot_time_seconds",
    "wtx": f'rate(node_network_transmit_bytes_total{{device="{WAN_IFACE}"}}[1m])*8/1e6',
    "wrx": f'rate(node_network_receive_bytes_total{{device="{WAN_IFACE}"}}[1m])*8/1e6',
    "ttx": f'rate(container_network_transmit_bytes_total{{name="{TORRENT_CONTAINER}",interface="eth0"}}[1m])*8/1e6',
    "trx": f'rate(container_network_receive_bytes_total{{name="{TORRENT_CONTAINER}",interface="eth0"}}[1m])*8/1e6',
    "dtx": f'increase(node_network_transmit_bytes_total{{device="{WAN_IFACE}"}}[24h])/1e9',
    "drx": f'increase(node_network_receive_bytes_total{{device="{WAN_IFACE}"}}[24h])/1e9',
    "dns": "sum(rate(unbound_queries_total[5m]))",
    "web": "sum(rate(caddy_http_requests_total[5m]))*60",
    "w5xx": 'sum(rate(caddy_http_request_duration_seconds_count{code=~"5.."}[5m]))*60',
    "w4xx": 'sum(rate(caddy_http_request_duration_seconds_count{code=~"4.."}[5m]))*60',
    "wp95": "histogram_quantile(0.95, sum by (le) (rate(caddy_http_request_duration_seconds_bucket[5m])))*1000",
    "wout": "sum(rate(caddy_http_response_size_bytes_sum[5m]))*8/1e6",
    "wday": "sum(increase(caddy_http_requests_total[24h]))",
    "ctr": 'count(container_last_seen{name!=""} > time()-60)',
}
RANGE_Q = {k: PROM_Q[k] for k in ("cpu", "ctemp", "mem", "wtx", "wrx", "ttx", "web")}

def prom_one(q):
    res = getj(PROM + "/api/v1/query?" + urllib.parse.urlencode({"query": q}))["data"]["result"]
    return r1(float(res[0]["value"][1]), 2) if res else None

def prom_vec(q):
    return getj(PROM + "/api/v1/query?" + urllib.parse.urlencode({"query": q}))["data"]["result"]

def prom_range(q, secs=3600, step=120):
    end = int(time.time()); start = end - secs
    res = getj(PROM + "/api/v1/query_range?" + urllib.parse.urlencode({"query": q, "start": start, "end": end, "step": step}))["data"]["result"]
    if not res:
        return []
    vals = {int(t): float(v) for t, v in res[0]["values"]}
    return [r1(vals[t]) if t in vals else -1 for t in range(start, end + 1, step)][-30:]

def pmap(fn, d, workers=8):
    out = {}
    with ThreadPoolExecutor(workers) as ex:
        futs = {k: ex.submit(fn, q) for k, q in d.items()}
        for k, f in futs.items():
            try:
                out[k] = f.result()
            except Exception:
                out[k] = None
    return out

def prom():
    return pmap(prom_one, PROM_Q, 12)

def ranges():
    return pmap(prom_range, RANGE_Q, 7)

# ---------------- domains (caddy) ----------------
def _peer_der(addr, host):
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    with socket.create_connection((addr, 443), timeout=4) as s:
        with ctx.wrap_socket(s, server_hostname=host) as t:
            return t.getpeercert(binary_form=True)

def cert_days(host):
    # local Caddy first (what LAN/WAN clients get for our hosts); else the real host (e.g. Cloudflare Pages apex)
    try:
        der = _peer_der("127.0.0.1", host)
    except Exception:
        der = _peer_der(host, host)
    import ssl as _s, tempfile
    pem = _s.DER_cert_to_PEM_cert(der)
    with tempfile.NamedTemporaryFile("w", suffix=".pem", delete=True) as f:
        f.write(pem); f.flush()
        info = _s._ssl._test_decode_cert(f.name)
    exp = _s.cert_time_to_seconds(info["notAfter"])
    return int((exp - time.time()) / 86400)

def domains():
    rate = prom_vec("sum by (host) (rate(caddy_http_requests_total[5m]))*60")
    errs = {r["metric"].get("host"): float(r["value"][1]) for r in
            prom_vec('sum by (host) (rate(caddy_http_request_duration_seconds_count{code=~"5.."}[15m]))*60')}
    day = {r["metric"].get("host"): float(r["value"][1]) for r in
           prom_vec("sum by (host) (increase(caddy_http_requests_total[24h]))")}
    hosts = {}
    for r in rate:
        h = (r["metric"].get("host") or "?").split(":")[0]
        if h == "_other":
            continue
        e = hosts.setdefault(h, {"rpm": 0.0, "e": 0.0, "d": 0.0})
        e["rpm"] += float(r["value"][1])
    for src, key in ((errs, "e"), (day, "d")):
        for h, v in src.items():
            h2 = (h or "?").split(":")[0]
            if h2 in hosts:
                hosts[h2][key] += v
    rows = sorted(hosts.items(), key=lambda kv: (-kv[1]["d"], kv[0]))
    out = [{"h": h.replace(DOMAIN_SUFFIX, "") if DOMAIN_SUFFIX else h, "rpm": r1(v["rpm"]), "e": r1(v["e"]), "d": int(v["d"])} for h, v in rows[:10]]

    def certs():
        res = []
        for h in CERT_HOSTS:
            try:
                res.append({"h": (h.replace(DOMAIN_SUFFIX, "") if DOMAIN_SUFFIX and h.endswith(DOMAIN_SUFFIX) else ("apex" if DOMAIN_SUFFIX and h == DOMAIN_SUFFIX.lstrip(".") else h)), "d": cert_days(h)})
            except Exception:
                res.append({"h": h, "d": None})
        return res
    return {"hosts": out, "n": len(hosts), "certs": cached("certs", 3600, certs)}

# ---------------- traffic ----------------
def traffic():
    top = prom_vec('topk(5, sum by (name) (rate(container_network_transmit_bytes_total{name!="",interface="eth0"}[2m])))*8/1e6')
    topr = prom_vec('topk(5, sum by (name) (rate(container_network_receive_bytes_total{name!="",interface="eth0"}[2m])))*8/1e6')
    return {"tx": [{"n": r["metric"].get("name", "?")[:14], "v": r1(float(r["value"][1]), 2)} for r in top],
            "rx": [{"n": r["metric"].get("name", "?")[:14], "v": r1(float(r["value"][1]), 2)} for r in topr]}

# ---------------- disks (scrutiny) ----------------
def disks():
    d = getj(SCRUTINY + "/api/summary")["data"]["summary"]
    out = []
    for wwn, v in d.items():
        dev = v["device"]
        t = (v.get("smart") or {}).get("temp")
        if t is None or not (0 < t < 100):  # e.g. Patriot P220 reports -57: use raw SMART 194/190 instead
            try:
                at = getj(f"{SCRUTINY}/api/device/{wwn}/details")["data"]["smart_results"][0]["attrs"]
                for k in ("194", "190"):
                    rv = (at.get(k) or {}).get("raw_value")
                    if rv is not None and 0 < (rv & 0xFF) < 100:
                        t = rv & 0xFF
                        break
            except Exception:
                pass
        out.append({"n": dev.get("device_name", "?"), "m": (dev.get("model_name") or "?")[:18],
                    "t": t if (t is not None and 0 < t < 100) else None,
                    "c": round((dev.get("capacity") or 0) / 1e12, 1)})
    out.sort(key=lambda x: x["n"])
    return {"d": out}

# ---------------- kuma ----------------
def kuma():
    meta = getj(f"{KUMA}/api/status-page/{KUMA_SLUG}")
    hbd = getj(f"{KUMA}/api/status-page/heartbeat/{KUMA_SLUG}", timeout=6)
    hb, upl = hbd["heartbeatList"], hbd.get("uptimeList", {})
    up = down = pend = maint = 0
    bad, groups, worst, pings = [], [], [], []
    for g in meta["publicGroupList"]:
        sts = ""
        for m in g["monitorList"]:
            mid, name = m["id"], m["name"]
            beats = hb.get(str(mid)) or []
            st = beats[-1]["status"] if beats else 2
            sts += str(st)
            if st == 1: up += 1
            elif st == 0: down += 1; bad.append(name)
            elif st == 3: maint += 1
            else: pend += 1; bad.append(name + " (?)")
            u = upl.get(f"{mid}_24")
            if u is not None: worst.append((u, name))
            if beats and beats[-1].get("ping"): pings.append((beats[-1]["ping"], name))
        groups.append({"n": g["name"][:14], "s": sts})
    worst.sort(); pings.sort(reverse=True)
    return {"total": up + down + pend + maint, "up": up, "down": down, "pend": pend, "maint": maint,
            "bad": bad[:8], "g": groups,
            "w": [{"n": n[:22], "u": round(u * 100, 2)} for u, n in worst[:4]],
            "slow": [{"n": n[:22], "ms": int(p)} for p, n in pings[:3]]}

def kuma_group(i):
    meta = getj(f"{KUMA}/api/status-page/{KUMA_SLUG}")
    hb = getj(f"{KUMA}/api/status-page/heartbeat/{KUMA_SLUG}", timeout=6)["heartbeatList"]
    g = meta["publicGroupList"][i]
    out = []
    for m in g["monitorList"]:
        beats = hb.get(str(m["id"])) or []
        out.append({"n": m["name"][:23], "s": beats[-1]["status"] if beats else 2})
    return {"g": g["name"], "m": out}

# ---------------- ntfy ----------------
def ntfy():
    h = {"Authorization": "Bearer " + NTFY_TOKEN} if NTFY_TOKEN else {}
    raw = get(f"{NTFY}/{NTFY_TOPIC}/json?poll=1&since=24h", h).decode()
    msgs = [json.loads(l) for l in raw.splitlines() if l.strip()]
    msgs = [m for m in msgs if m.get("event") == "message"]
    if not msgs:
        return {"n": 0}
    m = msgs[-1]
    hi = [x for x in msgs if x.get("priority", 3) >= 4]
    return {"r": [{"t": x["time"], "p": x.get("priority", 3), "title": (x.get("title") or x.get("message") or "")[:44]} for x in reversed(msgs[-5:])],
            "n": len(msgs), "hi": len(hi), "id": m["id"], "t": m["time"], "p": m.get("priority", 3),
            "title": (m.get("title") or "")[:60], "msg": (m.get("message") or "")[:220]}

# ---------------- jellyfin ----------------
REASONS = (("ContainerNotSupported", "container"), ("VideoCodecNotSupported", "video codec"),
           ("AudioCodecNotSupported", "audio codec"), ("SubtitleCodecNotSupported", "subtitles"),
           ("ContainerBitrateExceedsLimit", "bitrate limit"), ("AudioChannelsNotSupported", "audio ch"),
           ("VideoRangeTypeNotSupported", "HDR"), ("VideoResolutionNotSupported", "resolution"))

def jellyfin():
    if not JF_KEY:
        return {"err": "no key"}
    h = {"Authorization": f'MediaBrowser Token="{JF_KEY}"'}
    ss = getj(f"{JF}/Sessions?activeWithinSeconds=120", h)
    out = []
    for s in ss:
        item = s.get("NowPlayingItem")
        if not item:
            continue
        title = item.get("Name", "?")
        if item.get("SeriesName"):
            title = f'{item["SeriesName"]} - {title}'
        ti = s.get("TranscodingInfo") or {}
        pos = (s.get("PlayState") or {}).get("PositionTicks") or 0
        run = item.get("RunTimeTicks") or 0
        reasons = ti.get("TranscodeReasons") or []
        why = reasons[0] if reasons else ""
        for a, b in REASONS:
            why = why.replace(a, b)
        out.append({"pr": round(pos / run, 3) if run else 0, "why": why[:20], "br": round((ti.get("Bitrate") or 0) / 1e6, 1),
                    "u": s.get("UserName", "?")[:16], "t": title[:40], "c": (s.get("Client") or "")[:16],
                    "tc": 0 if ti.get("IsVideoDirect", True) and ti.get("IsAudioDirect", True) else 1,
                    "p": 1 if (s.get("PlayState") or {}).get("IsPaused") else 0})

    def stats():
        c = getj(f"{JF}/Items/Counts", h)
        users = getj(f"{JF}/Users", h)
        latest = getj(f"{JF}/Items?SortBy=DateCreated&SortOrder=Descending&Limit=5&Recursive=true"
                      f"&IncludeItemTypes=Movie,Episode&Fields=DateCreated", h).get("Items", [])
        lat = []
        for it in latest:
            n = it.get("Name", "?")
            if it.get("SeriesName"):
                n = f'{it["SeriesName"]} {("S%02dE%02d" % (it.get("ParentIndexNumber") or 0, it.get("IndexNumber") or 0))}'
            dc = it.get("DateCreated", "")[:19]
            try:
                ts = calendar.timegm(time.strptime(dc, "%Y-%m-%dT%H:%M:%S"))
            except Exception:
                ts = 0
            lat.append({"n": n[:34], "t": ts, "k": "M" if it.get("Type") == "Movie" else "E"})
        return {"mov": c.get("MovieCount", 0), "ser": c.get("SeriesCount", 0), "ep": c.get("EpisodeCount", 0),
                "song": c.get("SongCount", 0), "alb": c.get("AlbumCount", 0), "users": len(users), "lat": lat}
    return {"s": out[:6], "st": cached("jfstats", 60, stats)}

# ---------------- pi-hole v6 ----------------
_ph = {"sid": None, "exp": 0}
def ph_get(path):
    def auth():
        r = json.loads(get(PH + "/api/auth", {"Content-Type": "application/json"}, 4, json.dumps({"password": PH_PW}).encode()))
        s = r["session"]
        if not s.get("valid"):
            raise PermissionError("auth")
        _ph["sid"], _ph["exp"] = s["sid"], time.time() + s.get("validity", 300) - 30
    if not _ph["sid"] or time.time() > _ph["exp"]:
        auth()
    try:
        return getj(PH + path, {"X-FTL-SID": _ph["sid"]})
    except urllib.error.HTTPError as e:
        if e.code == 401:
            auth()
            return getj(PH + path, {"X-FTL-SID": _ph["sid"]})
        raise

def pihole():
    if not PH_PW:
        return {"err": "no password"}
    s = ph_get("/api/stats/summary")
    q = s["queries"]
    tb = ph_get("/api/stats/top_domains?blocked=true&count=4").get("domains", [])
    tc = [c for c in ph_get("/api/stats/top_clients?count=8").get("clients", [])
          if (c.get("name") or "") not in ("localhost", "localhost.localdomain") and c.get("ip") not in ("127.0.0.1", "::1")][:4]
    hist = cached("phhist", 60, lambda: ph_get("/api/history").get("history", []))
    tot = downsample([x.get("total", 0) for x in hist][-144:])
    blk = downsample([x.get("blocked", 0) for x in hist][-144:])
    return {"q": q.get("total", 0), "b": q.get("blocked", 0), "pct": r1(q.get("percent_blocked", 0)),
            "uniq": q.get("unique_domains", 0), "cache": q.get("cached", 0), "fwd": q.get("forwarded", 0),
            "cl": s.get("clients", {}).get("active", 0), "grav": s.get("gravity", {}).get("domains_being_blocked", 0),
            "tb": [{"n": d["domain"][:30], "c": d["count"]} for d in tb],
            "tc": [{"n": (c.get("name") or c.get("ip") or "?").split(".")[0][:18], "c": c["count"]} for c in tc],
            "ht": tot, "hb": blk, "gage": int((time.time() - s.get("gravity", {}).get("last_update", time.time())) / 3600),
            "dev": cached("phdev", 60, ph_devices)}

def ph_devices():
    lan = E("PH_LAN_IFACE", "")   # only count devices seen on this interface (skip docker bridges); empty = all
    devs = [d for d in ph_get("/api/network/devices?max_devices=999&max_addresses=2").get("devices", []) if not lan or d.get("interface") == lan]
    now = time.time()
    online = new = 0
    newl = []
    for d in devs:
        ips = d.get("ips") or []
        last = max([d.get("lastQuery") or 0] + [i.get("lastSeen") or 0 for i in ips])
        if now - last < 3600:
            online += 1
        if now - (d.get("firstSeen") or 0) < 86400:
            new += 1
            nm = next((i.get("name") for i in ips if i.get("name")), None) or (ips[0]["ip"] if ips else d.get("hwaddr", "?"))
            newl.append({"n": str(nm).split(".")[0][:18], "v": (d.get("macVendor") or "")[:14]})
    return {"known": len(devs), "on": online, "new": new, "newl": newl[:3]}

# ---------------- weather (open-meteo) ----------------
WX_LAT, WX_LON = E("WX_LAT", ""), E("WX_LON", "")   # empty = weather off
_wx_last = {"v": None}
def weather():
    if not (WX_LAT and WX_LON):
        return {"err": "not configured"}
    def fetch():
        u = ("https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s"
             "&current=temperature_2m,apparent_temperature,weather_code,is_day,wind_speed_10m,relative_humidity_2m"
             "&hourly=temperature_2m,weather_code,precipitation_probability"
             "&daily=temperature_2m_max,temperature_2m_min,precipitation_probability_max,weather_code,sunrise,sunset"
             "&temperature_unit=fahrenheit&wind_speed_unit=mph&timezone=America%%2FNew_York&forecast_days=2") % (WX_LAT, WX_LON)
        d = getj(u, {"User-Agent": "cyd-feed"}, 8)
        c, dl, hr = d["current"], d["daily"], d["hourly"]
        now = c["time"][:13]
        try:
            i0 = hr["time"].index(now + ":00")
        except ValueError:
            i0 = 0
        hrs = [{"h": int(hr["time"][i][11:13]), "t": round(hr["temperature_2m"][i]), "c": hr["weather_code"][i],
                "p": hr["precipitation_probability"][i] or 0} for i in range(i0 + 2, min(i0 + 13, len(hr["time"])), 2)][:5]
        v = {"t": round(c["temperature_2m"]), "feel": round(c["apparent_temperature"]), "c": c["weather_code"],
             "day": c["is_day"], "wind": round(c["wind_speed_10m"]), "hum": c["relative_humidity_2m"],
             "hi": round(dl["temperature_2m_max"][0]), "lo": round(dl["temperature_2m_min"][0]),
             "pop": dl["precipitation_probability_max"][0] or 0,
             "rise": dl["sunrise"][0][11:16], "set": dl["sunset"][0][11:16],
             "tmhi": round(dl["temperature_2m_max"][1]), "tmlo": round(dl["temperature_2m_min"][1]), "tmc": dl["weather_code"][1],
             "hrs": hrs, "at": int(time.time())}
        _wx_last["v"] = v
        return v
    try:
        return cached("wx", 600, fetch)
    except Exception:
        if _wx_last["v"]:
            return dict(_wx_last["v"], stale=1)  # open-meteo hiccup: keep last good
        raise

# ---------------- qbittorrent ----------------
_qb = {"jar": None}
def qb_open(path, data=None):
    if _qb["jar"] is None:
        jar = http.cookiejar.CookieJar()
        op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))
        body = urllib.parse.urlencode({"username": QB_USER, "password": QB_PASS}).encode()
        req = urllib.request.Request(QB + "/api/v2/auth/login", data=body, headers={"Referer": QB, "Origin": QB})
        r = op.open(req, timeout=4).read()
        if not any("SID" in c.name for c in jar) and b"Ok" not in r:
            raise PermissionError("qbit login")
        _qb["jar"] = op
    try:
        return json.loads(_qb["jar"].open(urllib.request.Request(QB + path, headers={"Referer": QB}), timeout=5).read())
    except urllib.error.HTTPError as e:
        if e.code == 403:
            _qb["jar"] = None
        raise

_qb_fail = {"t": 0}
def qbit():
    if not (QB_USER and QB_PASS):
        return {"err": "no login"}
    if time.time() - _qb_fail["t"] < 600:
        return {"err": "login backoff"}
    try:
        return _qbit()
    except PermissionError:
        _qb_fail["t"] = time.time()
        raise

def _qbit():
    info = qb_open("/api/v2/transfer/info")
    tors = qb_open("/api/v2/torrents/info")
    st = {}
    for t in tors:
        s = t.get("state", "")
        k = ("up" if s in ("uploading", "forcedUP") else "seed" if s in ("stalledUP", "queuedUP") else
             "dl" if s in ("downloading", "forcedDL", "metaDL") else "stall" if s == "stalledDL" else
             "pause" if "paused" in s.lower() or "stopped" in s.lower() else "err" if s in ("error", "missingFiles") else "other")
        st[k] = st.get(k, 0) + 1
    act = sorted([t for t in tors if t.get("upspeed", 0) + t.get("dlspeed", 0) > 0],
                 key=lambda t: -(t.get("upspeed", 0) + t.get("dlspeed", 0)))[:4]
    ul = sum(t.get("uploaded", 0) for t in tors); dl = sum(t.get("downloaded", 0) for t in tors)
    return {"ul": r1(info.get("up_info_speed", 0) * 8 / 1e6, 2), "dl": r1(info.get("dl_info_speed", 0) * 8 / 1e6, 2),
            "sul": r1(info.get("up_info_data", 0) / 1e9), "sdl": r1(info.get("dl_info_data", 0) / 1e9),
            "conn": info.get("connection_status", "?"), "dht": info.get("dht_nodes", 0),
            "n": len(tors), "st": st, "ratio": r1(ul / dl, 2) if dl else None, "tul": r1(ul / 1e12, 2),
            "a": [{"n": t.get("name", "?")[:30], "u": r1(t.get("upspeed", 0) * 8 / 1e6, 2),
                   "d": r1(t.get("dlspeed", 0) * 8 / 1e6, 2), "p": r1(t.get("progress", 0), 2)} for t in act]}

# ---------------- home assistant ----------------
def ha_states():
    return getj(HA + "/api/states", {"Authorization": "Bearer " + HA_TOKEN}, 6)

def homeassistant():
    if not HA_TOKEN:
        return {"err": "no token"}
    sts = ha_states()
    by = {s["entity_id"]: s for s in sts}
    lights = [s for s in sts if s["entity_id"].startswith("light.")]
    on = sum(1 for s in lights if s["state"] == "on")
    upd = [s["attributes"].get("friendly_name", s["entity_id"])[:24] for s in sts if s["entity_id"].startswith("update.") and s["state"] == "on"]
    unav = sum(1 for s in sts if s["state"] == "unavailable")
    tog = []
    for e in HA_TOGGLE:
        s = by.get(e)
        if not s:
            continue
        br = s["attributes"].get("brightness")
        tog.append({"e": e, "n": s["attributes"].get("friendly_name", e)[:18], "on": 1 if s["state"] == "on" else 0,
                    "br": int(br / 2.55) if br else 0})
    pins = []
    for e in HA_PINS:
        s = by.get(e)
        if s:
            pins.append({"n": s["attributes"].get("friendly_name", e)[:20], "v": str(s["state"])[:10],
                         "u": (s["attributes"].get("unit_of_measurement") or "")[:4]})
    autos = sum(1 for s in sts if s["entity_id"].startswith("automation.") and s["state"] == "on")
    return {"lon": on, "ln": len(lights), "upd": len(upd), "updn": upd[:3], "unav": unav, "ent": len(sts),
            "auto": autos, "tog": tog, "pins": pins[:6]}

def ha_toggle(e):
    if e not in HA_TOGGLE or not HA_TOKEN:
        return 403
    dom = e.split(".")[0]
    if dom not in ("light", "switch", "fan", "input_boolean"):
        return 403
    get(f"{HA}/api/services/{dom}/toggle", {"Authorization": "Bearer " + HA_TOKEN, "Content-Type": "application/json"},
        5, json.dumps({"entity_id": e}).encode())
    _cache["t"] = 0  # force fresh data next poll
    return 200

# ---------------- mothership ----------------
MS = E("GPU_HOST", "")                      # GPU box running cyd-stats (:9103) and Ollama; empty = page off
GPU_STATUS_URL = E("GPU_STATUS_URL", "")     # optional extra agent with GPU JSON (same keys as cyd-stats "gpu")
GPU_INFER_URL = E("GPU_INFER_URL", "")       # optional inference-log endpoint
def mothership():
    if not MS:
        return {"err": "not configured"}
    def g(url, t=2.5):
        if not url:
            return None
        try:
            return getj(url, timeout=t)
        except Exception:
            return None
    with ThreadPoolExecutor(5) as ex:
        f_st = ex.submit(g, GPU_STATUS_URL)
        f_hs = ex.submit(g, f"http://{MS}:9103/stats")
        f_ps = ex.submit(g, f"http://{MS}:11434/api/ps")
        f_inf = ex.submit(g, GPU_INFER_URL)
        f_tags = ex.submit(lambda: cached("mstags", 300, lambda: g(f"http://{MS}:11434/api/tags", 4)))
    st, hs, ps, inf, tags = f_st.result(), f_hs.result(), f_ps.result(), f_inf.result(), f_tags.result()
    if not st and not hs:
        return {"up": 0}
    hs = hs or {}
    st = dict(hs.get("gpu") or {}, **(st or {}))   # cyd-stats GPU fields, overridden by the optional status agent
    models = [{"n": m["name"][:24], "v": round(m.get("size_vram", 0) / 1e9, 1)} for m in (ps or {}).get("models", [])][:2]
    last = (inf or {}).get("last") or {}
    rm = (hs.get("rmount") or [{}])[0]
    return {"up": 1, "upt": st.get("uptime_seconds"), "gb": st.get("gpu_busy"), "vu": st.get("vram_used_gb"), "vt": st.get("vram_total_gb"),
            "w": st.get("watts"), "gt": st.get("temp_c"), "gj": st.get("temp_junction_c"), "fan": st.get("fan_rpm"), "clk": st.get("sclk_mhz"),
            "steam": st.get("steam"), "cpu": hs.get("cpu"), "ct": hs.get("ctemp"), "load": hs.get("load"), "ram": hs.get("ram"), "ramt": hs.get("ramt"),
            "disk": hs.get("disk"), "nvme": hs.get("nvme"), "rp": rm.get("pct"), "rf": rm.get("free"), "hdd": hs.get("hdd") or [],
            "models": models, "nmod": len((tags or {}).get("models", [])),
            "runs": (inf or {}).get("runs_24h"), "tok": (inf or {}).get("tokens_24h"), "tps": (inf or {}).get("avg_tok_s"),
            "lm": (last.get("model") or "")[:24], "lt": int(last.get("ts") or 0), "ltps": last.get("tok_s"),
            "top": hs.get("top"), "hist": hs.get("hist") or {}, "rx": hs.get("rx"), "tx": hs.get("tx"),
            "swap": hs.get("swap"), "cores": hs.get("cores"), "w2": hs.get("w")}

# ---------------- assemble ----------------
_cache = {"t": 0, "body": b"{}"}
_lock = threading.Lock()
SOURCES = {"m": prom, "h": ranges, "k": kuma, "a": ntfy, "j": jellyfin, "p": pihole, "q": qbit,
           "ha": homeassistant, "dm": domains, "tr": traffic, "dk": lambda: cached("disks", 60, disks), "wx": weather, "ms": mothership}

def build():
    parts = {}
    with ThreadPoolExecutor(len(SOURCES)) as ex:
        futs = {k: ex.submit(safe, fn) for k, fn in SOURCES.items()}
        for k, f in futs.items():
            parts[k] = f.result()
    parts["ts"] = int(time.time())
    return json.dumps(parts, separators=(",", ":")).encode()

class H(BaseHTTPRequestHandler):
    def _send(self, code, b=b"", ctype="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        if u.path == "/kuma/group":
            try:
                return self._send(200, json.dumps(kuma_group(int(urllib.parse.parse_qs(u.query).get("i", ["0"])[0]))).encode())
            except Exception:
                return self._send(502)
        if u.path != "/cyd":
            return self._send(404)
        with _lock:
            if time.time() - _cache["t"] > CACHE_S:
                _cache["body"] = build(); _cache["t"] = time.time()
            b = _cache["body"]
        self._send(200, b)

    def do_POST(self):
        u = urllib.parse.urlparse(self.path)
        if u.path != "/ha/toggle":
            return self._send(404)
        e = urllib.parse.parse_qs(u.query).get("e", [""])[0]
        try:
            code = ha_toggle(e)
        except Exception:
            code = 502
        self._send(code, b'{"ok":%d}' % (code == 200))

    def log_message(self, *a):
        pass

if __name__ == "__main__":
    ThreadingHTTPServer((BIND, PORT), H).serve_forever()
