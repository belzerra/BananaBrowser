#!/bin/sh
apt-get update -qq
apt-get install -y -qq --no-install-recommends libsdl2-2.0-0 libgles2 libegl1 libgbm1 libdrm2 >/dev/null
sh /data/roms/ports/BananaBrowser/launch.sh --headless-test
rc=$?
echo "=== EXIT_CODE=$rc ==="
cat /data/roms/ports/BananaBrowser/banana_browser.log
exit $rc
