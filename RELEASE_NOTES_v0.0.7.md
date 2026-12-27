## BananaBrowser v0.0.7

Performance, stability, and usability update for **RG DS** and **RG DS+**.

### 🚀 Performance & Thermals
- **Zero-Copy GPU Rendering (`DMA-BUF Pool`)**: added native Mali-G52 zero-copy frame sharing with hardware-tiled buffers for smoother scrolling and video playback.
- **Dynamic CPU & GPU Scaling**: in `Auto` mode, clocks scale down on idle pages to reduce heat and battery drain, ramping up automatically on touch, scroll, page load, or video playback.
- **Smoother Scrolling & Reduced SD I/O**: 60 Hz time-paced kinetic scrolling, fewer redundant buffer swaps, and debounced session/history writes.

### ✨ New Features
- **JavaScript Toggle**: enable or disable JavaScript globally in *Settings → Browsing* or per bookmark (`JS ON` / `JS OFF`) in *Library → Bookmarks*.
- **Power Profile**: choose between `Auto`, `Max Perf`, and `Power Save` in *Settings → Debug*.
- **What's New Screen**: displays a summary of changes once after each update (also available in *Settings → About*).

### 🐛 Fixes & Improvements
- **RG DS+ (1 GB) cross-domain stability (Issue #1)**: replaced mid-frame WebView teardown on domain switch with in-place `WPEWebProcess` recycling (pending verification on RG DS+).
- **Fixed crash when closing tabs** in DMA-BUF mode.
- **Fixed Telegram Web scroll lock** after opening videos and improved `B` button handling for media overlays.
- **Fixed `L2` screen-off when swapped (`L1 + R1`)**: `L2` now always turns off the screen showing the keyboard/UI.
- **Crash backtraces**: added automatic crash stack traces to `banana_browser.log`.

*(Feedback from RG DS and RG DS+ users is always welcome — feel free to open an issue or DM me with your `banana_browser.log`.)*
