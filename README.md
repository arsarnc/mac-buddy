# Mac Buddy

A small USB side screen for your Mac: live CPU, GPU, memory, network, temperature, battery, disk,
Claude Code token usage, weather, stock prices, your next meetings and the song playing on a 3.5" ESP32-S3 touch display. A menu bar app
on the Mac sends the data over the USB-C cable, or over Bluetooth so the board can sit anywhere
nearby on a USB charger. The board needs no Wi-Fi.

<p align="center">
  <img src="docs/images/overview.png" width="240" alt="Overview page">
  <img src="docs/images/claude.png" width="240" alt="Claude Code usage page">
</p>

## Hardware

- **JC3248W535** board: ESP32-S3 (16 MB flash, 8 MB PSRAM), 3.5" 320×480 IPS, AXS15231B display +
  capacitive touch (QSPI display, touch on I2C 0x3B)
- A USB-C data cable to the Mac
- A Mac with macOS 14 (Sonoma) or newer. Tested on an Apple Silicon (M4) MacBook

## Screens

Swipe left/right between the main pages. You choose which ones are on, and their order, in the app's
Settings. To jump straight to a page, swipe down from the top edge, tap the page dots, or long-press
any main page for a grid of all pages (swipe up or tap outside to close), or pick one under **Show on Board** in the menu bar menu.

