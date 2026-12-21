#!/bin/sh
set -e

rm -rf /out/lib /out/wpe-exec /out/gio-modules /out/fonts /out/fontconfig /out/xkb /out/mime /out/glib-schemas /out/gstreamer-1.0 /out/gdk-pixbuf-loaders /out/gst-plugin-scanner /out/BananaBrowse
mkdir -p /out/lib /out/wpe-exec /out/gio-modules /out/fonts /out/fontconfig/conf.d /out/xkb /out/mime /out/glib-schemas /out/gstreamer-1.0 /out/gdk-pixbuf-loaders

rm -f /out/BananaBrowser
cp /work/build-arm64/BananaBrowser /out/BananaBrowser
cp -a /usr/lib/aarch64-linux-gnu/wpe-webkit-2.0/. /out/wpe-exec/
rm -f /out/wpe-exec/MiniBrowser
cp -a /usr/lib/aarch64-linux-gnu/gio/modules/. /out/gio-modules/ 2>/dev/null || true
cp -L /etc/ssl/certs/ca-certificates.crt /out/ca-certificates.crt
cp -a /usr/share/fonts/truetype/dejavu/*.ttf /out/fonts/ 2>/dev/null || true
cp -a /work/fonts/*.ttf /out/fonts/ 2>/dev/null || true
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
    libc.so*|libm.so*|libmvec.so*|libdl.so*|libpthread.so*|librt.so*|ld-linux*|libresolv.so*|libnss_*.so*|libutil.so*) continue ;;
    libSDL2*|libasound.so*) continue ;;
    libGLES*|libEGL*|libgbm*|libdrm*|libglapi*|libgallium*) continue ;;
  esac
  cp -L "$lib" "/out/lib/$base"
done

# Ensure libWPEBackend-default.so exists (dlopen'd by libwpe)
cp -L /out/lib/libWPEBackend-fdo-1.0.so.1 /out/lib/libWPEBackend-default.so

# Wrap WPEWebProcess & WPEGPUProcess to use isolated bundled Mesa (swrast + Wayland EGL) while main BananaBrowser stays on BananaOS native Mesa 25 + DUAL-KMSDRM
for proc in WPEWebProcess WPEGPUProcess; do
  [ -e "/out/wpe-exec/$proc" ] || continue
  mv "/out/wpe-exec/$proc" "/out/wpe-exec/${proc}.bin"
  cat > "/out/wpe-exec/$proc" << EOF
#!/bin/sh
DIR="\$(cd "\$(dirname "\$0")/.." && pwd)"
export LD_LIBRARY_PATH="\$DIR/lib-wpe-mesa:\$DIR/lib\${LD_LIBRARY_PATH:+:\$LD_LIBRARY_PATH}"
export LIBGL_DRIVERS_PATH="\$DIR/dri"
export GBM_BACKENDS_PATH="\$DIR/gbm"
export __EGL_VENDOR_LIBRARY_DIRS="\$DIR/egl_vendor.d"
export WPE_BACKEND_LIBRARY="\$DIR/lib/libWPEBackend-fdo-1.0.so.1"
export GIO_EXTRA_MODULES="\$DIR/gio-modules"
export GST_PLUGIN_SYSTEM_PATH_1_0="\$DIR/gstreamer-1.0"
export GST_PLUGIN_SCANNER="\$DIR/gst-plugin-scanner"
export GST_REGISTRY_FORK="no"
export EGL_LOG_LEVEL=fatal
if [ "\${BANANA_USE_HW_GPU:-0}" = "1" ] && [ -e /dev/dri/renderD128 ]; then
  unset LIBGL_ALWAYS_SOFTWARE
  unset WEBKIT_DISABLE_DMABUF_RENDERER
  unset WEBKIT_SKIA_ENABLE_CPU_RENDERING
else
  export LIBGL_ALWAYS_SOFTWARE=1
  export WEBKIT_DISABLE_DMABUF_RENDERER=1
  export WEBKIT_SKIA_ENABLE_CPU_RENDERING=1
  export WEBKIT_SKIA_GPU_PAINTING_THREADS=0
fi
exec "\$DIR/wpe-exec/${proc}.bin" "\$@"
EOF
  chmod +x "/out/wpe-exec/$proc" "/out/wpe-exec/${proc}.bin"
done
chmod +x /out/wpe-exec/WPENetworkProcess /out/BananaBrowser

# Copy BananaBrowser LICENSE and bundled library copyright notices for Store compliance
cp -f /work/LICENSE /out/LICENSE 2>/dev/null || true
rm -rf /out/licenses
mkdir -p /out/licenses
python3 - << 'LICPY'
import glob, os, shutil
want = set()
for d in ("/out/lib", "/out/gstreamer-1.0", "/out/gdk-pixbuf-loaders", "/out/gio-modules", "/out/wpe-exec/injected-bundle"):
    if os.path.isdir(d):
        for fn in os.listdir(d):
            if ".so" in fn:
                want.add(fn)
pkgs = set()
for lp in glob.glob("/var/lib/dpkg/info/*.list"):
    pkg = os.path.basename(lp).split(":")[0][:-5] if lp.endswith(".list") else ""
    pkg_base = os.path.basename(lp)[:-5].split(":")[0]
    with open(lp, "r", errors="ignore") as f:
        for line in f:
            bn = os.path.basename(line.strip())
            if bn in want:
                pkgs.add(pkg_base)
for pkg in sorted(pkgs):
    cp_path = f"/usr/share/doc/{pkg}/copyright"
    if os.path.isfile(cp_path):
        shutil.copy2(cp_path, f"/out/licenses/{pkg}.copyright")
print(f"Copied {len(os.listdir('/out/licenses'))} license files")
LICPY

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

du -sh /out /out/lib /out/gstreamer-1.0
