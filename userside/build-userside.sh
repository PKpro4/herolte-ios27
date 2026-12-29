#!/bin/bash
# build-userside.sh SCION OUT: the Galaxy S7's iOS 27 user-space pieces for its camera, flashlight and Bluetooth, as plain
# arm64 for ARMv8.0, ad-hoc signed. SCION: a checkout of scion-kernel at the workflow's commit (it is patched in place).
# Needs a Mac with Xcode. OUT holds the drop zone's files, by their names under /private/var/herolte, and SHA256SUMS.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
SC=$(cd "$1" && pwd); OUT=$2
rm -rf "$OUT"; mkdir -p "$OUT/lib" "$OUT/bluetool"
OUT=$(cd "$OUT" && pwd)

git -C "$SC" -c core.autocrlf=false apply --check "$HERE/scion-s7-camera.patch"
git -C "$SC" -c core.autocrlf=false apply "$HERE/scion-s7-camera.patch"

V8="-mcpu=apple-a7 -mno-outline-atomics"
CC="xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=16.0 $V8 -O2 -Wall -Wextra -Wno-unused-parameter"
DY="-dynamiclib -Wl,-not_for_dyld_shared_cache"

HERO_CFLAGS="$V8" sh "$SC/tools/ios27/camera/build.sh" "$OUT/lib/c.dylib"
$CC $DY -install_name /private/var/herolte/lib/t.dylib -framework CoreFoundation -lobjc -lMobileGestalt \
	-o "$OUT/lib/t.dylib" "$HERE/torch27.c"
$CC $DY -install_name /private/var/herolte/lib/bt.dylib -framework CoreFoundation -lMobileGestalt \
	-o "$OUT/lib/bt.dylib" "$HERE/bt27user.c"
$CC $DY -install_name /private/var/herolte/lib/g.dylib -framework CoreFoundation -lobjc \
	-o "$OUT/lib/g.dylib" "$HERE/guard27.c" "$HERE/display27.c"
# backboardd's hook, as gpu/ios27-metal/build-metal.sh makes it: here too, so a change to it needs no new driver
python3 "$HERE/../gpu/ios27-metal/sbca-metal.py" "$SC/userland/src/sbca.c" "$OUT/sbca-metal.c"
xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=16.0 $V8 -O2 -Wall -Wno-unused-function -dynamiclib -install_name /usr/lib/sbca.dylib \
	-lobjc -framework IOSurface -framework CoreFoundation -I"$SC/userland/src" -DSBCA_QC_TABLE='"sbca-qc/24B156.h"' \
	"$OUT/sbca-metal.c" -o "$OUT/lib/s.dylib"
rm "$OUT/sbca-metal.c"
$CC -framework CoreFoundation -o "$OUT/autorun-bt" "$HERE/bt_enable.c" "$HERE/clean27.c" "$HERE/clips27.c"
$CC -o "$OUT/appstore27" "$HERE/appstore27.c" -lz
# Scion's sound plug-in (speaker, vibration, volume): made for ARMv8.0, then labelled arm64e, or iOS 27's audio server passes it over
D="$OUT/audio/HakiosAudio.driver"; mkdir -p "$D"
$CC -bundle -framework CoreFoundation -I "$SC/userland/src" -o "$OUT/plain" "$SC/userland/src/audio_plugin.c"
bash "$HERE/check-armv8.sh" "$OUT/plain"
python3 "$HERE/arm64e.py" "$OUT/plain" "$D/HakiosAudio"; rm "$OUT/plain"; chmod 755 "$D/HakiosAudio"
cp "$SC/userland/src/audio_plugin.plist" "$D/Info.plist"
cp "$SC"/tools/ios27/audio-bt/bluetool/N104AP.boot.script "$SC"/tools/ios27/audio-bt/bluetool/N104AP.init.script "$OUT/bluetool/"

codesign -s - -f "$OUT/lib/s.dylib" "$OUT/lib/t.dylib" "$OUT/lib/g.dylib" "$OUT/lib/bt.dylib"
codesign -s - -f -i com.herolte.autorun-bt "$OUT/autorun-bt"
codesign -s - -f -i com.herolte.appstore27 "$OUT/appstore27"
codesign -s - -f "$D"
codesign -v "$D"
[ "$(lipo -archs "$D/HakiosAudio")" = arm64e ]
xcrun dyld_info -fixups "$D/HakiosAudio" | tail -n +2 | awk 'END { exit NR < 40 }'
for f in "$OUT/lib/s.dylib" "$OUT/lib/c.dylib" "$OUT/lib/t.dylib" "$OUT/lib/g.dylib" "$OUT/lib/bt.dylib" "$OUT/autorun-bt" "$OUT/appstore27"; do
	[ "$(lipo -archs "$f")" = arm64 ] || { echo "$f is not plain arm64: $(lipo -archs "$f")" >&2; exit 1; }
	codesign -v "$f"
done
bash "$HERE/check-armv8.sh" "$OUT/lib/s.dylib" "$OUT/lib/c.dylib" "$OUT/lib/t.dylib" "$OUT/lib/g.dylib" "$OUT/lib/bt.dylib" "$OUT/autorun-bt" "$OUT/appstore27"
(cd "$OUT" && find . -type f ! -name SHA256SUMS | sed 's|^\./||' | sort | xargs shasum -a 256 > SHA256SUMS && cat SHA256SUMS)