| Page | What it shows |
|---|---|
| **Mac stats** (main) | CPU, GPU, memory pressure and network graphs (last 60 s); CPU temperature, battery, disk |
| **CPU** (tap card) | 2.5 min load graph, user / system, load average, temperature, per-core bars (P and E cores), top apps |
| **GPU** (tap card) | 2.5 min busy graph, renderer / tiler, GPU memory in use and allocated |
| **Memory** (tap card) | Memory pressure (Normal / Warning / Critical), App / Wired / Compressed / Cache / Free, swap, top apps |
| **Network** (tap card) | Download and upload graphs, connection type, interface, IP, totals since boot, peaks |
| **Claude Code** (main) | Tokens today, current 5-hour window and when it resets, output tokens per minute, by model and project |
| **Weather** (main) | A card per city (up to 8, drag to scroll): now, condition, high / low and air quality |
| **Weather detail** (tap a city) | Now, feels-like, high / low, humidity, wind, rain, sunrise / sunset, air quality (US AQI, PM2.5), next 24 hours, 5 days. Tap to go back |
| **Stocks** (main) | Up to 6 symbols (stocks, ETFs, indexes, crypto, currencies) with price, change and today's chart. Tap one for a big chart (with your price lines), day / 52-week range and volume. Flashes when a price crosses one of your lines |
| **Now Playing** (main) | Song, artist, album and artwork from Apple Music or Spotify, with a progress bar and previous / play-pause / next buttons that control the player on the Mac |
| **Clock** (main) | Big time and date, world clocks for your Weather cities, and a summary: current weather, next meeting and the song playing. Settings > General can bring the board back here after 1, 5 or 15 minutes without a touch |
| **Calendar** (main) | Your next meeting with a countdown (or time left, if it's on now), then the rest of today and tomorrow, with each calendar's colour. Thai titles use a Thai font |
| **About** (tap the Mac name) | Model (e.g. MacBook Air 15-inch, M4, 2025), macOS, chip, CPU / GPU cores, memory, storage, display, uptime, battery health |

Tap a detail page to go back. Tap the Mac name at the top for About This Mac.
The screen dims when the Mac stops sending (or after a while without a touch, if you choose that in
Settings); tap to wake it.

| Overview | CPU | GPU |
|:---:|:---:|:---:|
| <img src="docs/images/overview.png" width="200" alt="Overview"> | <img src="docs/images/cpu.png" width="200" alt="CPU detail"> | <img src="docs/images/gpu.png" width="200" alt="GPU detail"> |
| **Memory** | **Network** | **Claude Code** |
| <img src="docs/images/memory.png" width="200" alt="Memory detail"> | <img src="docs/images/network.png" width="200" alt="Network detail"> | <img src="docs/images/claude.png" width="200" alt="Claude Code usage"> |

Screenshots are read straight from the board's frame buffer, with names hidden (see
[Screenshots](#screenshots)).

## The Mac app

**Mac Buddy** lives in the menu bar. Its menu shows the connection status, **Settings…**,
**Take Screenshots** and **Quit**. Settings has four tabs:

| Tab | Settings |
|---|---|
| **General** | Board status and firmware (install / update / erase), connection (USB only / USB, or Bluetooth when unplugged / Bluetooth only), brightness, when to dim, menu bar icon (including live CPU %), open at login, hide the Mac name / IP / project names |
| **Pages** | Turn main pages on or off and set their swipe order |
| **Weather** | Use your current location (shown first, follows you when you move), search and add up to 8 cities, °C / km/h or °F / mph |
| **Stocks** | Search and add up to 6 symbols by company name or symbol, e.g. `Apple`, `PTT.BK`, `BTC-USD`. Up to 4 price lines per symbol for alerts |

**Bluetooth.** Pick a connection with Bluetooth under Settings → General. The first time, the board
shows a 6-digit code and macOS asks you to type it. The link is encrypted (LE Secure Connections
with that code), so nobody nearby can read what's sent or put things on the screen. The board stays
paired after that. Installing firmware and taking screenshots still need the cable.

**Price alerts.** When a price crosses one of a symbol's lines, up or down, the whole board flashes
(green for above, red for below) until you tap **Dismiss** on it, or pick **Dismiss Stock Alert**
in the menu. A price has to clear the line by 0.1% to count, the same line stays quiet for 15
minutes after an alert, and which side of each line the price is on is saved, so restarting the app
doesn't repeat an alert. The lines also show on each symbol's big chart.

The Weather and Stocks pages only appear on the board once you've added a city or a symbol.

## Step-by-step setup

About 15 minutes the first time, most of it waiting for downloads. Every command below is typed
into the **Terminal** app (Applications → Utilities → Terminal), one at a time.

### What you need

- A **JC3248W535** board (3.5" ESP32-S3 touch display). Other ESP32 boards will not work: the
  screen and pins are specific to this one.
- A USB-C cable that carries **data** (some cheap cables only charge).
- A Mac with macOS 14 or newer. Apple Silicon (M1 or newer) is needed for the CPU temperature.

### Step 1: Install Apple's command line tools

They include `git`, `python3` and the Swift compiler. Skip this step if `swift --version` already
prints a version.

```bash
xcode-select --install
```

A window opens; click **Install** and wait for it to finish. You do not need Xcode.

### Step 2: Download Mac Buddy

```bash
cd ~
git clone https://github.com/arsarnc/mac-buddy.git
cd mac-buddy
```

(Or click **Code → Download ZIP** on GitHub, unzip it, and `cd` into the folder.)
Every following step runs from inside this `mac-buddy` folder.

### Step 3: Install PlatformIO (builds the board's firmware)

This installs it into its own folder so it doesn't touch anything else on your Mac:

```bash
python3 -m venv ~/platformio-venv
~/platformio-venv/bin/pip install platformio
```

### Step 4: Build and install the app

```bash
app/build.sh install
```

This builds the board's firmware, builds **Mac Buddy.app** with the firmware inside, copies it to
your **Applications** folder (in your home folder) and opens it. The first time, PlatformIO
downloads the ESP32 toolchain (several hundred MB), so this can take 5–10 minutes.

When it's done, a small display icon appears in the menu bar.

### Step 5: Plug in the board and install the firmware

1. Connect the board to the Mac with the USB-C cable.
2. Click the menu bar icon → **Settings…**. On the **General** tab the status says
   *Board found … no Mac Buddy firmware*.
3. Click **Install Firmware**, then **Install**. It takes about 15 seconds; keep the cable plugged
   in.

The board restarts and within a few seconds shows the Mac stats page. You're done.

- **Status says "Not connected"?** Try another cable (it may be charge-only) or another USB port.
- **Install fails?** Put the board in download mode by hand: hold **BOOT**, press and release
  **RST**, release **BOOT**. Then click **Install Firmware** again.

### Step 6: Set it up

In **Settings**:

- **General**: turn on **Open Mac Buddy at login** so it starts by itself.
- **Pages**: choose the pages you want and their order.
- **Weather** / **Stocks**: add cities and symbols.

On the board, **tap** the CPU, GPU, Memory or Network card for its detail page and **swipe** left or
right for the other pages. Swipe down from the top (or tap the page dots, or long-press) for the page grid.

### Every day after that

Plug in the board. If **Open at login** is on, there's nothing else to do; otherwise open
**Mac Buddy** from your Applications folder. The board keeps its firmware when it's unplugged.

### Updating to a newer version

```bash
cd ~/mac-buddy
git pull
app/build.sh install
```

If the new version has newer firmware, **Settings → General** shows **Update to x.y.z** next to the
board's firmware version. Click it.

## Where the data comes from

Everything is read without admin rights (no `sudo`).

- CPU, memory, swap, disk, battery, network: Mach host statistics, `sysctl`, `statfs`,
  IOKit power sources, the routing table and SystemConfiguration
- Memory pressure: `kern.memorystatus_vm_pressure_level` / `kern.memorystatus_level`
- CPU temperature: Apple Silicon HID temperature sensors (hottest SoC die sensor)
- GPU: IOAccelerator performance statistics
- Top apps: `ps`, grouped by app name
- About This Mac: `ioreg` (model name), `system_profiler` (chip, cores, display, battery), `sysctl`.
  Serial numbers are not read.
- Claude Code usage: Claude Code's local logs in `~/.claude/projects/**/*.jsonl`, read
  incrementally. Plan limits and claude.ai usage are not stored locally, so they are not shown.
- Weather and air quality: [Open-Meteo](https://open-meteo.com) forecast, geocoding and air-quality
  APIs (free, no account), every 15 minutes. Air quality is the CAMS model, so it can differ from
  nearby monitoring stations.
- Current location (optional, Settings > Weather): macOS Location Services, checked every 15 minutes.
  The coordinates are rounded to about 1 km before they're sent to Open-Meteo, and aren't saved; the
  place name comes from Apple's geocoder. With names hidden, the board shows "Current location".
- Now Playing: Apple Music and Spotify through AppleScript, only while they're already running.
  The first time, macOS asks to let Mac Buddy control them (System Settings → Privacy & Security →
  Automation). Turn the page off in Settings and they're never asked. Artwork is sent to the board
  as raw 200×200 RGB565 pixels.
- Calendar: the Mac's Calendar app through EventKit, so every account added there (iCloud,
  Google, Exchange...) is included. macOS asks for Calendar access the first time; nothing is read
  while the page is off. With names hidden, titles show as "Event" and locations are left out.
- Stocks: Yahoo Finance's public chart and search endpoints (unofficial, no account), every minute.
  Prices may be delayed (for example about 15 minutes for the Thai market). All of it lives in
  `app/Sources/MacBuddy/Stocks.swift`, so another source can be swapped in there.

Only the weather and stock requests leave your Mac; they contain the cities' coordinates and the
symbols you added.

## Screenshots

Choose **Take Screenshots** in the menu bar menu. It saves a PNG of every page (read back from the
board's frame buffer) into **Pictures/Mac Buddy**. For pictures you want to share, first turn on
**Hide Mac name, IP address and project names** in Settings → General.

`mac/screenshot.sh` does the same from Terminal.

## Project layout

```
platformio.ini        board + library versions (espressif32 6.9.0, Arduino_GFX 1.4.9, U8g2, ArduinoJson 7)
src/main.cpp          screens, touch (tap / swipe), backlight dimming, screenshot service
src/mac.h, mac.cpp    data model, firmware version and the JSON line parser (USB or Bluetooth)
src/ble.h, ble.cpp    Bluetooth LE link (NimBLE): UART-style service, passkey pairing
app/build.sh          builds the firmware and "Mac Buddy.app" (Apple command line tools only, no Xcode)
app/Sources/MacBuddy/ the menu bar app (SwiftUI):
  Engine.swift          finds the board, handshake, sends one line per second
  Bluetooth.swift       Bluetooth LE link (CoreBluetooth), same lines as USB
  SystemStats.swift     CPU, memory, GPU, temperature, network, battery, disk, top apps
  ClaudeUsage.swift     Claude Code usage from its local logs
  Weather.swift         Open-Meteo forecast + air quality
  Location.swift        current location for Weather (Location Services)
  Stocks.swift          Yahoo Finance prices
  StockAlerts.swift     price-line crossings, without repeat alerts
  NowPlaying.swift      Apple Music / Spotify track, artwork and controls
  CalendarEvents.swift  today's and tomorrow's events (EventKit)
  Flasher.swift         installs / erases firmware through the ESP32-S3 ROM bootloader
  Settings*.swift       settings and the Settings window
mac/                  the original Python sender (mac/run.sh) and mac/screenshot.sh
docs/images/          screenshots used in this README
```

## Protocol

The app finds the board by saying `HELLO`; Mac Buddy firmware answers `MACBUDDY <version>`. Ports
that don't answer get nothing else.

Then the Mac sends one JSON line per second over USB serial (115200) or Bluetooth: stats, the clock and the
settings (`cfg`: pages, brightness, dimming, back-to-Clock timer), plus `go` (a page code) when you
pick a page under **Show on Board**. Every 10 seconds it adds Claude Code usage (`cl`),
weather (`wx`), stocks (`st`) and calendar events (`cal`). Now Playing (`np`) comes every second; its artwork follows
as `ART <id> <w> <h> <bytes>` plus raw pixels in 4 KB chunks, each acknowledged with
`ARTACK <bytes>` so the board's receive buffer never overflows. It's sent when the track changes,
or when the board asks with `ARTNEED <id>` (e.g. after a restart). The board's buttons send back `NP prev`,
`NP playpause` or `NP next`. While a price-line alert is waiting, each line carries it as `al`;
the board's Dismiss button answers `ALERTOK <id>`. The board keeps 150 seconds of history for the graphs. See
`app/Sources/MacBuddy/Engine.swift` and `src/mac.cpp`.

Over Bluetooth the same bytes go through a GATT service (`6e400001-b5a3-f393-e0a9-4d41430b0001`):
the Mac writes to `…0002` (write without response, up to 512 bytes a packet) and the board answers on
`…0003` (notify). Both need an encrypted, authenticated link. Reading `…0003` returns the firmware
version and is what makes macOS pair the first time.

Screenshots use a small request/response exchange on the USB port: `SHOT <page>` renders and holds
a page, `ROWS <y> <n>` returns n rows of raw RGB565 with a byte checksum, `DONE` resumes normal
drawing. Blocks are small and retried because the ESP32-S3's USB-serial output can stall briefly.

Firmware install and erase use the ESP32-S3's built-in ROM bootloader protocol (the one `esptool`
speaks), so the app doesn't need esptool or Python. `build.sh` bundles one merged image
(bootloader, partition table, app) that is written from address 0 and checked with MD5.

## Troubleshooting

- **Menu bar icon has a warning triangle**: no board found, or the board has no Mac Buddy firmware.
  Open Settings → General to see which.
- **Install Firmware fails**: hold **BOOT**, press and release **RST**, release **BOOT**, then try
  again. Unplugging and replugging the cable also helps.
- **Screen says "No signal"**: Mac Buddy isn't running, or another program (for example a serial
  monitor or the Python sender) has the USB port open.
- **`build.sh` says "Skipping firmware"**: PlatformIO wasn't found (Step 3). The app still builds,
  but it can't install firmware.
- **Flashing with PlatformIO directly**: quit Mac Buddy first (it holds the port), then
  `~/platformio-venv/bin/pio run -t upload --upload-port /dev/cu.usbmodem101`, using the port from
  `ls /dev/cu.usbmodem*`.
- **Bluetooth never connects**: check Settings → General for the status. To pair again from
  scratch, click **Use a Different Board**; if macOS still remembers an old pairing, remove
  "Mac Buddy" in System Settings → Bluetooth first.
- **CPU Temp shows "n/a"**: the temperature sensors are only read on Apple Silicon Macs.

## Limitations

- macOS only (Mach/IOKit APIs and Apple Silicon sensors).
- The app is signed only for your own Mac (ad hoc), so build it yourself as above rather than
  copying the .app to another Mac. An ad-hoc signature changes with every rebuild, so macOS asks
  again for Calendar and Music / Spotify access. To avoid that, run `app/make-signing-cert.sh` once:
  it creates a local signing certificate ("Mac Buddy Local Signing", in your login keychain) that
  `build.sh` then uses, so the signature stays the same.
- Per-app GPU use needs admin rights, so the GPU page has no app list.
- Claude Code usage covers Claude Code on this Mac only (CLI and the desktop app's Code tab).
  claude.ai chats, other computers and remaining plan limits are not available locally.
- Now Playing supports Apple Music and Spotify only (not browsers or other players): macOS 15.4
  closed the system-wide "now playing" API to other apps.
- Stock prices come from an unofficial Yahoo Finance endpoint that can change without notice.
