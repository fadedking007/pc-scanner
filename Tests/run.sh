#!/bin/bash
# Tests PC Scanner on Linux, without a Flipper, a Windows PC or BeamNG.
# Usage: Tests/run.sh /path/to/flipper-firmware   (needs gcc, python3 and "pip install lupa pillow")
# Looks for lines with FAIL, CUT (letters cut off at the bottom) or CLIP (text off the side).
# Pictures of the screens end up in /tmp/pc_scanner_tests as .pbm files.
set -e
here="$(cd "$(dirname "$0")" && pwd)"; app="$here/../Source/Flipper app/pc_scanner"; u8g2="$1/lib/u8g2"
[ -f "$u8g2/u8g2.h" ] || { echo "Give me the folder with the Flipper firmware code"; exit 1; }
out=/tmp/pc_scanner_tests; rm -rf $out; mkdir -p $out/a $out/u; cd $out
for f in "$here/app_test.c" "$app"/{ui,pc,update,air,drive,map,saver,nav,brake,cluster,crack,fx,zomb}.c; do
    gcc -g -O1 -w -fsanitize=address,undefined -I"$here/stub" -I"$u8g2" -I"$app" -c "$f" -o "a/$(basename "$f" .c).o"
done
(cd u && gcc -O1 -w -ffunction-sections -fdata-sections -I"$u8g2" -c $(ls "$u8g2"/*.c | grep -v glue))
gcc -fsanitize=address,undefined -Wl,--gc-sections a/*.o u/*.o -lm -o app_test
./app_test > app.log 2>&1 && code=0 || code=$?
grep -E "FAIL|CUT|CLIP|ERROR|BADSET|TOO LONG|runtime error" app.log | sort | uniq -c | head -20 || true
echo "Flipper app: exit code $code, $(grep -cE 'FAIL|CUT|runtime error' app.log || true) problems"
python3 "$here/mod_test.py" && echo "BeamNG mod: ran, read the lines above" || code=1
python3 "$here/zomboid_test.py" && echo "Project Zomboid mod: ran, read the lines above" || code=1
python3 "$here/nav_test.py" && echo "Navigation: ran, read the lines above" || code=1
if command -v pwsh > /dev/null; then for f in PC_Scanner Installer; do
    F="$here/../Files/$f.ps1" pwsh -NoProfile -Command '$e=$null;$t=$null;[void][Management.Automation.Language.Parser]::ParseFile($env:F,[ref]$t,[ref]$e);"$(Split-Path $env:F -Leaf): $($e.Count) syntax errors"'
done; pwsh -NoProfile -File "$here/cable_test.ps1" || code=1; pwsh -NoProfile -File "$here/port_test.ps1" || code=1; pwsh -NoProfile -File "$here/force_test.ps1" || code=1; pwsh -NoProfile -File "$here/dent_test.ps1" || code=1; pwsh -NoProfile -File "$here/battery_test.ps1" || code=1; pwsh -NoProfile -File "$here/zomboid_test.ps1" || code=1; pwsh -NoProfile -File "$here/version_test.ps1" || code=1; pwsh -NoProfile -File "$here/temp_test.ps1" || code=1; pwsh -NoProfile -File "$here/route_test.ps1" || code=1; else echo "pwsh is missing, so the PC program was not tested"; fi
exit $code
