#!/bin/sh
DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$DIR"

# Keep CPU on dynamic scaling (avoid overheating/battery drain); BananaBrowser boosts CPU briefly only during page loads & touch!
GPU_DEV="$(ls -d /sys/class/devfreq/*gpu* 2>/dev/null | head -1)"
SAVED_GPU="$(cat "$GPU_DEV/governor" 2>/dev/null)"
CPU_GOV_FILE=""
for p in /sys/devices/system/cpu/cpufreq/policy0/scaling_governor /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor; do
  [ -w "$p" ] && CPU_GOV_FILE="$p" && break
done
SAVED_CPU="$( [ -n "$CPU_GOV_FILE" ] && cat "$CPU_GOV_FILE" 2>/dev/null )"

LIVE_DATA="/tmp/banana-live-data"
CACHE_MNT="/tmp/banana-browser-cache"
MOUNTED_CACHE_IMG=0
SYNC_PID=""
CLEANED_UP=0
CREATED_ZRAM=0

sync_live_data() {
  [ "$1" = "--headless-test" ] && return
  [ -n "$BANANA_LIVE_DATA_DIR" ] || return
  [ -d "$LIVE_DATA" ] || return
  mkdir -p "$DIR/userdata" 2>/dev/null
  if [ -f "$LIVE_DATA/.cleared" ]; then
    rm -f "$DIR/userdata"/cookies.sqlite* "$DIR/userdata/webcache.tar" "$LIVE_DATA/.cleared" 2>/dev/null
    rm -rf "$DIR/userdata/webdata" "$XDG_CACHE_HOME/webcache"/* 2>/dev/null
    return
  fi
  for cf in "$LIVE_DATA"/cookies.sqlite*; do
    [ -e "$cf" ] && cp -f "$cf" "$DIR/userdata/" 2>/dev/null
  done
  if [ "${LOW_RAM:-0}" != "1" ] && [ -d "$LIVE_DATA/webdata" ]; then
    mkdir -p "$DIR/userdata/webdata" 2>/dev/null
    cp -rf "$LIVE_DATA/webdata/." "$DIR/userdata/webdata/" 2>/dev/null
  fi
}

restore_power() {
  [ "$CLEANED_UP" = "1" ] && return
  CLEANED_UP=1
  if [ -n "$SYNC_PID" ]; then
    kill "$SYNC_PID" 2>/dev/null
    wait "$SYNC_PID" 2>/dev/null
  fi
  SKIP_CACHE_SAVE=0
  [ -f "$LIVE_DATA/.cleared" ] && SKIP_CACHE_SAVE=1
  sync_live_data "$MODE_ARG"
  if [ "$MOUNTED_CACHE_IMG" = "1" ]; then
    if [ "$SKIP_CACHE_SAVE" = "1" ]; then
      rm -rf "$CACHE_MNT/webcache"/* 2>/dev/null
    fi
    sync
    umount "$CACHE_MNT" 2>/dev/null || umount -l "$CACHE_MNT" 2>/dev/null
  elif [ "${LOW_RAM:-0}" = "0" ] && [ "$SKIP_CACHE_SAVE" = "0" ] && [ "$MODE_ARG" != "--headless-test" ] && [ -d "$XDG_CACHE_HOME/webcache" ]; then
    CACHE_KB=$(du -sk "$XDG_CACHE_HOME/webcache" 2>/dev/null | awk '{print $1}')
    if [ "${CACHE_KB:-0}" -gt 98304 ]; then
      # Prune HTTP blob cache if > 96 MB so CacheStorage (ServiceWorkers) always fits and stays in sync!
      rm -rf "$XDG_CACHE_HOME/webcache/WebKitCache" 2>/dev/null
      CACHE_KB=$(du -sk "$XDG_CACHE_HOME/webcache" 2>/dev/null | awk '{print $1}')
    fi
    if [ "${CACHE_KB:-0}" -gt 0 ] && [ "${CACHE_KB:-0}" -le 131072 ]; then
      tar -cf "$DIR/userdata/webcache.tar.tmp" -C "$XDG_CACHE_HOME/webcache" . 2>/dev/null \
        && mv -f "$DIR/userdata/webcache.tar.tmp" "$DIR/userdata/webcache.tar" 2>/dev/null \
        || rm -f "$DIR/userdata/webcache.tar.tmp" 2>/dev/null
    fi
  fi
  [ -n "$GPU_DEV" ] && [ -n "$SAVED_GPU" ] && echo "$SAVED_GPU" > "$GPU_DEV/governor" 2>/dev/null
  [ -n "$CPU_GOV_FILE" ] && [ -n "$SAVED_CPU" ] && echo "$SAVED_CPU" > "$CPU_GOV_FILE" 2>/dev/null
  if [ "$CREATED_ZRAM" = "1" ]; then
    swapoff /dev/zram0 2>/dev/null
    echo 1 > /sys/block/zram0/reset 2>/dev/null
  fi
  echo 0 > /sys/class/backlight/backlight0/bl_power 2>/dev/null
  if [ -f /tmp/banana_browser.log ] && [ "$LOG_FILE" = "/tmp/banana_browser.log" ]; then
    TOTAL_LINES=$(wc -l < /tmp/banana_browser.log 2>/dev/null || echo 0)
    if [ "${TOTAL_LINES:-0}" -gt 400 ]; then
      {
        head -n 40 /tmp/banana_browser.log
        echo "... [truncated middle of log] ..."
        tail -n 360 /tmp/banana_browser.log
      } > "$DIR/banana_browser.log" 2>/dev/null
    else
      cat /tmp/banana_browser.log > "$DIR/banana_browser.log" 2>/dev/null
    fi
    {
      echo "=== DMESG OOM/WPE ==="
      dmesg 2>/dev/null | grep -iE "oom|killed|banana|wpe" | tail -n 10
    } >> "$DIR/banana_browser.log" 2>/dev/null
  fi
}
MODE_ARG="$1"
trap restore_power EXIT INT TERM
# Keep GPU on dynamic BananaOS governor (avoids battery drain, heat, and stuck 100% GPU clock)

if [ "$1" = "--headless-test" ]; then
  LOG_FILE="$DIR/banana_browser.log"
else
  LOG_FILE="/tmp/banana_browser.log"
fi

{
  echo "=== BACKLIGHT & HW ==="
  echo "DRI: $(ls /dev/dri 2>/dev/null | tr '\n' ' ')"
  echo "GPU_GOV: ${SAVED_GPU:-none} | CPU_GOV: ${SAVED_CPU:-none}"
  for conn in /sys/class/drm/card*-*; do
    [ -e "$conn/status" ] || continue
    st=$(cat "$conn/status" 2>/dev/null)
    md=$(head -n 1 "$conn/modes" 2>/dev/null)
    echo "DRM: $(basename "$conn")=$st mode=${md:-none}"
  done
  echo "V4L2: $(ls /dev/video* 2>/dev/null | tr '\n' ' ')"
  echo "MPP: $(ls /dev/mpp* /dev/rga* /dev/media* 2>/dev/null | tr '\n' ' ')"
  echo "ZRAM: $(cat /proc/swaps 2>/dev/null | tail -n +2 | tr '\n' '; ')"
  echo "GLIBC: $(ldd --version 2>&1 | head -1)"
  # If launched from the Ports shelf (run-port's one_panel_dark), wake the bottom panel backlight as Banana Player does
  if [ -f /run/banana/panel-off ]; then
    BL=$(cat /run/banana/panel-off 2>/dev/null)
    rm -f /run/banana/panel-off 2>/dev/null
    case "$BL" in /sys/class/backlight/*) [ -w "$BL/bl_power" ] && echo 0 > "$BL/bl_power" ;; esac
  fi
  for b in /sys/class/backlight/*; do
    [ -d "$b" ] || continue
    echo 0 > "$b/bl_power" 2>/dev/null
    cur=$(cat "$b/brightness" 2>/dev/null)
    if [ "$cur" = "0" ]; then
      max=$(cat "$b/max_brightness" 2>/dev/null)
      echo $(( ${max:-255} / 2 )) > "$b/brightness" 2>/dev/null
    fi
  done
  for f in /sys/class/graphics/fb*/blank; do
    [ -e "$f" ] || continue
    echo 0 > "$f" 2>/dev/null
  done
} > "$LOG_FILE" 2>&1

