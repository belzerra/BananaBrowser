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
SYNC_PID=""
CLEANED_UP=0
CREATED_ZRAM=0
CREATED_SWAPFILE=""
SAVED_SWAPPINESS=""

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
  if [ -d "$LIVE_DATA/webdata" ]; then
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
  if [ "${LOW_RAM:-0}" = "0" ] && [ "$SKIP_CACHE_SAVE" = "0" ] && [ "$MODE_ARG" != "--headless-test" ] && [ -d "$XDG_CACHE_HOME/webcache" ]; then
    CACHE_KB=$(du -sk "$XDG_CACHE_HOME/webcache" 2>/dev/null | awk '{print $1}')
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
  if [ -n "$CREATED_SWAPFILE" ]; then
    swapoff "$CREATED_SWAPFILE" 2>/dev/null
    rm -f "$CREATED_SWAPFILE" 2>/dev/null
  fi
  [ -n "$SAVED_SWAPPINESS" ] && echo "$SAVED_SWAPPINESS" > /proc/sys/vm/swappiness 2>/dev/null
  echo 0 > /sys/class/backlight/backlight0/bl_power 2>/dev/null
  if [ -f /tmp/banana_browser.log ] && [ "$LOG_FILE" = "/tmp/banana_browser.log" ]; then
    tail -n 400 /tmp/banana_browser.log > "$DIR/banana_browser.log" 2>/dev/null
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
  echo "V4L2: $(ls /dev/video* 2>/dev/null | tr '\n' ' ')"
  echo "MPP: $(ls /dev/mpp* /dev/rga* /dev/media* 2>/dev/null | tr '\n' ' ')"
  echo "ZRAM: $(cat /proc/swaps 2>/dev/null | tail -n +2 | tr '\n' '; ')"
  echo "GLIBC: $(ldd --version 2>&1 | head -1)"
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

# Detect 1 GB RG DS+ mode (physical RAM <= 1.5 GB OR user-enabled ram_1gb=1 in settings.ini)
LOW_RAM=0
MEM_KB=$(awk '/^MemTotal:/ {print $2; exit}' /proc/meminfo 2>/dev/null)
if [ -n "$MEM_KB" ] && [ "$MEM_KB" -le 1572864 ]; then
  LOW_RAM=1
fi
if grep -q '^ram_1gb=1$' "$DIR/userdata/settings.ini" 2>/dev/null; then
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

# On ALSA-only systems (no PulseAudio), enable ALSA dmix/dsnoop whenever /etc/asound.conf lacks dmix (prevents EBUSY 'Device default is busy' on YouTube/Discord!)
if [ -z "$PULSE_SERVER" ] && [ -f /usr/share/alsa/alsa.conf ] && ! grep -q 'dmix' /etc/asound.conf 2>/dev/null; then
  cat > /tmp/banana-alsa.conf << 'EOF'
