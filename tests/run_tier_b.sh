#!/usr/bin/env bash
set -u
build_dir="${1:?build dir required}"
out_dir="${2:-tier-b-results}"
mkdir -p "$out_dir"
if ! bash scripts/build_tier_b.sh "$build_dir" "$out_dir/tierb.apk" > "$out_dir/build.log" 2>&1; then
  cat "$out_dir/build.log" >&2
  exit 1
fi
cat "$out_dir/build.log"
adb install -r "$out_dir/tierb.apk" > "$out_dir/install.log" 2>&1 || {
  cat "$out_dir/install.log" >&2
  exit 1
}
adb shell am force-stop lab.dobby.tierb >/dev/null 2>&1 || true
adb shell am start -W -n lab.dobby.tierb/.MainActivity > "$out_dir/start.log" 2>&1
result=""
for i in $(seq 1 30); do
  result=$(adb shell run-as lab.dobby.tierb cat files/result.txt 2>/dev/null | tr -d '\r')
  if [ -n "$result" ]; then
    break
  fi
  sleep 1
done
printf '%s\n' "$result" > "$out_dir/result.txt"
cat "$out_dir/result.txt"
adb logcat -d -s DobbyTierB > "$out_dir/logcat.txt" 2>/dev/null || true
grep -q '^RESULT PASS$' "$out_dir/result.txt"
