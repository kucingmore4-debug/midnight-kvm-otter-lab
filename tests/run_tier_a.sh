#!/usr/bin/env bash
set -u

build_dir="${1:?build dir required}"
out_dir="${2:-tier-a-results}"
mkdir -p "$out_dir"
remote=/data/local/tmp/dobby-tests

adb shell "rm -rf $remote && mkdir -p $remote"
adb push "$build_dir/libdobby.so" "$remote/"
adb push "$build_dir/tests/dobby_tests" "$remote/"
adb push "$build_dir/tests/libfixture.so" "$remote/"
adb push "$build_dir/tests/libfixture_dep.so" "$remote/"
adb push "$build_dir/tests/libfixture_importer_a.so" "$remote/"
adb push "$build_dir/tests/libfixture_importer_b.so" "$remote/"
adb push "$build_dir/tests/libfixture_stripped.so" "$remote/"
adb shell "chmod 755 $remote/dobby_tests"
adb shell getprop ro.build.version.sdk > "$out_dir/api.txt"
adb shell getprop ro.product.cpu.abi > "$out_dir/abi.txt"
adb shell getconf PAGE_SIZE > "$out_dir/page_size.txt" || true
if [ -n "${EXPECTED_PAGE_SIZE:-}" ]; then
  actual_page_size=$(tr -d '\r\n' < "$out_dir/page_size.txt")
  if [ "$actual_page_size" != "$EXPECTED_PAGE_SIZE" ]; then
    echo "page size $actual_page_size != expected $EXPECTED_PAGE_SIZE" >&2
    adb logcat -d > "$out_dir/logcat.txt" 2>/dev/null || true
    exit 1
  fi
fi

groups="${DOBBY_GROUPS:-hook instrument destroy codepatch plt resolver near patch module_memory stress soak}"
overall=0
for group in $groups; do
  echo "=== group $group ==="
  remote_env="LD_LIBRARY_PATH=."
  for name in DOBBY_SOAK_ITERS DOBBY_STRESS_SECONDS DOBBY_CASE_TIMEOUT_MS; do
    value="${!name:-}"
    if [ -n "$value" ]; then
      case "$value" in *[!0-9]*) echo "invalid $name=$value" >&2; exit 2;; esac
      remote_env="$remote_env $name=$value"
    fi
  done
  adb shell "cd $remote && $remote_env ./dobby_tests --group $group" > "$out_dir/$group.jsonl" 2> "$out_dir/$group.stderr"
  rc=$?
  cat "$out_dir/$group.jsonl"
  if [ -s "$out_dir/$group.stderr" ]; then
    cat "$out_dir/$group.stderr" >&2
  fi
  if [ $rc -ne 0 ]; then
    echo "group $group failed rc=$rc" >&2
    overall=1
  fi
  if ! grep -q '"event":"run_end"' "$out_dir/$group.jsonl"; then
    echo "group $group missing run_end" >&2
    overall=1
  fi
done

adb logcat -d > "$out_dir/logcat.txt" 2>/dev/null || true
exit $overall