</usr/share/alsa/alsa.conf>
pcm.banana_dmix {
  type dmix
  ipc_key 41234
  ipc_perm 0666
  slave {
    pcm "hw:0,0"
    rate 48000
  }
}
pcm.banana_dsnoop {
  type dsnoop
  ipc_key 41235
  ipc_perm 0666
  slave {
    pcm "hw:0,0"
    rate 48000
  }
}
pcm.!default {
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
  export ALSA_CONFIG_PATH="/tmp/banana-alsa.conf"
fi

export XDG_RUNTIME_DIR="/tmp/banana-browser-runtime"
export XDG_DATA_HOME="$DIR/userdata"
export XDG_CONFIG_HOME="$DIR/userdata"
if [ "$LOW_RAM" = "1" ]; then
  # 1 GB RG DS+ mode: keep webcache, webdata & cookies directly on SD to preserve precious RAM
  export XDG_CACHE_HOME="$DIR/userdata"
  mkdir -p "$XDG_RUNTIME_DIR" "$XDG_CACHE_HOME/webcache" "$XDG_DATA_HOME"
else
  export XDG_CACHE_HOME="/tmp/banana-browser-cache"
  mkdir -p "$XDG_RUNTIME_DIR" "$XDG_CACHE_HOME" "$XDG_DATA_HOME"
  rm -rf "$DIR/userdata/webcache" 2>/dev/null
fi
chmod 700 "$XDG_RUNTIME_DIR"
cp "$DIR/ca-certificates.crt" /tmp/banana-ca.crt 2>/dev/null || true

# Try enabling 768 MB ZRAM compressed swap in 1 GB mode if kernel supports it and <512 MB swap exists
if [ "$LOW_RAM" = "1" ] && [ "$1" != "--headless-test" ]; then
  CUR_SWAP_KB=$(awk 'NR>1 {s+=$3} END {print s+0}' /proc/swaps 2>/dev/null)
  if [ "${CUR_SWAP_KB:-0}" -lt 524288 ]; then
    modprobe zram 2>/dev/null || true
    if [ -w /sys/block/zram0/disksize ] && ! grep -q '^/dev/zram0 ' /proc/swaps 2>/dev/null; then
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
  # Fallback for RG DS+ kernels without ZRAM: temporary 512 MB SD swapfile prevents hard OOM kills!
  CUR_SWAP_KB=$(awk 'NR>1 {s+=$3} END {print s+0}' /proc/swaps 2>/dev/null)
  if [ "${CUR_SWAP_KB:-0}" -lt 262144 ]; then
    AVAIL_KB=$(df -k "$DIR/userdata" 2>/dev/null | awk 'NR==2 {print $4}')
    if [ "${AVAIL_KB:-0}" -ge 786432 ]; then
      SWAP_PATH="$DIR/userdata/.banana_swapfile"
      rm -f "$SWAP_PATH" 2>/dev/null
      if (fallocate -l 512M "$SWAP_PATH" 2>/dev/null || dd if=/dev/zero of="$SWAP_PATH" bs=1M count=512 2>/dev/null); then
        chmod 600 "$SWAP_PATH" 2>/dev/null
        if mkswap "$SWAP_PATH" >/dev/null 2>&1 && swapon -p 10 "$SWAP_PATH" >/dev/null 2>&1; then
          CREATED_SWAPFILE="$SWAP_PATH"
          SAVED_SWAPPINESS="$(cat /proc/sys/vm/swappiness 2>/dev/null)"
          echo 20 > /proc/sys/vm/swappiness 2>/dev/null
          echo "[swap] Enabled 512 MB temporary SD swapfile ($SWAP_PATH, swappiness=20)" >> "$LOG_FILE"
        else
          rm -f "$SWAP_PATH" 2>/dev/null
        fi
      fi
    fi
  fi
fi

# On 3 GB RG DS, stage SQLite cookies, webdata & single-file webcache archive into fast RAM (/tmp tmpfs)
if [ "$LOW_RAM" = "0" ] && [ "$1" != "--headless-test" ]; then
  rm -rf "$XDG_CACHE_HOME/webcache" 2>/dev/null
  mkdir -p "$XDG_CACHE_HOME/webcache"
  if [ -f "$DIR/userdata/webcache.tar" ]; then
    tar -xf "$DIR/userdata/webcache.tar" -C "$XDG_CACHE_HOME/webcache" 2>/dev/null || rm -f "$DIR/userdata/webcache.tar"
  fi
  rm -rf "$LIVE_DATA" 2>/dev/null
  mkdir -p "$LIVE_DATA/webdata"
  for cf in "$DIR/userdata"/cookies.sqlite*; do
    [ -e "$cf" ] && cp -f "$cf" "$LIVE_DATA/" 2>/dev/null
  done
  if [ -d "$DIR/userdata/webdata" ]; then
    cp -rf "$DIR/userdata/webdata/." "$LIVE_DATA/webdata/" 2>/dev/null
  fi
  export BANANA_LIVE_DATA_DIR="$LIVE_DATA"
  (
    while sleep 180; do
      sync_live_data
    done
  ) &
  SYNC_PID=$!
fi

unset DBUS_SESSION_BUS_ADDRESS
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
export GST_PLUGIN_FEATURE_RANK="${AUDIO_RANK},avdec_aac:PRIMARY,opusdec:PRIMARY,faad:SECONDARY,v4l2slh264dec:PRIMARY,v4l2slvp9dec:PRIMARY,v4l2h264dec:PRIMARY,v4l2vp9dec:PRIMARY,avdec_h264:PRIMARY,avdec_av1:NONE,dav1ddec:NONE,aomdec:NONE"
export GST_DEBUG="alsa:2,audiodecoder:2"
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1
export WEBKIT_SKIA_GPU_PAINTING_THREADS=0
if [ "$LOW_RAM" = "1" ]; then
  # 1 GB RG DS+ mode: force system malloc + immediate mmap return, LLInt-only (no JIT pool), disable GPU DMABuf & shader cache
  export BANANA_LOW_RAM=1
  export Malloc=1
  export G_SLICE=always-malloc
  export MALLOC_ARENA_MAX=2
  export MALLOC_TRIM_THRESHOLD_=65536
  export MALLOC_MMAP_THRESHOLD_=131072
  export MALLOC_MMAP_MAX_=65536
  export JSC_useJIT=0
  export JSC_useFTLJIT=0
  export JSC_useDFGJIT=0
  export JSC_numberOfDFGCompilerThreads=0
  export JSC_numberOfFTLCompilerThreads=0
  export JSC_forceRAMSize=335544320
  export JSC_smallHeapRAMFraction=0.10
  export JSC_mediumHeapRAMFraction=0.18
  export WEBKIT_SKIA_CPU_PAINTING_THREADS=1
  export LP_NUM_THREADS=1
  export MESA_SHADER_CACHE_DISABLE=true
  export MESA_GLSL_CACHE_DISABLE=true
  export WEBKIT_DISABLE_DMABUF_RENDERER=1
else
  export WEBKIT_SKIA_CPU_PAINTING_THREADS=2
  export LP_NUM_THREADS=2
  # Use 2 background compiler threads each so idle Cortex-A55 cores accelerate heavy JS boot (Discord/YouTube)
  export JSC_numberOfDFGCompilerThreads=2
  export JSC_numberOfFTLCompilerThreads=2
fi

export SDL_VIDEODRIVER=offscreen
export SDL_BANANA_PANELS=1
export SDL_BANANA_TRACE=1

chmod +x "$DIR/BananaBrowser" "$DIR/wpe-exec/WPEWebProcess" "$DIR/wpe-exec/WPEWebProcess.bin" "$DIR/wpe-exec/WPEGPUProcess" "$DIR/wpe-exec/WPEGPUProcess.bin" "$DIR/wpe-exec/WPENetworkProcess" "$DIR/gst-plugin-scanner" 2>/dev/null

if [ "$1" = "--headless-test" ]; then
  export LD_LIBRARY_PATH="$DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  "$DIR/BananaBrowser" "$@" >> "$LOG_FILE" 2>&1
  exit $?
fi

# Primary attempt: Debian Mesa 25 EGL/GBM/Panfrost + Mali-G52 DMA-BUF zero-copy
START_S=$(date +%s 2>/dev/null || echo 0)
WEBKIT_GST_DMABUF_SINK_ENABLED=1 \
LD_LIBRARY_PATH="$DIR/lib-wpe-mesa:$DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
LIBGL_DRIVERS_PATH="$DIR/dri" \
GBM_BACKENDS_PATH="$DIR/gbm" \
__EGL_VENDOR_LIBRARY_DIRS="$DIR/egl_vendor.d" \
  "$DIR/BananaBrowser" "$@" >> "$LOG_FILE" 2>&1
RC=$?
END_S=$(date +%s 2>/dev/null || echo 10)

if [ "$RC" -ne 0 ] && [ $((END_S - START_S)) -lt 6 ]; then
  echo "[launch] HW Mesa exited early (rc=$RC), falling back to BananaOS native EGL + SHM..." >> "$LOG_FILE"
  export LD_LIBRARY_PATH="$DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  export BANANA_FORCE_SW=1
  "$DIR/BananaBrowser" "$@" >> "$LOG_FILE" 2>&1
  RC=$?
fi

restore_power
exit $RC
