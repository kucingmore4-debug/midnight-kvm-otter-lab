#!/usr/bin/env bash
set -u
mode="${MODE:-matrix}"
page="${EXPECTED_PAGE_SIZE:-4096}"
sdk="${TARGET_SDK:-34}"
if [ "$mode" = "soak" ]; then
  EXPECTED_PAGE_SIZE="$page" DOBBY_GROUPS=soak DOBBY_SOAK_ITERS="${SOAK_ITERS:-100000}" DOBBY_CASE_TIMEOUT_MS=900000 bash tests/run_tier_a.sh build tier-a-results || exit 1
  grep -q '"status":"pass"' tier-a-results/soak.jsonl || exit 1
  grep -q "iters=${SOAK_ITERS:-100000}" tier-a-results/soak.jsonl || exit 1
elif [ "$mode" = "stress" ]; then
  EXPECTED_PAGE_SIZE="$page" DOBBY_GROUPS=stress DOBBY_STRESS_SECONDS="${STRESS_SECONDS:-330}" DOBBY_CASE_TIMEOUT_MS=900000 bash tests/run_tier_a.sh build tier-a-results || exit 1
  grep -q '"status":"pass"' tier-a-results/stress.jsonl || exit 1
  grep -q "seconds=${STRESS_SECONDS:-330}" tier-a-results/stress.jsonl || exit 1
else
  rc=0
  EXPECTED_PAGE_SIZE="$page" bash tests/run_tier_a.sh build tier-a-results || rc=1
  bash tests/run_corpus.sh build corpus-results || rc=1
  TARGET_SDK="$sdk" bash tests/run_tier_b.sh build tier-b-results || rc=1
  exit $rc
fi
