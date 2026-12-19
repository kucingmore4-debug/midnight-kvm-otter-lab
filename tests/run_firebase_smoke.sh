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
timeout 600 adb shell am instrument -w -r \
  -e class lab.dobby.firebase.TierATest lab.dobby.firebase.test/androidx.test.runner.AndroidJUnitRunner \
  > "$out_dir/instrumentation.txt" 2>&1
rc=$?
cat "$out_dir/instrumentation.txt"
adb logcat -d -s DobbyFirebase > "$out_dir/logcat.txt" 2>/dev/null || true
cat "$out_dir/logcat.txt"
if [ $rc -ne 0 ]; then
  echo "am instrument failed rc=$rc" >&2
  exit $rc
fi
grep -q '"selected":46' "$out_dir/instrumentation.txt" &&
  grep -q '"pass":46' "$out_dir/instrumentation.txt" &&
  grep -q '"fail":0' "$out_dir/instrumentation.txt" &&
  grep -q '"crash":0' "$out_dir/instrumentation.txt"
