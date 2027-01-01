# 🍌 BananaBrowser

Native dual-screen web browser built for **BananaOS** on the **Anbernic RG DS** and **RG DS+**.

- **Top Screen:** Hardware-accelerated zero-copy web rendering (WPE WebKit + Mali-G52 Panfrost via native DMA-BUF Pool, with automatic SHM fallback) with smooth 60 Hz kinetic touch scrolling, fullscreen video, ALSA audio, and microphone permission support (`getUserMedia`).
- **Bottom Screen:** Native dual-screen (`DUAL-KMSDRM`) touch & gamepad interface featuring a compact URL bar, tabs with favicons, Bookmarks / History / Downloads, live performance monitor (optional, in Debug), on-screen keyboard, and dual-screen Settings.

## ⌨️ Start Page, Keyboard & Trackpad

Switch seamlessly between the embedded keyboard and the drag trackpad with a dedicated touch scroll strip, quick zoom (`− / +`), virtual cursor, and one-tap click button — alongside full physical button support.

| Start Page & Keyboard | Trackpad & Scroll Strip |
| :---: | :---: |
| <img src="https://raw.githubusercontent.com/belzerra/BananaBrowser/main/docs/screenshots/01-start-and-keyboard.png" width="320" alt="Start Page and Embedded Keyboard"> | <img src="https://raw.githubusercontent.com/belzerra/BananaBrowser/main/docs/screenshots/03-trackpad.png" width="320" alt="Trackpad and Touch Scroll Strip"> |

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

## ⭐ Smart Bookmarks & Library

Manage **Bookmarks**, **History**, and **Downloads** in one place. Each bookmark can independently toggle **JavaScript (`JS ON / OFF`)**, force **Mobile / Desktop / Auto** mode, and enable **Reading Mode** automatically.

<p align="center">
  <img src="https://raw.githubusercontent.com/belzerra/BananaBrowser/main/docs/screenshots/04-library-bookmarks.png" width="380" alt="Library Bookmarks">
</p>

## ⚙️ Dual-Screen Settings & Themes

Browse rounded category cards on the bottom screen while live contextual descriptions appear on the top screen. Customize themes, 8 accent colors, adaptive page tinting, built-in ad blocker, dynamic CPU/GPU power profiles (`Auto`, `Max Perf`, `Power Save`), screen-off timeout, and Debug options.

<p align="center">
  <img src="https://raw.githubusercontent.com/belzerra/BananaBrowser/main/docs/screenshots/05-settings-grid.png" width="380" alt="Dual-Screen Settings">
</p>

## 🌍 First-Run Setup & Updates

A guided first-run setup supports **Português (BR)**, **English**, **Español**, **Русский** (with Cyrillic keyboard), **Français**, and **Deutsch**. Every release also displays a concise **What's New** summary once after updating, paired with automatic `3GB-RGDS` / `1GB-RGDS+` memory profiles, in-tab crash recovery, and `--safe-mode` watchdog.

| Language Setup (6 Languages) | What's New Screen |
| :---: | :---: |
| <img src="https://raw.githubusercontent.com/belzerra/BananaBrowser/main/docs/screenshots/02-language-select.png" width="320" alt="Language Selection"> | <img src="https://raw.githubusercontent.com/belzerra/BananaBrowser/main/docs/screenshots/06-whats-new.png" width="320" alt="What's New Screen"> |

## 📦 Installation

1. Download the latest `BananaBrowser-x.x.x-RGDS.zip` from [Releases](https://github.com/belzerra/BananaBrowser/releases).
2. Extract it directly into `/data/roms/ports/` on your BananaOS SD card so you have `/data/roms/ports/BananaBrowser.sh` and `/data/roms/ports/BananaBrowser/`.
3. Launch **BananaBrowser** from the **Ports** menu.

*(Updating: overwrite `/data/roms/ports/BananaBrowser/` and `/data/roms/ports/BananaBrowser.sh` while keeping your `userdata/` folder to preserve logins, bookmarks, and settings.)*
