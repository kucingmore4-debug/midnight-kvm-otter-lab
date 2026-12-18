#!/usr/bin/env bash
set -euo pipefail
build_dir="${1:?build dir required}"
out_apk="${2:?output apk required}"
sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/usr/local/lib/android/sdk}}"
platform_jar=$(ls "$sdk"/platforms/android-*/android.jar 2>/dev/null | sort -V | tail -1)
build_tools=$(ls -d "$sdk"/build-tools/* 2>/dev/null | sort -V | tail -1)
if [ -z "$platform_jar" ] || [ -z "$build_tools" ]; then
  echo "Android SDK platform/build-tools not found under $sdk" >&2
  exit 1
fi
api=$(basename "$(dirname "$platform_jar")" | sed 's/android-//')
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/classes" "$work/dex" "$work/lib/x86_64"
javac -source 8 -target 8 -bootclasspath "$platform_jar" -d "$work/classes" \
  tests/tier_b/MainActivity.java
"$build_tools/d8" --lib "$platform_jar" --output "$work/dex" \
  "$work/classes/lab/dobby/tierb/MainActivity.class"
"$build_tools/aapt2" link -o "$work/unsigned.apk" -I "$platform_jar" \
  --manifest tests/tier_b/AndroidManifest.xml \
  --min-sdk-version 21 --target-sdk-version "$api"
cp "$build_dir/libdobby.so" "$work/lib/x86_64/"
cp "$build_dir/tests/libtierb.so" "$work/lib/x86_64/"
cp "$build_dir/tests/libfixture.so" "$work/lib/x86_64/"
(cd "$work/dex" && zip -q "$work/unsigned.apk" classes.dex)
(cd "$work" && zip -q -0 "$work/unsigned.apk" lib/x86_64/libdobby.so lib/x86_64/libtierb.so lib/x86_64/libfixture.so)
"$build_tools/zipalign" -P 16 -f 4 "$work/unsigned.apk" "$work/aligned.apk"
keystore="$work/debug.keystore"
keytool -genkeypair -keystore "$keystore" -storepass android -keypass android \
  -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 \
  -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1
"$build_tools/apksigner" sign --ks "$keystore" --ks-pass pass:android \
  --key-pass pass:android --out "$out_apk" "$work/aligned.apk"
echo "built $out_apk (platform api $api, build-tools $build_tools)"
