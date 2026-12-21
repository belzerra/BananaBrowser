## BananaBrowser v0.0.6

A major rendering & compatibility update built for both the **RG DS** and **RG DS+**, plus screen swapping and important bug fixes!

### 🚀 Performance & Compatibility
- **Native Dual-Screen Rendering (`DUAL-KMSDRM`)**: moved to a native dual-display architecture, making UI navigation much lighter and smoother.
- **Hardware GPU + Automatic Fallback**: web content runs on the Mali-G52 GPU via DMA-BUF (`Panfrost`) for smooth YouTube playback, with an automatic multi-threaded software fallback (SHM) if EGL fails to initialize.
- **Lower UI Memory Usage**: reduced UI RAM footprint for better stability on 1 GB devices.

### ✨ New Features
- **Swap Screens (`L1 + R1`)**: press `L1 + R1` together to swap the top and bottom screens. When swapped, the web page moves to the bottom touchscreen with direct touch support, while the UI stays on the top screen and remains controllable with the buttons.

### 🐛 Fixes & Improvements
- **Fixed YouTube infinite refresh loop** with an improved 90-second crash-loop guard.
- **Better diagnostic logging**: `banana_browser.log` now always keeps the boot header (hardware, DRM modes, CPU/GPU governors) along with the latest runtime events.

*(Feedback from RG DS+ (1 GB) users is especially welcome for this release — feel free to DM me with your log or any issues!)*