# Auto-detect memory profile strictly from /proc/meminfo (< 1536 MB -> 1 GB RG DS+, >= 1536 MB -> 3 GB RG DS)
# Also honor Debug 'Simulate 1 GB Profile' (dbg_force_1gb=1) from settings.ini so test runs match 1 GB cache/env!
LOW_RAM=0
MEM_KB=$(awk '/^MemTotal:/ {print $2; exit}' /proc/meminfo 2>/dev/null)
if [ -n "$MEM_KB" ] && [ "$MEM_KB" -lt 1572864 ]; then
  LOW_RAM=1
elif grep -q '^dbg_force_1gb=1$' "$DIR/userdata/settings.ini" 2>/dev/null; then
  LOW_RAM=1
fi

# Preserve BananaOS PulseAudio / PipeWire socket BEFORE overriding XDG_RUNTIME_DIR
ORIG_XDG_RUNTIME_DIR="$XDG_RUNTIME_DIR"
if [ -z "$PULSE_SERVER" ]; then
  for psock in \
    "$ORIG_XDG_RUNTIME_DIR/pulse/native" \
    "/run/user/$(id -u)/pulse/native" \
    /run/user/0/pulse/native \
    /run/user/1000/pulse/native \
    /run/pulse/native \
    /tmp/pulse-*/native; do
    if [ -S "$psock" ]; then
      export PULSE_SERVER="unix:$psock"
      break
    fi
  done
