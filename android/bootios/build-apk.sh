#!/bin/bash
# Build the "Boot iOS" APK: one button on Android that asks the loader for one XNU boot.
# Needs a JDK (javac, keytool) and the Android SDK: build-tools 34.0.0 (aapt2, zipalign, apksigner),
# build-tools 28.0.3 (dx) and platforms;android-34 (android.jar). Override any path with the
# variables below, e.g. if you unpacked build-tools zips by hand.
#   sdkmanager "build-tools;34.0.0" "build-tools;28.0.3" "platforms;android-34"
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
BT="${BUILD_TOOLS:-$SDK/build-tools/34.0.0}"
DX="${DX:-$SDK/build-tools/28.0.3/dx}"
JAR="${ANDROID_JAR:-$SDK/platforms/android-34/android.jar}"
APP="$HERE/app"
OUT="$HERE/out"
PKG="com/hakios/bootios"

for t in aapt2 zipalign apksigner; do
    [ -x "$BT/$t" ] || { echo "missing $BT/$t" >&2; exit 1; }
done
[ -f "$JAR" ] || { echo "missing $JAR" >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT/flat" "$OUT/gen" "$OUT/classes"

"$BT/aapt2" compile --dir "$APP/res" -o "$OUT/flat/res.zip"
"$BT/aapt2" link -o "$OUT/base.apk" -I "$JAR" \
    --manifest "$APP/AndroidManifest.xml" \
    --java "$OUT/gen" --auto-add-overlay \
    "$OUT/flat/res.zip"

javac -source 8 -target 8 -nowarn -classpath "$JAR" \
    -d "$OUT/classes" "$OUT/gen/$PKG/R.java" "$APP/src/$PKG/MainActivity.java"

"$DX" --dex --min-sdk-version=21 --output "$OUT/classes.dex" "$OUT/classes"

(cd "$OUT" && zip -q -j base.apk classes.dex)
"$BT/zipalign" -f 4 "$OUT/base.apk" "$OUT/aligned.apk"

KS="$HERE/bootios.keystore"
if [ ! -f "$KS" ]; then
    keytool -genkeypair -keystore "$KS" -alias bootios -keyalg RSA -keysize 2048 \
        -validity 10000 -storepass android -keypass android \
        -dname "CN=HakiOS Boot iOS" >/dev/null 2>&1
fi
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --key-pass pass:android \
    --out "$HERE/BootiOS.apk" "$OUT/aligned.apk"
"$BT/apksigner" verify "$HERE/BootiOS.apk"
ls -la "$HERE/BootiOS.apk"
