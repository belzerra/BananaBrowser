# 🍌 BananaBrowser

Native dual-screen web browser built for **BananaOS** on the **Anbernic RG DS** (with a low-RAM mode for the **RG DS+**).

- **Top Screen:** Hardware-accelerated web rendering (WPE WebKit) with smooth touch scrolling, fullscreen video, ALSA audio, and microphone permission support (`getUserMedia`).
- **Bottom Screen:** Native **BananaOS-styled** touch & gamepad interface using the system `PixelifySans` font, featuring a compact URL bar, tabs with favicons, direct Bookmarks / History / Downloads buttons, live performance monitor (CPU, GPU, RAM in MB, SD), on-screen keyboard, and Settings.

## ✨ Highlights

- **Modern Web Support:** Works with YouTube, Discord, Telegram Web, RetroAchievements, and modern web apps.
- **Native BananaOS Look & Feel:** Tactile beveled buttons, matching system typography (`PixelifySans`), 3 themes, 8 accent colors, and **Português (BR) / English** UI.
- **Custom Start Page:** Greeting, integrated search bar, profile avatar, and quick bookmark cards.
- **Media & Comfort:** Built-in ad blocker, audio playback and microphone input support, fullscreen aspect ratios (`Fit`, `14:9`, `Crop`, `Stretch`), Cinema Mode (turns off the bottom screen), and configurable bottom screen auto-off.
- **Optimized for Handhelds:** Dynamic CPU/GPU scaling for better battery life on the 3 GB RG DS, plus a dedicated **1 GB Low-RAM Mode** in **Settings > General** (ZRAM support, stricter memory limits, media preload limiting, and aggressive cache/tab hibernation) to help prevent crashes on the **RG DS+**.
- **Persistent User Data:** Saves logins, open tabs/sessions, bookmarks, history, and settings locally in `userdata/`.

## 🎮 Controls (Anbernic RG DS)

| Button | Action |
| :--- | :--- |
| **A** | Confirm / Change option (in menus) |
| **B** | Exit Fullscreen / Go Back (or return to Page while typing URL) |
| **X** | Toggle Fullscreen (or `Shift` while typing URL) |
| **Y** | Play / Pause video (or `Space` while typing URL) |
| **◀ / ▶** | Seek video −10s / +10s (or adjust values in menus) |
| **▲ / ▼** | Scroll page up / down (or navigate menus) |
| **L1 / R1** | Switch open tabs |
| **L2** | Toggle Cinema Mode (bottom screen off / on) |
| **R2** | Cycle fullscreen aspect ratio |
| **START** | Open / close Settings |
| **SELECT** | Save session & exit |

## 📦 Installation

1. Download the latest `BananaBrowser-x.x.x-RGDS.zip` from [Releases](https://github.com/belzerra/BananaBrowser/releases).
2. Extract it directly into `/roms/ports/` on your BananaOS SD card so you have `/roms/ports/BananaBrowser.sh` and `/roms/ports/BananaBrowser/`.
3. Launch **BananaBrowser** from the **Ports** menu.

*(Updating: overwrite `/roms/ports/BananaBrowser/` and `/roms/ports/BananaBrowser.sh` while keeping your `userdata/` folder to preserve logins, bookmarks, and settings.)*
