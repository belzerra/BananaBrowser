# 🍌 BananaBrowser

Native dual-screen web browser built for **BananaOS** on the **Anbernic RG DS** and **RG DS+**.

- **Top Screen:** Hardware-accelerated zero-copy web rendering (WPE WebKit + Mali-G52 Panfrost via native DMA-BUF Pool, with automatic SHM fallback) with smooth 60 Hz kinetic touch scrolling, fullscreen video, ALSA audio, and microphone permission support (`getUserMedia`).
- **Bottom Screen:** Native dual-screen (`DUAL-KMSDRM`) touch & gamepad interface featuring a compact URL bar, tabs with favicons, Bookmarks / History / Downloads, live performance monitor (optional, in Debug), on-screen keyboard, and dual-screen Settings.

## 📸 Screenshots

| Start Page & Keyboard | Trackpad & Scroll Strip | Library (Bookmarks) |
| :---: | :---: | :---: |
| ![Start Page & Keyboard](docs/screenshots/01-start-and-keyboard.png) | ![Trackpad & Scroll Strip](docs/screenshots/03-trackpad.png) | ![Library Bookmarks](docs/screenshots/04-library-bookmarks.png) |
| Custom 3×3 bookmark grid, search bar, tabs, and embedded keyboard | Virtual cursor, drag trackpad, touch scroll strip, zoom, and quick click | Per-bookmark `JS ON/OFF`, `AUTO/MOB/PC`, and Reading Mode toggles |

| Language Setup (6 Languages) | Dual-Screen Settings | What's New Screen |
| :---: | :---: | :---: |
| ![Language Setup](docs/screenshots/02-language-select.png) | ![Dual-Screen Settings](docs/screenshots/05-settings-grid.png) | ![What's New](docs/screenshots/06-whats-new.png) |
| Guided first-run setup supporting PT-BR, EN, ES, RU, FR, and DE | Rounded category cards paired with live contextual descriptions on top | Automatic changelog summary displayed once after each update |

## ✨ Highlights

- **Modern Web Support:** Works with YouTube, Discord, Telegram Web, RetroAchievements, and modern web apps.
- **Dual-Screen UI & Themes:** Rounded interface with switches, 3 themes, 8 accent colors, adaptive page tinting, and **6 languages** (Português BR, English, Español, Русский, Français, Deutsch).
- **Custom Start Page & Welcome Guide:** Guided first-run setup plus a 3×3 bookmark grid navigable with D-Pad or left stick.
- **Media & Comfort:** Built-in ad blocker, global and per-bookmark **JavaScript toggle (`JS ON / OFF`)**, Reading Mode (also available per bookmark), fullscreen aspect ratios (`Fit`, `14:9`, `Crop`, `Stretch`), dynamic CPU/GPU power profiles (`Auto`, `Max Perf`, `Power Save`), screen-off mode (`L2`, automatically following the keyboard screen when swapped), and configurable auto-off.
- **What's New Screen:** Automatic per-release changelog screen highlighting new features, performance improvements, and fixes after each update.
- **Optimized for RG DS & RG DS+:** Automatic memory profile detection (`3GB-RGDS` vs. `1GB-RGDS+`) with strict cache limits and aggressive tab hibernation to keep RAM healthy on 1 GB devices.
- **Persistent User Data:** Saves logins, open tabs/sessions, bookmarks, history, and settings locally in `userdata/`.

## 🎮 Controls (Anbernic RG DS / RG DS+)

| Button | Action |
| :--- | :--- |
| **Left Stick** | Move virtual cursor (top screen) |
| **A / L3** | Click at cursor / Confirm |
| **B** | Exit Fullscreen / Go Back |
| **X** | Toggle Fullscreen (or `Shift` while typing URL) |
| **Y** | Play / Pause video (or `Space` while typing URL) |
| **◀ / ▶** | Seek video −10s / +10s (or adjust values in menus) |
| **▲ / ▼** | Scroll page up / down (or navigate menus) |
| **L1 / R1** | Switch open tabs |
| **L1 + R1** | Swap screens (Web on bottom with direct touch / UI on top with buttons) |
| **L2** | Turn off keyboard/UI screen (works both normal and swapped) |
| **R2** | Cycle fullscreen aspect ratio |
| **START** | Open / close Settings |
| **SELECT** | Save session & exit |

## 📦 Installation

1. Download the latest `BananaBrowser-x.x.x-RGDS.zip` from [Releases](https://github.com/belzerra/BananaBrowser/releases).
2. Extract it directly into `/data/roms/ports/` on your BananaOS SD card so you have `/data/roms/ports/BananaBrowser.sh` and `/data/roms/ports/BananaBrowser/`.
3. Launch **BananaBrowser** from the **Ports** menu.

*(Updating: overwrite `/data/roms/ports/BananaBrowser/` and `/data/roms/ports/BananaBrowser.sh` while keeping your `userdata/` folder to preserve logins, bookmarks, and settings.)*