fi
if [ -z "$PIPEWIRE_RUNTIME_DIR" ]; then
  for pwdir in "$ORIG_XDG_RUNTIME_DIR" "/run/user/$(id -u)" /run/user/0 /run/user/1000; do
    if [ -n "$pwdir" ] && [ -S "$pwdir/pipewire-0" ]; then
      export PIPEWIRE_RUNTIME_DIR="$pwdir"
      break
    fi
  done
fi
PCM_INFO="$(tr '\n' '; ' < /proc/asound/pcm 2>/dev/null)"
ASOUND_INFO="$(tr '\n' ' ' < /etc/asound.conf 2>/dev/null | head -c 160)"
echo "AUDIO: PULSE_SERVER=${PULSE_SERVER:-none} PIPEWIRE=${PIPEWIRE_RUNTIME_DIR:-none} PCM=${PCM_INFO:-none} ASOUND=${ASOUND_INFO:-none}" >> "$LOG_FILE"

# On ALSA-only speaker/headphone jack setups (no PulseAudio & no active BlueALSA override),
# write ~/.asoundrc in an isolated $HOME (/tmp/banana-home) because /usr/share/alsa/alsa.conf @hooks loads /etc/asound.conf
# AFTER $ALSA_CONFIG_PATH, whereas ~/.asoundrc is loaded LAST and cleanly overrides exclusive hw:0 with shared dmix!
unset ALSA_CONFIG_PATH
if [ -z "$PULSE_SERVER" ] && ! grep -q 'bluealsa' /etc/asound.conf 2>/dev/null; then
  export HOME="/tmp/banana-home"
  mkdir -p "$HOME"
  cat > "$HOME/.asoundrc" << 'EOF'
