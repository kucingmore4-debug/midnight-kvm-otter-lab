#!/usr/bin/env bash
set -u
apk_dir="${1:?apk dir required}"
abi="${2:-x86_64}"
out_dir="${3:-firebase-smoke-results}"
mkdir -p "$out_dir"
adb install -r "$apk_dir/dobby-firebase-app-$abi.apk" > "$out_dir/install-app.log" 2>&1 || {
  cat "$out_dir/install-app.log" >&2
  exit 1
}
adb install -r "$apk_dir/dobby-firebase-test-$abi.apk" > "$out_dir/install-test.log" 2>&1 || {
  cat "$out_dir/install-test.log" >&2
  exit 1
}
adb shell getprop ro.product.cpu.abi > "$out_dir/abi.txt" || true
adb shell getprop ro.build.version.sdk > "$out_dir/api.txt" || true
adb shell getconf PAGE_SIZE > "$out_dir/page_size.txt" || true
adb logcat -c || true
timeout 600 adb shell am instrument -w -r \
  -e class lab.dobby.firebase.TierATest \
  lab.dobby.firebase.test/androidx.test.runner.AndroidJUnitRunner \
  > "$out_dir/instrumentation.txt" 2>&1 &
instrument_pid=$!
elapsed=0
while kill -0 "$instrument_pid" 2>/dev/null; do
  sleep 15
  elapsed=$((elapsed + 15))
  adb logcat -d -s DobbyFirebase > "$out_dir/logcat.txt" 2>/dev/null || true
  echo "instrumentation running ${elapsed}s; logcat lines: $(wc -l < "$out_dir/logcat.txt")"
  tail -n 5 "$out_dir/logcat.txt" || true
  adb logcat -d -s AndroidRuntime > "$out_dir/android-runtime.txt" 2>/dev/null || true
  if grep -q "FATAL EXCEPTION" "$out_dir/android-runtime.txt"; then
    echo "instrumentation process crashed; stopping early" >&2
    cat "$out_dir/android-runtime.txt" >&2
    kill "$instrument_pid" 2>/dev/null || true
    break
  fi
done
wait "$instrument_pid"
rc=$?
cat "$out_dir/instrumentation.txt"
adb logcat -d -s DobbyFirebase > "$out_dir/logcat.txt" 2>/dev/null || true
adb logcat -d > "$out_dir/logcat-full.txt" 2>/dev/null || true
cat "$out_dir/logcat.txt"
if [ $rc -ne 0 ]; then
  echo "am instrument failed rc=$rc" >&2
  grep -iE "dobby|firebase|AndroidRuntime|FATAL|linker|dlopen" "$out_dir/logcat-full.txt" | tail -n 80 >&2 || true
  exit $rc
fi
cat "$out_dir/instrumentation.txt" "$out_dir/logcat.txt" > "$out_dir/combined.txt"
grep -q '"selected":46' "$out_dir/combined.txt" &&
  grep -q '"pass":46' "$out_dir/combined.txt" &&
  grep -q '"fail":0' "$out_dir/combined.txt" &&
  grep -q '"crash":0' "$out_dir/combined.txt"
