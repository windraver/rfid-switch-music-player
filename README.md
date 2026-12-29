# YotoSwitch — NFC Card MP3 Player for Nintendo Switch

> [!IMPORTANT]
> **Homebrew & Personal Use Only:** This application is strictly for **homebrew use only** on homebrew-enabled Nintendo Switch 1 consoles running custom firmware (such as Atmosphère). It was **fully developed and tested by Gemini Antigravity** and is **meant for personal, non-commercial use**. It is not affiliated with or endorsed by Nintendo or Yoto. Provide your own legally owned MP3 files (and your own console keys if you choose to package a local `.nsp`).

**YotoSwitch** turns a homebrewed Nintendo Switch (Switch 1) into a Yoto-inspired NFC card MP3 player. Tap any blank **NTAG215** card against your Right Joy-Con thumbstick (or Pro Controller) to start and resume its playlist, control playback with either Joy-Con as a one-handed remote, cast music to **Google Home / Nest speakers** on your Wi-Fi network, and upload MP3s or program cards from your phone or PC using the built-in web server.

---

## Prebuilt Homebrew Download

- **Switch Homebrew `.nro`:** Download `YotoSwitch.nro` from the [**Latest Release**](https://github.com/windraver/rfid-switch-music-player/releases/latest)
  - Copy to `sdmc:/switch/YotoSwitch/YotoSwitch.nro` and launch from Homebrew Menu (hold **R** while opening a title for Full RAM / Title Takeover mode).
- *(Note: Pre-encrypted `.nsp` files are intentionally **not** distributed in this repository because `.nsp` packaging requires your own Switch console's `prod.keys`. You can build your own local `.nsp` in one command using [`nsp/build_nsp.ps1`](nsp/build_nsp.ps1).)*

---

## Features

- **Yoto-Style NFC Card Playback (NTAG215)**
  - Uses the Switch's built-in NFC reader (`nfc:user` in `.nro` mode; automatically upgrades to `nfc:sys` in standalone `.nsp` mode to also read optional NDEF text records like `yoto:<playlist-id>`).
  - Works out of the box with **any blank NTAG215 card** via its factory 7-byte UID — no Amiibo formatting required.
  - **Tap-to-Play & Resume:** Tapping a card starts its playlist and remembers your last track and timestamp even after removing the card. Tapping the same card again toggles play/pause.
  - Synthesized Yoto-style chime when cards are tapped or paired.
- **Full MP3 Player Engine (`dr_mp3` + Switch `audout`)**
  - Smooth 48 kHz stereo resampling for MP3s of any sample rate (44.1 kHz, 48 kHz, 22 kHz, mono/stereo).
  - Sample-accurate seeking, ±15s skip, continuous hold-to-scrub fast-forward/rewind, Repeat (Off / Playlist / Single Track), Shuffle, and ID3v2/ID3v1 title & artist reading.
- **Google Home / Nest Speaker Casting (Cast v2 over Local Wi-Fi)**
  - Discovers Google Home, Nest Mini, Nest Audio, Chromecast devices, and **Speaker Groups** via `_googlecast._tcp.local` mDNS, plus manual speaker IP saving as a fallback.
  - Streams MP3s directly from the Switch's SD card over local HTTP (`206 Partial Content` byte-range streaming) over TLS (`mbedtls`) with seamless handoff between Switch speakers and Google Home speakers.
  - **Giant Standby Clock, Live Weather & Wake-Up Alarm**
    - **1st Stick Click:** Giant near-screen-size 12-hour bedside clock with **today's date**, live **Open-Meteo weather** (enter any Zip Code or city in the Menu or Web Manager, °F or °C), armed alarm indicator, and small Now Playing text.
    - **2nd Stick Click:** Ultra-dim Night Clock on pure black (`#000000`) with auto-sleep prevention.
    - **Wake-Up Alarm Clock:** Set alarm time, custom wake-up playlist, alarm volume, and repeat schedule (Once, Every Day, Weekdays, Weekends, or individual days of the week) on the Switch or via the Web Manager.
- **Switch-to-Switch Wi-Fi Sync (Shared NFC Cards Across Multiple Switches)**
  - Auto-discovers other Switches running YotoSwitch on the same Wi-Fi (or enter the other Switch's IP manually).
  - Incrementally copies playlists, MP3s, cover art, and NFC card UID mappings over Wi-Fi in **Smart Merge** mode (keeps each Switch's own playlists, resume timestamps, volume, and custom controls!) or **Exact Mirror** mode.
  - Because NTAG215 cards use permanent factory 7-byte UIDs, synced cards immediately work on both Switches!
- **Yoto-Inspired Visual GUI (SDL2)**
  - 1280×720 interface with custom JPG/PNG cover art or 12 glowing pixel-art LED icons + live 16-bar audio equalizer, system clock, **live Switch battery percentage & charging indicator**, and scannable **QR code** for the Web Manager.
  - Rename playlists either in the Web Manager or directly on the Switch using the native on-screen keyboard.
- **Built-In Wi-Fi File Server & Card Programmer (Port 8080)**
  - Starts automatically on launch (`http://<switch-ip>:8080`).
  - Drag-and-drop multi-file MP3 uploads streamed directly to the SD card in 16 KB chunks, playlist creation/renaming/styling, cover art upload, track reordering, live NFC card pairing, Cast speaker control, and remote playback.

---

## Button & Touch Controls (Kid-Friendly & Customizable)

Either a **Left Joy-Con** or **Right Joy-Con** (held vertically in one hand), Dual Joy-Con, Handheld, or Pro Controller works identically. Default kid-friendly mapping (all playback buttons can be customized in **`+` / `−` Menu → Customize Joy-Con Controls**):

| Action | Left Joy-Con | Right Joy-Con |
|---|---|---|
| **Play / Pause** | **L** or **ZL** | **R** or **ZR** |
| **Standby Clock → Night Dim → Wake** | **Left Stick Click (L3)** *(1st: giant clock · 2nd: dim · 3rd: wake)* | **Right Stick Click (R3)** *(1st: giant clock · 2nd: dim · 3rd: wake)* |
| **Volume Up / Down** | **D-Pad Up / Down** | **X / B** |
| **Next / Previous Track** | **D-Pad Right / Left** | **A / Y** |
| **Rewind / Fast Forward ±15s** *(Hold: scrub)* | **SL** (RW) / **SR** (FF) | **SL** (RW) / **SR** (FF) |
| **Analog Stick Tilt** | Disabled on main screen *(kid-safe; customizable in Menu)*; scrolls inside menus | Disabled on main screen *(kid-safe; customizable in Menu)*; scrolls inside menus |
| **Open Grouped Menu** *(Music & Audio · NFC & Sharing · Clock & Bedside · System)* | **−** *(Minus)* | **+** *(Plus)* |
| **Menu Navigation** | Stick to scroll · **D-Pad Right / L / ZL / Click** select · **D-Pad Down / −** back | Stick to scroll · **A / R / ZR / Click** select · **B / +** back |
| **Touchscreen** | Tap Play/Pause, Prev/Next, −15s/+15s, Volume dials, Progress Bar (scrub), 12-hour Clock (Dim Screen), Playlists, Cast, or Menu | — |

---

## Installation on Nintendo Switch 1

### Option 1: Install as `.nro` (Homebrew Menu — Easiest)
1. Download `YotoSwitch.nro` from [**Releases**](https://github.com/windraver/rfid-switch-music-player/releases/latest) and copy it to your Switch SD card at:
   ```
   sdmc:/switch/YotoSwitch/YotoSwitch.nro
   ```
2. Launch the Homebrew Menu (**Tip:** hold **R** while launching any installed title to open Homebrew Menu in Full RAM / Title Takeover mode) and open **YotoSwitch**.

### Option 2: Build & Install Your Own `.nsp` (Home Menu Icon)
*(Only install custom `.nsp` titles on an offline emuMMC with Atmosphère + sigpatches/sys-patch.)*

1. Build the project (`.\build.ps1`) so `YotoSwitch.nso` and `YotoSwitch.nacp` are present.
2. Dump your own Switch's `prod.keys` using **Lockpick_RCM** and run:
   ```powershell
   .\nsp\build_nsp.ps1 -ProdKeys "C:\path\to\prod.keys"
   ```
   *(The script automatically compiles `hacBrewPack` inside Docker and builds `YotoSwitch.nsp` locally without storing your keys in the repository.)*
3. Install `YotoSwitch.nsp` using **DBI** (`5: MicroSD Install`), **Awoo Installer**, or **Tinfoil**.

---

## Programming NTAG215 Cards & Uploading MP3s

1. Ensure your Switch is connected to Wi-Fi and launch **YotoSwitch**.
2. Tap **−** or **+** to display the **QR Code** and URL (e.g. `http://192.168.1.42:8080`).
3. Open that URL on your phone or computer:
   - **Playlists & MP3s tab:** Create/rename playlists, pick a color & pixel icon (or upload cover art), and drag-and-drop MP3 files straight to the Switch SD card.
   - **NFC Cards tab:** Pick a playlist, click **Tap Card to Program**, and hold any blank NTAG215 card against your **Right Joy-Con thumbstick** (or Pro Controller center).
   - **Remote Player tab:** Control playback, toggle Screen Dim mode, or scan and cast to **Google Home / Nest speakers** on your local Wi-Fi.

### SD Card Storage Layout
```
sdmc:/switch/YotoSwitch/
├── YotoSwitch.nro
├── config.json                  # Playlists, card UIDs, saved Cast speakers, resume state
└── playlists/
    └── bedtime-stories/
        ├── cover.jpg            # Optional playlist cover image
        ├── 01_moon_song.mp3
        └── 02_starlight.mp3
```

---

## Building & Testing From Source

Requires **Docker Desktop** (automatically uses `devkitpro/devkita64:latest`) or a local **devkitPro / devkitA64** toolchain (`switch-dev`, `switch-sdl2`, `switch-sdl2_ttf`, `switch-sdl2_image`, `switch-sdl2_gfx`, `switch-mbedtls`).

- **Build `.nro` + `.nso` + `.nacp` (Windows PowerShell + Docker):**
  ```powershell
  .\build.ps1
  # Clean rebuild:
  .\build.ps1 -Clean
  ```
- **Build on Linux / macOS / MSYS2:**
  ```bash
  ./build.sh
  ```
- **Run Automated Unit & Integration Tests (77 tests):**
  ```powershell
  .\tests\run_tests.ps1
  ```

---

## Disclaimer

This project is provided strictly for **personal, educational, and homebrew use** on hardware you own. It was developed and tested end-to-end by **Gemini Antigravity** and is provided "as is", without warranty of any kind.
