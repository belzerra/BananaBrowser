#!/bin/sh
set -e

rm -rf /out/lib /out/lib-wpe-mesa /out/dri /out/gbm /out/egl_vendor.d /out/wpe-exec /out/gio-modules /out/fonts /out/fontconfig /out/xkb /out/mime /out/glib-schemas /out/gstreamer-1.0 /out/gdk-pixbuf-loaders /out/gst-plugin-scanner /out/BananaBrowse
mkdir -p /out/lib /out/lib-wpe-mesa /out/dri /out/gbm /out/egl_vendor.d /out/wpe-exec /out/gio-modules /out/fonts /out/fontconfig/conf.d /out/xkb /out/mime /out/glib-schemas /out/gstreamer-1.0 /out/gdk-pixbuf-loaders

rm -f /out/BananaBrowser
cp /work/build-arm64/BananaBrowser /out/BananaBrowser
cp -a /usr/lib/aarch64-linux-gnu/wpe-webkit-2.0/. /out/wpe-exec/
rm -f /out/wpe-exec/MiniBrowser
cp -a /usr/lib/aarch64-linux-gnu/gio/modules/. /out/gio-modules/ 2>/dev/null || true
cp -L /etc/ssl/certs/ca-certificates.crt /out/ca-certificates.crt
cp -a /usr/share/fonts/truetype/dejavu/*.ttf /out/fonts/ 2>/dev/null || true
for fc in /etc/fonts/conf.d/*.conf; do
  [ -e "$fc" ] || continue
  bn=$(basename "$fc")
  case "$bn" in
    50-user.conf|51-local.conf|10-sub-pixel-*.conf) continue ;;
  esac
  cp -L "$fc" "/out/fontconfig/conf.d/$bn" 2>/dev/null || true
done
cp -a /usr/share/X11/xkb/. /out/xkb/ 2>/dev/null || true
cp -a /usr/share/mime/. /out/mime/ 2>/dev/null || true
cp -a /usr/share/glib-2.0/schemas/. /out/glib-schemas/ 2>/dev/null || true

# GStreamer audio/video/GL codec plugins + scanner (exclude heavy CPU AV1 libgstaom and non-ARM PC GPU/bus drivers)
cp -a /usr/lib/aarch64-linux-gnu/gstreamer-1.0/*.so /out/gstreamer-1.0/ 2>/dev/null || true
rm -f /out/gstreamer-1.0/libgstaom.so \
      /out/gstreamer-1.0/libgstvulkan.so \
      /out/gstreamer-1.0/libgstva.so \
      /out/gstreamer-1.0/libgstnvcodec.so \
      /out/gstreamer-1.0/libgstdecklink.so \
      /out/gstreamer-1.0/libgst1394.so \
      /out/gstreamer-1.0/libgstdc1394.so \
      /out/gstreamer-1.0/libgstjack.so
GST_SCANNER="/usr/lib/aarch64-linux-gnu/gstreamer1.0/gstreamer-1.0/gst-plugin-scanner"
if [ -f "$GST_SCANNER" ]; then
  cp -L "$GST_SCANNER" /out/gst-plugin-scanner
  chmod +x /out/gst-plugin-scanner
fi

# GDK-Pixbuf loaders for PNG/ICO/JPEG/GIF favicons
PIXBUF_DIR="/usr/lib/aarch64-linux-gnu/gdk-pixbuf-2.0/2.10.0"
if [ -d "$PIXBUF_DIR/loaders" ]; then
  cp -a "$PIXBUF_DIR/loaders"/*.so /out/gdk-pixbuf-loaders/ 2>/dev/null || true
  if [ -f "$PIXBUF_DIR/loaders.cache" ]; then
    sed "s|$PIXBUF_DIR/loaders|/data/roms/ports/BananaBrowser/gdk-pixbuf-loaders|g" "$PIXBUF_DIR/loaders.cache" > /out/gdk-pixbuf-loaders/loaders.cache
  fi
fi

cat > /out/fonts.conf << "EOF"
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <dir>/data/roms/ports/BananaBrowser/fonts</dir>
  <dir>/usr/share/fonts</dir>
  <include ignore_missing="yes">/data/roms/ports/BananaBrowser/fontconfig/conf.d</include>
  <cachedir>/tmp/banana-fc-cache</cachedir>
</fontconfig>
EOF

# Collect shared library dependencies recursively via ldd
for bin in \
  /out/BananaBrowser \
  /out/wpe-exec/WPEWebProcess \
  /out/wpe-exec/WPEGPUProcess \
  /out/wpe-exec/WPENetworkProcess \
  /out/wpe-exec/injected-bundle/*.so \
  /out/gio-modules/*.so \
  /out/gdk-pixbuf-loaders/*.so \
  /out/gstreamer-1.0/*.so \
  /out/gst-plugin-scanner; do
  [ -e "$bin" ] || continue
  ldd "$bin" 2>/dev/null | grep '=> /' | awk '{print $3}'
done | sort -u | while read -r lib; do
  base=$(basename "$lib")
  case "$base" in
    libc.so*|libm.so*|libdl.so*|libpthread.so*|librt.so*|ld-linux*|libresolv.so*|libnss_*.so*|libutil.so*) continue ;;
    libSDL2*|libasound.so*) continue ;;
    libGLES*|libEGL*|libgbm*|libdrm*|libglapi*|libgallium*) continue ;;
  esac
  cp -L "$lib" "/out/lib/$base"
done

# Ensure libWPEBackend-default.so exists (dlopen'd by libwpe)
cp -L /out/lib/libWPEBackend-fdo-1.0.so.1 /out/lib/libWPEBackend-default.so

# Isolated Mesa 25 EGL/GLES/DRI/GBM stack for WPEWebProcess & WPEGPUProcess (Hardware Panfrost Mali-G52 + swrast fallback)
for d in libdril_dri.so panfrost_dri.so rockchip_dri.so kms_swrast_dri.so swrast_dri.so; do
  [ -e "/usr/lib/aarch64-linux-gnu/dri/$d" ] && cp -L "/usr/lib/aarch64-linux-gnu/dri/$d" "/out/dri/$d"
done
for gbm in /usr/lib/aarch64-linux-gnu/gbm/*.so; do
  [ -e "$gbm" ] && cp -L "$gbm" "/out/gbm/$(basename "$gbm")"
done
for ml in libEGL.so.1 libEGL_mesa.so.0 libGLESv2.so.2 libglapi.so.0 libgbm.so.1 libdrm.so.2; do
  [ -e "/usr/lib/aarch64-linux-gnu/$ml" ] && cp -L "/usr/lib/aarch64-linux-gnu/$ml" "/out/lib-wpe-mesa/$ml"
done
for g in /usr/lib/aarch64-linux-gnu/libgallium*.so*; do
  [ -e "$g" ] && cp -L "$g" "/out/lib-wpe-mesa/$(basename "$g")"
done

for mbin in /out/dri/*.so /out/gbm/*.so /out/lib-wpe-mesa/*.so*; do
  [ -e "$mbin" ] || continue
  ldd "$mbin" 2>/dev/null | grep '=> /' | awk '{print $3}'
done | sort -u | while read -r lib; do
  base=$(basename "$lib")
  case "$base" in
    libc.so*|libm.so*|libdl.so*|libpthread.so*|librt.so*|ld-linux*|libresolv.so*|libnss_*.so*|libutil.so*) continue ;;
  esac
  [ -e "/out/lib/$base" ] && continue
  [ -e "/out/lib-wpe-mesa/$base" ] && continue
  cp -L "$lib" "/out/lib-wpe-mesa/$base"
done

cat > /out/egl_vendor.d/50_mesa.json << "EOF"
{
    "file_format_version" : "1.0.0",
    "ICD" : {
        "library_path" : "/data/roms/ports/BananaBrowser/lib-wpe-mesa/libEGL_mesa.so.0"
    }
}
EOF

# Wrap WPEWebProcess & WPEGPUProcess: use real Mali-G52 (panfrost_dri.so) when HW EGL mode active, else swrast
for proc in WPEWebProcess WPEGPUProcess; do
  [ -e "/out/wpe-exec/$proc" ] || continue
  mv "/out/wpe-exec/$proc" "/out/wpe-exec/${proc}.bin"
  cat > "/out/wpe-exec/$proc" << EOF
#!/bin/sh
DIR="/data/roms/ports/BananaBrowser"
export LD_LIBRARY_PATH="\$DIR/lib-wpe-mesa:\$DIR/lib"
export LIBGL_DRIVERS_PATH="\$DIR/dri"
export GBM_BACKENDS_PATH="\$DIR/gbm"
export __EGL_VENDOR_LIBRARY_DIRS="\$DIR/egl_vendor.d"
export EGL_LOG_LEVEL=fatal
if [ "\$BANANA_USE_HW_GPU" = "1" ] && [ -e /dev/dri/renderD128 ]; then
  unset LIBGL_ALWAYS_SOFTWARE
  if [ "\$BANANA_LOW_RAM" = "1" ]; then
    export WEBKIT_DISABLE_DMABUF_RENDERER=1
  else
    unset WEBKIT_DISABLE_DMABUF_RENDERER
  fi
else
  export LIBGL_ALWAYS_SOFTWARE=1
  export WEBKIT_DISABLE_DMABUF_RENDERER=1
fi
exec "\$DIR/wpe-exec/${proc}.bin" "\$@"
EOF
  chmod +x "/out/wpe-exec/$proc" "/out/wpe-exec/${proc}.bin"
done
chmod +x /out/wpe-exec/WPENetworkProcess /out/BananaBrowser

# Patch hardcoded paths in libWPEWebKit-2.0.so.1 and libgnutls.so.30
python3 - << 'PY'
import pathlib

def patch_file(path, replacements):
    p = pathlib.Path(path)
    data = p.read_bytes()
    for old, new in replacements:
        assert len(new) <= len(old), f"{new} longer than {old}"
        padded = new + b'\x00' * (len(old) - len(new))
        cnt = data.count(old)
        print(f"Patch {p.name} {old!r}: {cnt} occurrence(s)")
        assert cnt > 0, f"Expected to find {old!r} in {p}"
        data = data.replace(old, padded)
    p.write_bytes(data)

patch_file('/out/lib/libWPEWebKit-2.0.so.1', [
    (
        b'/usr/lib/aarch64-linux-gnu/wpe-webkit-2.0/injected-bundle/\x00',
        b'/data/roms/ports/BananaBrowser/wpe-exec/injected-bundle/\x00',
    ),
    (
        b'/usr/lib/aarch64-linux-gnu/wpe-webkit-2.0\x00',
        b'/data/roms/ports/BananaBrowser/wpe-exec\x00',
    ),
])

patch_file('/out/lib/libgnutls.so.30', [
    (
        b'/etc/ssl/certs/ca-certificates.crt\x00',
        b'/tmp/banana-ca.crt\x00',
    ),
])
PY

du -sh /out /out/lib /out/lib-wpe-mesa /out/gstreamer-1.0 /out/dri
