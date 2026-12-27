## BananaBrowser v0.0.7

A major performance, stability, and quality-of-life overhaul for both the **RG DS** and **RG DS+**!

### 🚀 Performance & Thermals
- **True Zero-Copy GPU Rendering (`DMA-BUF Pool`)**: unlocked native Mali-G52 zero-copy frame sharing with hardware-tiled GPU buffers, dramatically improving scrolling fluidity and video playback.
- **Dynamic CPU & GPU Power Control**: in `Auto` mode, CPU and GPU clocks now scale down on static pages to keep the handheld cooler and save battery, then boost instantly on touch, scroll, page load, or video playback.
- **Smoother 60 Hz Scrolling & Less SD Wear**: time-paced kinetic scrolling, eliminated redundant top-screen buffer swaps, debounced session/history SD writes, and disabled heavy `/proc/smaps_rollup` polling when the performance monitor is off.

### ✨ New Features
- **JavaScript Toggle (Global & Per-Bookmark)**: enable or disable JavaScript globally in *Settings → Browsing*, or individually per bookmark (`JS ON` / `JS OFF`) in *Library → Bookmarks*.
- **Power Profile (`Auto` / `Max Perf` / `Power Save`)**: new option in *Settings → Debug* to control CPU/GPU scaling.
- **What's New Screen**: automatically displays a clean summary of new features, improvements, and fixes once after each update (also available anytime in *Settings → About*).

### 🐛 Fixes & Improvements
- **RG DS+ (1 GB) cross-domain stability improvement (Issue #1)**: replaced mid-frame WebView teardown on domain switch with safe in-place `WPEWebProcess` recycling (pending verification on RG DS+ hardware).
- **Fixed crash when closing tabs** in DMA-BUF zero-copy mode.
- **Fixed Telegram Web scroll lock** after opening videos and improved `B` button handling for media overlays.
- **Fixed `L2` screen-off with swapped screens (`L1 + R1`)**: `L2` now always turns off the screen showing the keyboard/UI rather than the web page.
- **Crash diagnostic backtraces**: added automatic crash stack-trace logging to `banana_browser.log` to help diagnose any rare issues.

*(Feedback from RG DS and RG DS+ (1 GB) users is always welcome — feel free to open an issue or DM me with your `banana_browser.log`!)*
