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

sync_live_data() {
  [ "$1" = "--headless-test" ] && return
  [ -d "$LIVE_DATA" ] || return
  mkdir -p "$DIR/userdata" 2>/dev/null
  if [ -f "$LIVE_DATA/.cleared" ]; then
    rm -f "$DIR/userdata"/cookies.sqlite* "$LIVE_DATA/.cleared" 2>/dev/null
    rm -rf "$DIR/userdata/webdata" 2>/dev/null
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
  sync_live_data "$MODE_ARG"
  [ -n "$GPU_DEV" ] && [ -n "$SAVED_GPU" ] && echo "$SAVED_GPU" > "$GPU_DEV/governor" 2>/dev/null
  [ -n "$CPU_GOV_FILE" ] && [ -n "$SAVED_CPU" ] && echo "$SAVED_CPU" > "$CPU_GOV_FILE" 2>/dev/null
  echo 0 > /sys/class/backlight/backlight0/bl_power 2>/dev/null
  if [ -f /tmp/banana_browser.log ] && [ "$LOG_FILE" = "/tmp/banana_browser.log" ]; then
    tail -n 400 /tmp/banana_browser.log > "$DIR/banana_browser.log" 2>/dev/null
  fi
}
MODE_ARG="$1"
trap restore_power EXIT INT TERM
[ -n "$GPU_DEV" ] && echo performance > "$GPU_DEV/governor" 2>/dev/null

if [ "$1" = "--headless-test" ]; then
  LOG_FILE="$DIR/banana_browser.log"
else
  LOG_FILE="/tmp/banana_browser.log"
fi

{
  echo "=== BACKLIGHT & HW ==="
  echo "DRI: $(ls /dev/dri 2>/dev/null | tr '\n' ' ')"
  echo "V4L2: $(ls /dev/video* 2>/dev/null | tr '\n' ' ')"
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

export XDG_RUNTIME_DIR="/tmp/banana-browser-runtime"
export XDG_CACHE_HOME="/tmp/banana-browser-cache"
export XDG_DATA_HOME="$DIR/userdata"
export XDG_CONFIG_HOME="$DIR/userdata"
mkdir -p "$XDG_RUNTIME_DIR" "$XDG_CACHE_HOME" "$XDG_DATA_HOME"
rm -rf "$DIR/userdata/webcache" 2>/dev/null
chmod 700 "$XDG_RUNTIME_DIR"
cp "$DIR/ca-certificates.crt" /tmp/banana-ca.crt 2>/dev/null || true

# Stage SQLite cookies & webdata into fast RAM (/tmp tmpfs) to eliminate FAT32 microSD fsync() stalls!
if [ "$1" != "--headless-test" ]; then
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
export GST_PLUGIN_FEATURE_RANK="v4l2slh264dec:PRIMARY,v4l2slvp9dec:PRIMARY,v4l2h264dec:PRIMARY,v4l2vp9dec:PRIMARY,avdec_h264:PRIMARY,avdec_av1:NONE,dav1ddec:NONE,aomdec:NONE"
export ALSOFT_DRIVERS="pulse,null"
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1
export WEBKIT_SKIA_GPU_PAINTING_THREADS=0
export WEBKIT_SKIA_CPU_PAINTING_THREADS=2
export LP_NUM_THREADS=2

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
