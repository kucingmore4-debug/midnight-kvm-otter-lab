#!/usr/bin/env bash
set -euo pipefail
build_dir="${1:?build dir required}"
abi="${2:?abi required}"
out_dir="${3:?output dir required}"
case "$abi" in
  arm64-v8a|armeabi-v7a|x86_64) ;;
  *) echo "unsupported abi: $abi" >&2; exit 2 ;;
esac
sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/usr/local/lib/android/sdk}}"
target_sdk="${TARGET_SDK:-35}"
min_sdk="${MIN_SDK:-26}"
platform_jar="$sdk/platforms/android-$target_sdk/android.jar"
if [ ! -f "$platform_jar" ]; then
  platform_jar=$(printf '%s\n' "$sdk"/platforms/android-*/android.jar 2>/dev/null | sort -V | tail -1)
fi
build_tools=$(ls -d "$sdk"/build-tools/* 2>/dev/null | sort -V | tail -1)
if [ -z "${platform_jar:-}" ] || [ ! -f "$platform_jar" ] || [ -z "${build_tools:-}" ]; then
  echo "Android SDK platform/build-tools not found under $sdk" >&2
  exit 1
fi
mkdir -p "$out_dir"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/app-classes" "$work/test-classes" "$work/app-dex" "$work/test-dex" "$work/lib/$abi"

libs=(
  "$build_dir/libdobby.so"
  "$build_dir/tests/libfirebase_runner.so"
  "$build_dir/tests/libfixture.so"
  "$build_dir/tests/libfixture_dep.so"
  "$build_dir/tests/libfixture_importer_a.so"
  "$build_dir/tests/libfixture_importer_b.so"
  "$build_dir/tests/libfixture_stripped.so"
)
for lib in "${libs[@]}"; do
  if [ ! -f "$lib" ]; then
    echo "missing native library: $lib" >&2
    exit 1
  fi
  cp "$lib" "$work/lib/$abi/"
done

# AndroidJUnitRunner is what Test Lab parses results from; fetch its pinned
# test-only dependencies from Google Maven / Maven Central at build time.
deps="$work/deps"
mkdir -p "$deps"
fetch() {
  curl -fL --retry 5 --retry-delay 5 -o "$deps/$1" "$2"
}
fetch runner.aar https://dl.google.com/dl/android/maven2/androidx/test/runner/1.6.2/runner-1.6.2.aar
fetch monitor.aar https://dl.google.com/dl/android/maven2/androidx/test/monitor/1.7.2/monitor-1.7.2.aar
fetch annotation.jar https://dl.google.com/dl/android/maven2/androidx/annotation/annotation/1.9.1/annotation-1.9.1.jar
fetch junit.jar https://maven-central.storage-download.googleapis.com/maven2/junit/junit/4.13.2/junit-4.13.2.jar
fetch hamcrest.jar https://maven-central.storage-download.googleapis.com/maven2/org/hamcrest/hamcrest-core/1.3/hamcrest-core-1.3.jar
fetch kotlin-stdlib.jar https://maven-central.storage-download.googleapis.com/maven2/org/jetbrains/kotlin/kotlin-stdlib/1.9.24/kotlin-stdlib-1.9.24.jar
fetch tracing.aar https://dl.google.com/dl/android/maven2/androidx/tracing/tracing/1.2.0/tracing-1.2.0.aar
fetch storage.aar https://dl.google.com/dl/android/maven2/androidx/test/services/storage/1.5.0/storage-1.5.0.aar
fetch test-annotation.aar https://dl.google.com/dl/android/maven2/androidx/test/annotation/1.0.1/annotation-1.0.1.aar
(cd "$deps" && unzip -q -o runner.aar classes.jar && mv classes.jar runner.jar)
(cd "$deps" && unzip -q -o monitor.aar classes.jar && mv classes.jar monitor.jar)
(cd "$deps" && unzip -q -o tracing.aar classes.jar && mv classes.jar tracing.jar)
(cd "$deps" && unzip -q -o storage.aar classes.jar && mv classes.jar storage.jar)
(cd "$deps" && unzip -q -o test-annotation.aar classes.jar && mv classes.jar test-annotation.jar)
test_cp="$deps/runner.jar:$deps/monitor.jar:$deps/annotation.jar:$deps/junit.jar:$deps/hamcrest.jar:$deps/kotlin-stdlib.jar:$deps/tracing.jar:$deps/storage.jar:$deps/test-annotation.jar"

javac -source 8 -target 8 -bootclasspath "$platform_jar" -d "$work/app-classes" \
  tests/firebase/MainActivity.java
javac -source 8 -target 8 -bootclasspath "$platform_jar" -cp "$test_cp" -d "$work/test-classes" \
  tests/firebase/TierATest.java
"$build_tools/d8" --lib "$platform_jar" --min-api "$min_sdk" --output "$work/app-dex" \
  "$work/app-classes/lab/dobby/firebase/MainActivity.class"
"$build_tools/d8" --lib "$platform_jar" --min-api "$min_sdk" --output "$work/test-dex" \
  "$work/test-classes/lab/dobby/firebase/TierATest.class" \
  "$deps/runner.jar" "$deps/monitor.jar" "$deps/annotation.jar" \
  "$deps/junit.jar" "$deps/hamcrest.jar" "$deps/kotlin-stdlib.jar" \
  "$deps/tracing.jar" "$deps/storage.jar" "$deps/test-annotation.jar"

keystore="$work/debug.keystore"
keytool -genkeypair -keystore "$keystore" -storepass android -keypass android \
  -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 \
  -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1

build_apk() {
  manifest="$1"
  dex_dir="$2"
  out_apk="$3"
  unsigned="$work/$(basename "$out_apk" .apk)-unsigned.apk"
  aligned="$work/$(basename "$out_apk" .apk)-aligned.apk"
  "$build_tools/aapt2" link -o "$unsigned" -I "$platform_jar" \
    --manifest "$manifest" \
    --min-sdk-version "$min_sdk" --target-sdk-version "$target_sdk"
  (cd "$dex_dir" && zip -q "$unsigned" classes.dex)
  (cd "$work" && zip -q -0 "$unsigned" "lib/$abi/"*.so)
  "$build_tools/zipalign" -P 16 -f 4 "$unsigned" "$aligned"
  "$build_tools/apksigner" sign --ks "$keystore" --ks-pass pass:android \
    --key-pass pass:android --out "$out_apk" "$aligned"
  "$build_tools/apksigner" verify --verbose "$out_apk" >/dev/null
  echo "built $out_apk abi=$abi minSdk=$min_sdk targetSdk=$target_sdk"
  unzip -l "$out_apk" | grep -E 'classes.dex|lib/.*\.so' || true
}

build_apk tests/firebase/AndroidManifest.xml "$work/app-dex" "$out_dir/dobby-firebase-app-$abi.apk"
build_apk tests/firebase/AndroidTestManifest.xml "$work/test-dex" "$out_dir/dobby-firebase-test-$abi.apk"
