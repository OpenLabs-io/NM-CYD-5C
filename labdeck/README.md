# LabDeck

A homelab status panel for the NM-CYD-C5. Twelve touch pages of live data from
the services you already run: uptime, server and GPU box stats, storage, network,
Pi-hole, torrents, Jellyfin, Home Assistant, your domains, alerts and weather.

Big readable numbers, rounded cards, anti-aliased fonts, a full-colour frame
buffer in PSRAM. Tap a tile on the overview to open its page. Tap a light on the
Home page to toggle it.

![LabDeck overview](screenshots/overview.png)

All pages, captured live from the board over Wi-Fi (`/screen.bmp`):

![All LabDeck pages](screenshots/all-pages.png)

## How it works

```
 your services ──►  cyd-feed (Docker, on the server)  ──► one ~5 KB JSON ──►  LabDeck (board)
 Prometheus, Kuma,      collects, caches 5 s,               GET /cyd            draws 12 pages
 ntfy, Jellyfin,        holds all credentials               every 5 s
 Pi-hole, qBittorrent,
 Home Assistant,     ◄── gpu-agent/cyd-stats (on the GPU box, :9103)
 Scrutiny, Caddy,
 Open-Meteo
```

The board never talks to your services directly and holds no credentials beyond
Wi-Fi. A raw Uptime Kuma heartbeat dump alone is ~140 KB, too big for an MCU to
parse comfortably; the feed boils everything down to one small document.

Every source is optional. Leave its settings blank and that page says
"not connected" while the rest work.

## Pages

| Page | Shows | Source |
|---|---|---|
| Overview | 12 tiles, weather and clock in the header | everything |
| Services | 4 category cards; tap one for its services by name | Uptime Kuma status page |
| Server | CPU and temp graphs (1 h), memory, swap, temps, load, uptime, containers | Prometheus (node_exporter, cadvisor) |
| Storage | data-filesystem gauge, ZFS pool state, ARC, every drive's temp, disk I/O | Prometheus, Scrutiny |
| GPU box | GPU ring, VRAM, temps, fan, clock, and what's running on the GPU (games included, however launched) | gpu-agent, Ollama |
| GPU box · System | CPU/GPU 1 h graphs, RAM, temps, swap, network, a backup array | gpu-agent |
| Network | upload/download now, data used today, who's sending the most | Prometheus |
| Pi-hole | blocked %, queries, devices active vs known, **new devices today**, top blocked, busiest device | Pi-hole v6 API |
| Torrents | speeds, seeding/downloading/stalled/errors, VPN port, ratio, active torrents | qBittorrent |
| Jellyfin | now playing (direct vs transcode and why), library counts, recently added | Jellyfin API |
| Home | tap-to-toggle lights, lights on, updates, offline devices, automations | Home Assistant |
| Domains | requests today, errors, p95 latency, busiest hosts, TLS cert days left | Caddy metrics |
| Alerts | latest alert in full, earlier ones | ntfy |
| Weather | now, feels-like, high/low, rain, wind, next 10 h, tomorrow | Open-Meteo |

Alarms: a service going down, the pool degrading, or a priority 4+ ntfy alert
turns the header red and jumps to that page. Tap to acknowledge.

## Setup

### 1. The feed (on your server)

```bash
cd feed
cp .env.example .env && chmod 600 .env   # fill in what you have
docker compose up -d
curl http://localhost:8898/cyd           # should return JSON
```

Tips for the credentials:

- **ntfy:** make a dedicated user with read-only access to your alert topic.
- **Jellyfin:** a dedicated API key (Dashboard → API Keys).
- **Pi-hole v6:** an app password (Settings → Web interface / API).
- **Home Assistant:** a long-lived token. `HA_TOGGLE` lists the only entities
  the panel may toggle (lights/switches); anything else is refused.
- After editing `.env`, run `docker compose up -d` again. A plain restart does
  not re-read it.

The feed has no auth on `/cyd`. Keep port 8898 on your LAN.

### 2. The GPU agent (optional, on a Linux box with an AMD GPU)

`gpu-agent/cyd-stats.py` is a tiny read-only stats server (Python standard
library only). It reports CPU, RAM, temps, network and AMD GPU stats from sysfs,
keeps an hour of history, and works out which process is actually using the GPU
from per-process DRM engine time, so a game shows up however it was launched.

```bash
mkdir -p ~/.local/bin ~/.config/systemd/user
cp gpu-agent/cyd-stats.py ~/.local/bin/
cp gpu-agent/cyd-stats.service ~/.config/systemd/user/
systemctl --user daemon-reload && systemctl --user enable --now cyd-stats
loginctl enable-linger "$USER"       # keep it running when logged out
curl localhost:9103/stats
```

Open port 9103 to your feed host only, e.g.
`sudo ufw allow from <feed-host-ip> to any port 9103 proto tcp`.
Then set `GPU_HOST` in the feed's `.env`.

### 3. The firmware (on the board)

```bash
cd firmware
cp labdeck/config.h.example labdeck/config.h   # Wi-Fi, feed URL, timezone...
sh build.sh
```

Needs the esp32 Arduino core **3.3.x** (tested 3.3.4), plus:

- **TFT_eSPI, the [H4W9 fork](https://github.com/H4W9/TFT_eSPI), branch `ESP32-C5`.**
  Stock TFT_eSPI has no ESP32-C5 support.
- ArduinoJson 6.x
- WiFiManager 2.0.17

Flash `build/labdeck.ino.merged.bin` at `0x0`, or put `build/labdeck.ino.bin`
on an SD card and install it with [Launcher](../launcher/).

On first boot it asks for a three-tap touch calibration (this board's touch axes
are swapped), then joins Wi-Fi. If Wi-Fi or the feed URL isn't set, it opens a
setup hotspot named **LabDeck**.

## On the board

- **Touch:** overview tiles open pages. On a page: header = back, left third =
  previous, right third = next. Long-press = backlight off/on. After 2 minutes
  idle it returns to the overview.
- **Night mode:** dims 23:00 to 07:00.
- **HTTP on port 80:** `/screen.bmp` (screenshot), `/info`, `/touch`,
  `/cal?run=1` (redo calibration).
- **Wi-Fi updates:** set `OTA_TOKEN`, then `POST /update` with header
  `X-Token`. Under Launcher this is refused on purpose: the next app slot may hold
  another firmware. Update through Launcher instead.

## License

MIT, like the rest of this repo. The font headers are generated from
[Noto Sans](https://fonts.google.com/noto/specimen/Noto+Sans) with
[`tools/mkfont.py`](../tools/) and stay under the SIL Open Font License, see
[`firmware/labdeck/FONTS-NOTICE`](firmware/labdeck/FONTS-NOTICE).

---

*Built and documented with heavy AI assistance; the hardware, testing and design direction are mine.*
