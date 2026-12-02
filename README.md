# 🍌 BananaBrowser

Native dual-screen web browser built specifically for **BananaOS (BananaLinux)** on the **Anbernic RG DS** (and dynamically scalable to **RG DS+**).

- **Top Screen:** Full-screen web rendering powered by **WPE WebKit 2.48.3** (`WPEBackend-fdo 1.16.0`) with hardware **Mali-G52 (Panfrost) EGL/DMA-BUF zero-copy** acceleration and kinetic smartphone-style touch scrolling.
- **Bottom Screen:** Touch-friendly **Dear ImGui** control deck inspired by Zen Browser — featuring Liquid Glass / Flat themes, URL bar with embedded loading glow, multi-tab bar with favicons, compact QWERTY/symbols/accents keyboard, Library (Bookmarks, History, Downloads), Cinema Mode, and Zen-style categorized Settings.

---

## ✨ Features

- **Modern Web Engine:** Self-contained **WPE WebKit 2.48.3** (Debian Trixie / GLIBC 2.41) + Mesa 25 Panfrost + GStreamer 1.26 — supports YouTube, Discord, Telegram Web, RetroAchievements, and modern web apps.
- **Dual-Screen Native Architecture:**
  - Automatically adapts to BananaOS `SDL_BANANA_PANELS` dual-panel resolution (`640×480 × 2` on RG DS, auto-scales on RG DS+).
  - Direct Linux `evdev` touchscreen driver with permanent RG DS DTB I2C mapping (`fe5c0000` top / `fe5e0000` bottom).
- **Zen-Inspired UI & Custom Start Page:**
  - **Custom New Tab Start Page:** Dot-grid theme-aware dashboard on the top screen with time-of-day greeting, user profile avatar (auto-synced from logged-in Google/YouTube/Gmail or custom `userdata/avatar.png`), live-synced search bar with embedded loading animation and smooth background-load page handoff, and colorful Liquid Glass / Flat bookmark cards (can be toggled off in Settings → Browsing).
  - **3 Themes:** Zen Dark (deep charcoal), Pure Black, and Light.
  - **8 Accent Colors:** Banana, Blue, Cyan, Green, Purple, Pink, Orange, Red.
  - **Liquid Glass / Flat** button style toggle.
  - Finger drag-to-scroll with kinetic inertia on all bottom-screen lists and tabs.
  - Permanent status pill with drawn vector battery icon (with charging indicator) + clock.
- **Video & Performance Optimizations:**
  - **YouTube Max Quality Cap (H.264 30fps):** Default 480p (or 360p / Auto) to keep RK3568 CPU usage low.
  - **Fullscreen Aspect Ratios:** Original (Fit), Zoom 14:9, Fill (Crop), and Stretch — switchable live with **`R2`**.
  - **Cinema Mode (`☾` / `L2`):** Turns off bottom screen backlight and skips bottom UI rendering during videos.
  - **Native WebKit AdBlock:** Network-level content blocker + cosmetic filters + YouTube ad skipper.
  - **Lite Mode & 4K Image Limiter:** Optional CSS effect reduction and ≤ 800px image optimization.
  - **Background Tab Hibernation & Adaptive RAM Limits:** Keeps memory usage smooth on both 3 GB RG DS and 1 GB RG DS+.
- **Persistence:** SQLite persistent cookies (keeps logins), session restore, bookmarks, history, cached favicons, and downloads to `/data/Downloads/`.
- **Bilingual UI:** Português (BR) & English.

---

## 🎮 Controls (Anbernic RG DS)

| Button | Action |
| :--- | :--- |
| **`Y`** | Play / Pause video |
| **`X`** | Toggle Fullscreen |
| **`B`** | Exit Fullscreen / Go Back |
| **`◀ / ▶`** | Seek video −10s / +10s |
| **`▲ / ▼`** | Scroll page up / down |
| **`L1 / R1`** | Switch between open tabs |
| **`L2`** | Toggle Cinema Mode (bottom screen off) |
| **`R2`** | Cycle fullscreen video aspect ratio (`Fit → 14:9 → Crop → Stretch`) |
| **`SELECT`** | Save session & exit browser |

---

## 📦 Installation on BananaOS (RG DS)

1. Download the latest **`BananaBrowser-x.x.x-RGDS.zip`** from [**Releases**](https://github.com/belzerra/BananaBrowser/releases).
2. Plug your BananaOS SD card into your PC.
3. Extract the contents directly into `/roms/ports/` so you have:
   - `/roms/ports/BananaBrowser.sh`
   - `/roms/ports/BananaBrowser/` (containing `BananaBrowser`, `launch.sh`, `lib/`, `wpe-exec/`, etc.)
4. Safely eject the SD card and launch **BananaBrowser** from the **Ports** menu in BananaOS.

*(Updating from a previous version: overwrite the files in `/roms/ports/BananaBrowser/` while keeping your `userdata/` folder to preserve all logins, bookmarks, and settings.)*

---

## 🛠️ Building from Source (Docker ARM64)

BananaBrowser is built in a Debian Trixie ARM64 container matching BananaOS's `glibc 2.41`:

```bash
# 1. Build the ARM64 builder image (cached after first run)
docker build --platform linux/arm64 -t banana-browser-trixie .

# 2. Compile & bundle the self-contained runtime into dist/BananaBrowser/
docker run --rm --platform linux/arm64 \
  -v "$PWD:/work" \
  -v "$PWD/dist/BananaBrowser:/out" \
  -w /work banana-browser-trixie \
  bash -c 'cmake -B build-arm64 -DCMAKE_BUILD_TYPE=Release && cmake --build build-arm64 -j$(nproc) && sh /work/package.sh'

# 3. Validate in a clean isolated debian:trixie-slim container
docker run --rm --platform linux/arm64 \
  -v "$PWD/dist/BananaBrowser:/data/roms/ports/BananaBrowser" \
  -v "$PWD/selftest.sh:/selftest.sh:ro" \
  debian:trixie-slim bash /selftest.sh
```

---

## 📄 License

MIT License — see [LICENSE](LICENSE).
