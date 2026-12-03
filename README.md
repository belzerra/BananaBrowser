# 🍌 BananaBrowser

Native dual-screen web browser built for **BananaOS** on the **Anbernic RG DS** (and scalable to **RG DS+**).

- **Top Screen:** Hardware-accelerated web rendering (WPE WebKit) with smooth touch scrolling and fullscreen video support.
- **Bottom Screen:** Touch-friendly control deck with Liquid Glass UI, URL bar, tabs with favicons, keyboard, Library (Bookmarks, History, Downloads), Cinema Mode, and Settings.

## ✨ Highlights
- **Modern Web Support:** Works with YouTube, Discord, Telegram Web, RetroAchievements, and modern web apps.
- **Custom Start Page:** Greeting, integrated search bar, profile avatar, and quick bookmark cards.
- **Media & Comfort:** Built-in ad blocker, fullscreen aspect ratios (`Fit`, `14:9`, `Crop`, `Stretch`), Cinema Mode (turns off the bottom screen), and configurable bottom screen auto-off.
- **Optimized for Handhelds:** Tuned for low RAM usage and smooth performance on 3 GB RG DS (plus a 1 GB mode for RG DS+).
- **Customizable & Persistent:** Saves logins, sessions, bookmarks, and history; includes 3 themes, 8 accent colors, and **Português (BR) / English** UI.

## 🎮 Controls (Anbernic RG DS)
| Button | Action |
| :--- | :--- |
| **Y** | Play / Pause video |
| **X** | Toggle Fullscreen |
| **B** | Exit Fullscreen / Go Back |
| **◀ / ▶** | Seek video −10s / +10s |
| **▲ / ▼** | Scroll page up / down |
| **L1 / R1** | Switch open tabs |
| **L2** | Toggle Cinema Mode (bottom screen off) |
| **R2** | Cycle fullscreen aspect ratio |
| **SELECT** | Save session & exit |

## 📦 Installation
1. Download the latest `BananaBrowser-x.x.x-RGDS.zip` from [Releases](https://github.com/belzerra/BananaBrowser/releases).
2. Extract it directly into `/roms/ports/` on your BananaOS SD card so you have `/roms/ports/BananaBrowser.sh` and `/roms/ports/BananaBrowser/`.
3. Launch **BananaBrowser** from the **Ports** menu.

*(Updating: overwrite `/roms/ports/BananaBrowser/` while keeping your `userdata/` folder to preserve logins, bookmarks, and settings.)*