pcm.banana_dmix {
  type dmix
  ipc_key 41234
  ipc_perm 0666
  slave {
    pcm "hw:0,0"
    format S16_LE
    channels 2
    rate 48000
  }
}
pcm.banana_dsnoop {
  type dsnoop
  ipc_key 41235
  ipc_perm 0666
  slave {
    pcm "hw:0,0"
    format S16_LE
    channels 2
    rate 48000
  }
}
pcm.!default {
  @args [ AES0 AES1 AES2 AES3 ]
  @args.AES0 { type integer default 2 }
  @args.AES1 { type integer default 130 }
  @args.AES2 { type integer default 0 }
  @args.AES3 { type integer default 2 }
  type asym
  playback.pcm {
    type plug
    slave.pcm "banana_dmix"
  }
  capture.pcm {
    type plug
    slave.pcm "banana_dsnoop"
  }
}
EOF
fi

export XDG_RUNTIME_DIR="/tmp/banana-browser-runtime"
export XDG_DATA_HOME="$DIR/userdata"
export XDG_CONFIG_HOME="$DIR/userdata"
# WebKitCache v17 requires POSIX hard links (unsupported on exFAT /data!):
# - Profile 3GB: RAM tmpfs (/tmp/banana-browser-cache) persisted via webcache.tar on exit/boot (preserves hard links, zero SD I/O)
# - Profile 1GB: 64 MB no-journal ext4 loopback image (userdata/webcache.ext4) mounted on /tmp/banana-browser-cache (POSIX hard links + zero RAM cost)
export XDG_CACHE_HOME="$CACHE_MNT"
mkdir -p "$XDG_RUNTIME_DIR" "$CACHE_MNT" "$XDG_DATA_HOME" "$DIR/userdata/mesa_cache"
rm -rf "$DIR/userdata/webcache" "$DIR/userdata/cache" 2>/dev/null
if [ "$LOW_RAM" = "1" ] && [ "$1" != "--headless-test" ]; then
  CACHE_IMG="$DIR/userdata/webcache.ext4"
  if [ ! -f "$CACHE_IMG" ] && command -v mke2fs >/dev/null 2>&1; then
    dd if=/dev/zero of="$CACHE_IMG.tmp" bs=1M count=64 2>/dev/null \
      && mke2fs -t ext4 -O ^has_journal -F -q "$CACHE_IMG.tmp" 2>/dev/null \
      && mv -f "$CACHE_IMG.tmp" "$CACHE_IMG" 2>/dev/null \
      || rm -f "$CACHE_IMG.tmp" 2>/dev/null
  fi
  if [ -f "$CACHE_IMG" ]; then
    umount "$CACHE_MNT" 2>/dev/null || true
    if mount -o loop,noatime,nodiratime "$CACHE_IMG" "$CACHE_MNT" 2>/dev/null; then
      MOUNTED_CACHE_IMG=1
    fi
  fi
fi
mkdir -p "$XDG_CACHE_HOME/webcache"
chmod 700 "$XDG_RUNTIME_DIR"
cp "$DIR/ca-certificates.crt" /tmp/banana-ca.crt 2>/dev/null || true

# Clean up any leftover swapfile from v0.0.2
rm -f "$DIR/userdata/.banana_swapfile" 2>/dev/null

