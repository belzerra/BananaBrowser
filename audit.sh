#!/bin/sh
echo "=== WPE libs ==="
ls -la /usr/lib/aarch64-linux-gnu/libWPE*
echo "=== libwpe strings ==="
strings /usr/lib/aarch64-linux-gnu/libwpe-1.0.so.1 | grep -E '\.so|/usr/|WPE_'
echo "=== libWPEBackend-fdo strings ==="
strings /usr/lib/aarch64-linux-gnu/libWPEBackend-fdo-1.0.so.1 | grep -E '\.so|/usr/|WPE_' | head -n 40
echo "=== libWPEWebKit /usr/ paths ==="
strings /usr/lib/aarch64-linux-gnu/libWPEWebKit-1.1.so.0 | grep -E '^/usr/|^/etc/' | sort -u | head -n 60
echo "=== WPEWebProcess /usr/ paths ==="
strings /usr/lib/aarch64-linux-gnu/wpe-webkit-1.1/WPEWebProcess | grep -E '^/usr/|^/etc/' | sort -u
echo "=== WPENetworkProcess /usr/ paths ==="
strings /usr/lib/aarch64-linux-gnu/wpe-webkit-1.1/WPENetworkProcess | grep -E '^/usr/|^/etc/' | sort -u
echo "=== GIO modules ==="
ls -la /usr/lib/aarch64-linux-gnu/gio/modules/
echo "=== XKB data ==="
ls -ld /usr/share/X11/xkb 2>/dev/null || true
echo "=== GLib schemas ==="
ls /usr/share/glib-2.0/schemas/ 2>/dev/null | head -n 10 || true
echo "=== MIME / shared-mime-info ==="
ls -ld /usr/share/mime 2>/dev/null || true
echo "=== GStreamer plugins ==="
ls /usr/lib/aarch64-linux-gnu/gstreamer-1.0/ 2>/dev/null | head -n 20 || true
