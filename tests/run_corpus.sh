#!/usr/bin/env bash
set -u
build_dir="${1:?build dir required}"
out_dir="${2:-corpus-results}"
mkdir -p "$out_dir"
remote=/data/local/tmp/dobby-tests
adb shell "mkdir -p $remote"
adb push "$build_dir/libdobby.so" "$remote/" >/dev/null
adb push "$build_dir/tests/dobby_corpus" "$remote/" >/dev/null
adb shell "chmod 755 $remote/dobby_corpus"
overall=0
for lib in libc.so libm.so libdl.so liblog.so; do
  echo "=== corpus $lib ==="
  if ! adb pull "/system/lib64/$lib" "$out_dir/$lib" >/dev/null 2>&1; then
    echo "cannot pull $lib" >&2
    overall=1
    continue
  fi
  python3 scripts/elf_symbols.py "$out_dir/$lib" > "$out_dir/$lib.symbols.tsv"
  cut -f1 "$out_dir/$lib.symbols.tsv" > "$out_dir/$lib.names"
  adb push "$out_dir/$lib.names" "$remote/$lib.names" >/dev/null
  adb shell "cd $remote && LD_LIBRARY_PATH=. ./dobby_corpus resolve $lib $lib.names" \
    > "$out_dir/$lib.resolved.tsv" 2> "$out_dir/$lib.resolve.stderr"
  if [ $? -ne 0 ]; then
    cat "$out_dir/$lib.resolve.stderr" >&2
    overall=1
    continue
  fi
  load_start=$(python3 scripts/elf_symbols.py --load-start "$out_dir/$lib")
  python3 - "$out_dir/$lib.symbols.tsv" "$out_dir/$lib.resolved.tsv" "$lib" "$load_start" <<'PY'
import sys
expected = {}
sym_types = {}
for line in open(sys.argv[1]):
    name, value, size, sym_type = line.rstrip("\n").split("\t")
    expected[name] = int(value, 16) - int(sys.argv[4], 16)
    sym_types[name] = int(sym_type)
resolved = {}
for line in open(sys.argv[2]):
    parts = line.rstrip("\n").split("\t")
    if len(parts) == 2:
        resolved[parts[0]] = None if parts[1] == "NULL" else int(parts[1], 16)
mismatch = []
missing = []
for name, value in expected.items():
    got = resolved.get(name)
    if got is None:
        missing.append(name)
    elif got != value and sym_types.get(name) != 10:
        # GNU_IFUNC symbols resolve to the selected implementation, not
        # the resolver address recorded in dynsym.
        mismatch.append((name, value, got))
print(f"corpus {sys.argv[3]}: symbols={len(expected)} mismatch={len(mismatch)} missing={len(missing)}")
for name, value, got in mismatch[:20]:
    print(f"  mismatch {name}: expected {value:x} got {got:x}")
for name in missing[:20]:
    print(f"  missing {name}")
sys.exit(1 if mismatch or missing else 0)
PY
  if [ $? -ne 0 ]; then
    overall=1
  fi
  # Function-only sweep list (type 2=FUNC, 10=GNU_IFUNC).
  awk -F '\t' '$4 == 2 || $4 == 10 {print $1}' "$out_dir/$lib.symbols.tsv" > "$out_dir/$lib.funcs"
  adb push "$out_dir/$lib.funcs" "$remote/$lib.funcs" >/dev/null
  for mode in hook instrument; do
    adb shell "cd $remote && LD_LIBRARY_PATH=. ./dobby_corpus sweep $lib $lib.funcs $mode" \
      > "$out_dir/$lib.sweep-$mode.txt" 2> "$out_dir/$lib.sweep-$mode.stderr"
    rc=$?
    cat "$out_dir/$lib.sweep-$mode.txt"
    if [ $rc -ne 0 ]; then
      cat "$out_dir/$lib.sweep-$mode.stderr" >&2
      overall=1
    fi
  done
done
exit $overall