# Try enabling 768 MB ZRAM compressed swap in 1 GB mode ONLY if kernel actually exposes /sys/block/zram0
if [ "$LOW_RAM" = "1" ] && [ "$1" != "--headless-test" ] && [ -w /sys/block/zram0/disksize ]; then
  CUR_SWAP_KB=$(awk 'NR>1 {s+=$3} END {print s+0}' /proc/swaps 2>/dev/null)
  if [ "${CUR_SWAP_KB:-0}" -lt 524288 ] && ! grep -q '^/dev/zram0 ' /proc/swaps 2>/dev/null; then
    echo 1 > /sys/block/zram0/reset 2>/dev/null
    if grep -q 'zstd' /sys/block/zram0/comp_algorithm 2>/dev/null; then
      echo zstd > /sys/block/zram0/comp_algorithm 2>/dev/null
    elif grep -q 'lz4' /sys/block/zram0/comp_algorithm 2>/dev/null; then
      echo lz4 > /sys/block/zram0/comp_algorithm 2>/dev/null
    fi
    echo 805306368 > /sys/block/zram0/disksize 2>/dev/null
    if mkswap /dev/zram0 >/dev/null 2>&1 && swapon -p 100 /dev/zram0 >/dev/null 2>&1; then
      CREATED_ZRAM=1
      echo "[zram] Enabled 768 MB compressed RAM swap on /dev/zram0" >> "$LOG_FILE"
    fi
  fi
fi

# Stage SQLite cookies & webdata in RAM (/tmp tmpfs) + restore webcache.tar in 3GB mode (eliminates exFAT hard-link & fsync stalls!)
if [ "$1" != "--headless-test" ]; then
  if [ "$LOW_RAM" = "0" ] && [ "$MOUNTED_CACHE_IMG" = "0" ]; then
    rm -rf "$XDG_CACHE_HOME/webcache" 2>/dev/null
    mkdir -p "$XDG_CACHE_HOME/webcache"
    if [ -f "$DIR/userdata/webcache.tar" ]; then
      tar -xf "$DIR/userdata/webcache.tar" -C "$XDG_CACHE_HOME/webcache" 2>/dev/null || rm -f "$DIR/userdata/webcache.tar"
    fi
  fi
  rm -rf "$LIVE_DATA" 2>/dev/null
  mkdir -p "$LIVE_DATA"
  for cf in "$DIR/userdata"/cookies.sqlite*; do
    [ -e "$cf" ] && cp -f "$cf" "$LIVE_DATA/" 2>/dev/null
  done
  if [ "$LOW_RAM" != "1" ]; then
    mkdir -p "$LIVE_DATA/webdata"
    if [ -d "$DIR/userdata/webdata" ]; then
      cp -rf "$DIR/userdata/webdata/." "$LIVE_DATA/webdata/" 2>/dev/null
    fi
    # Guard against ServiceWorker <-> CacheStorage desync (e.g., Telegram Web black screen after unclean exit)
    if [ -d "$LIVE_DATA/webdata/serviceworkers" ]; then
      SW_DB="$DIR/userdata/webdata/serviceworkers/ServiceWorkerRegistrations-8.sqlite3"
      if [ ! -d "$XDG_CACHE_HOME/webcache/CacheStorage" ] || \
         ( [ "$MOUNTED_CACHE_IMG" = "0" ] && [ -f "$SW_DB" ] && [ -f "$DIR/userdata/webcache.tar" ] && [ "$SW_DB" -nt "$DIR/userdata/webcache.tar" ] ); then
        rm -rf "$LIVE_DATA/webdata/serviceworkers" "$XDG_CACHE_HOME/webcache/CacheStorage" 2>/dev/null
      fi
    fi
  else
    # Profile 1GB: keep webdata on microSD instead of copying tens of MB into RAM tmpfs!
    if [ -d "$DIR/userdata/webdata/serviceworkers" ] && [ ! -d "$XDG_CACHE_HOME/webcache/CacheStorage" ]; then
      rm -rf "$DIR/userdata/webdata/serviceworkers" 2>/dev/null
    fi
  fi
  export BANANA_LIVE_DATA_DIR="$LIVE_DATA"
  SYNC_SEC=180
  [ "$LOW_RAM" = "1" ] && SYNC_SEC=300
  (
    while sleep "$SYNC_SEC"; do
      sync_live_data
    done
  ) &
  SYNC_PID=$!
fi

