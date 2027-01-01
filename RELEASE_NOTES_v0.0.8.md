## BananaBrowser v0.0.8

Stability and crash-recovery update focused on **RG DS+ (1 GB)** and DMA-BUF lifecycle hardening.

### 🐛 Fixes & Stability
- **RG DS+ startup fix (`SIGABRT`)**: removed phantom right-stick axis polling and added a single per-tab lifecycle gatekeeper (`READY_FIRST_FRAME`) so input events are never sent to WPEWebKit before the first frame is ready.
- **RG DS+ domain-switch fix (`SIGSEGV` / Issue #1)**: added `uint64_t` generation tracking to DMA-BUF pool entries and drained active buffers before `WPEWebProcess` recycling so stale Wayland resources are never released after a process reset.
- **Smarter 1 GB RAM management**: in the 1 GB profile, `WPEWebProcess` now recycles only under actual memory pressure (`MemAvailable < 200 MB` or `WPEWebProcess RSS > 260 MB`) instead of every domain change.

### 🛡️ Crash Recovery
- **Local Tab Error Screen**: if a web tab crashes repeatedly, BananaBrowser now displays an in-tab recovery card (tap, press `A`, or tap `↻` to reload) without closing the browser.
- **EGL/DMA-BUF Circuit Breaker & `--safe-mode`**: automatically detects initialization crashes via `/tmp/banana_state.lock` and adds a launcher watchdog that retries once in `--safe-mode` (SHM rendering, no startup overlays, no process recycle) if an early crash occurs within 10 seconds.

*(Feedback from RG DS and RG DS+ users is always welcome — feel free to open an issue or DM me with your `banana_browser.log`.)*
