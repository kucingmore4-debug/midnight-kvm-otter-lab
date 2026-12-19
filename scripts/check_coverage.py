#!/usr/bin/env python3
import re
import sys

path = sys.argv[1]
min_line = float(sys.argv[2])
min_branch = float(sys.argv[3])
total = None
for line in open(path):
    if line.startswith("TOTAL"):
        total = line
if not total:
    raise SystemExit("coverage TOTAL row not found")
percents = [float(x) for x in re.findall(r"([0-9]+(?:\.[0-9]+)?)%", total)]
# llvm-cov columns: regions, functions, lines, branches.
if len(percents) < 4:
    raise SystemExit(f"cannot parse coverage row: {total}")
line_cov = percents[2]
branch_cov = percents[3]
print(f"coverage line={line_cov:.2f}% branch={branch_cov:.2f}% target line>={min_line} branch>={min_branch}")
if line_cov < min_line or branch_cov < min_branch:
    raise SystemExit("coverage below target")