unset DBUS_SESSION_BUS_ADDRESS
export DBUS_SESSION_BUS_ADDRESS="unix:path=/dev/null"
export NO_AT_BRIDGE=1
export WPE_BACKEND_LIBRARY="$DIR/lib/libWPEBackend-fdo-1.0.so.1"
export WEBKIT_EXEC_PATH="$DIR/wpe-exec"
export GIO_MODULE_DIR="$DIR/gio-modules"
export GIO_EXTRA_MODULES="$DIR/gio-modules"
export GSETTINGS_SCHEMA_DIR="$DIR/glib-schemas"
export GSETTINGS_BACKEND=memory
export XDG_DATA_DIRS="$DIR/mime:/usr/share"
export XKB_CONFIG_ROOT="$DIR/xkb"
export SSL_CERT_FILE="/tmp/banana-ca.crt"
export FONTCONFIG_FILE="$DIR/fonts.conf"
export GDK_PIXBUF_MODULE_FILE="$DIR/gdk-pixbuf-loaders/loaders.cache"
export GST_PLUGIN_SYSTEM_PATH_1_0="$DIR/gstreamer-1.0"
export GST_PLUGIN_SCANNER="$DIR/gst-plugin-scanner"
export GST_PLUGIN_SCANNER_1_0="$DIR/gst-plugin-scanner"
export GST_REGISTRY_1_0="$DIR/userdata/gst-registry.bin"
if [ -n "$PULSE_SERVER" ]; then
  AUDIO_RANK="pulsesink:PRIMARY,pulsesrc:PRIMARY,alsasink:SECONDARY,alsasrc:SECONDARY,openalsink:NONE,oss4sink:NONE,osssink:NONE"
  export ALSOFT_DRIVERS="pulse,alsa,null"
else
  AUDIO_RANK="alsasink:PRIMARY,alsasrc:PRIMARY,pulsesink:NONE,pulsesrc:NONE,openalsink:NONE,oss4sink:NONE,osssink:NONE"
  export ALSOFT_DRIVERS="alsa,null"
fi
export GST_PLUGIN_FEATURE_RANK="${AUDIO_RANK},alsadeviceprovider:NONE,avdec_aac:PRIMARY,opusdec:PRIMARY,faad:SECONDARY,v4l2slh264dec:PRIMARY,v4l2slvp9dec:PRIMARY,v4l2h264dec:PRIMARY,v4l2vp9dec:PRIMARY,avdec_h264:PRIMARY,avdec_av1:NONE,dav1ddec:NONE,aomdec:NONE"
export GST_DEBUG="alsa:2,audiodecoder:2"
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1
export WEBKIT_SKIA_MSAA_SAMPLE_COUNT=0
export MESA_SHADER_CACHE_DIR="$DIR/userdata/mesa_cache"
export MESA_SHADER_CACHE_MAX_SIZE="32M"
export MESA_DISK_CACHE_DATABASE=1
export MESA_DISK_CACHE_SINGLE_FILE=1
if [ "$LOW_RAM" = "1" ]; then
  # Profile 1GB (RG DS+ without swap): MALLOC_ARENA_MAX=2, JSC_useFTLJIT=0
  export BANANA_LOW_RAM=1
  export MALLOC_ARENA_MAX=2
  export JSC_useFTLJIT=0
  export JSC_numberOfDFGCompilerThreads=1
  export JSC_numberOfFTLCompilerThreads=0
  export WEBKIT_SKIA_CPU_PAINTING_THREADS=2
  export LP_NUM_THREADS=2
else
  # Profile 3GB (RG DS): full multi-core DFG+FTL JIT + 3-thread SW fallback if SHM is ever used
  export MALLOC_ARENA_MAX=4
  export JSC_numberOfDFGCompilerThreads=2
  export JSC_numberOfFTLCompilerThreads=2
  export WEBKIT_SKIA_CPU_PAINTING_THREADS=3
  export LP_NUM_THREADS=3
fi

# Use BananaOS native KMSDRM dual-display driver + native Mesa 25 (WL_bind=0, dmabuf_import=1)
# WPEWebProcess uses isolated lib-wpe-mesa Panfrost HW GPU via zwp_linux_dmabuf_v1 (/dev/dri/renderD128),
# with automatic fallback to SHM software mode if HW EGL fails to produce a first frame.
unset SDL_VIDEODRIVER SDL_BANANA_PANELS SDL_BANANA_TRACE LIBGL_DRIVERS_PATH GBM_BACKENDS_PATH __EGL_VENDOR_LIBRARY_DIRS BANANA_FORCE_SW
export SDL_KMSDRM_FIRST="${BANANA_TOP:-DSI-2}"
export SDL_KMSDRM_REQUIRE_DRM_MASTER=0
export LD_LIBRARY_PATH="$DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export WEBKIT_GST_DMABUF_SINK_ENABLED=1

chmod +x "$DIR/BananaBrowser" "$DIR/wpe-exec/WPEWebProcess" "$DIR/wpe-exec/WPEWebProcess.bin" "$DIR/wpe-exec/WPEGPUProcess" "$DIR/wpe-exec/WPEGPUProcess.bin" "$DIR/wpe-exec/WPENetworkProcess" "$DIR/gst-plugin-scanner" 2>/dev/null

for arg in "$@"; do
  if [ "$arg" = "--headless-test" ]; then
    export SDL_VIDEODRIVER=dummy
    "$DIR/BananaBrowser" "$@" >> "$LOG_FILE" 2>&1
    exit $?
  fi
done

CRASH_RESTARTS=0
EXTRA_SAFE_FLAG=""
while true; do
  START_TS=$(date +%s 2>/dev/null || echo 0)
  if [ -n "$EXTRA_SAFE_FLAG" ]; then
    "$DIR/BananaBrowser" "$EXTRA_SAFE_FLAG" "$@" >> "$LOG_FILE" 2>&1
  else
    "$DIR/BananaBrowser" "$@" >> "$LOG_FILE" 2>&1
  fi
  RC=$?
  END_TS=$(date +%s 2>/dev/null || echo 0)
  RUN_SEC=$((END_TS - START_TS))

  if [ "$CRASH_RESTARTS" -lt 1 ]; then
    # Early crash (<10s) with SIGABRT (134) or SIGSEGV (139): relaunch once in --safe-mode
    if { [ "$RC" -eq 134 ] || [ "$RC" -eq 139 ]; } && [ "$RUN_SEC" -lt 10 ]; then
      CRASH_RESTARTS=$((CRASH_RESTARTS + 1))
      EXTRA_SAFE_FLAG="--safe-mode"
      echo 0 > /sys/class/backlight/backlight0/bl_power 2>/dev/null || true
      echo 0 > /sys/class/backlight/backlight1/bl_power 2>/dev/null || true
      printf '\n[watchdog] Early crash (exit=%s after %ss) — relaunching once with --safe-mode...\n' "$RC" "$RUN_SEC" >> "$LOG_FILE"
      sleep 1
      continue
    fi
    # Mid-session signal crash (>=10s, excluding SIGINT=130 / SIGTERM=143): relaunch once to restore session
    if [ "$RC" -gt 128 ] && [ "$RC" -ne 130 ] && [ "$RC" -ne 143 ] && [ "$RUN_SEC" -ge 10 ]; then
      CRASH_RESTARTS=$((CRASH_RESTARTS + 1))
      echo 0 > /sys/class/backlight/backlight0/bl_power 2>/dev/null || true
      echo 0 > /sys/class/backlight/backlight1/bl_power 2>/dev/null || true
      printf '\n[watchdog] Mid-session crash (exit=%s after %ss) — auto-restarting once...\n' "$RC" "$RUN_SEC" >> "$LOG_FILE"
      sleep 1
      continue
    fi
  fi
  break
done

restore_power
exit $RC
