#!/usr/bin/env bash
# Only for the two disassembled PERF-18 builds. See the PERF-16 digest and branch checks.
set -euo pipefail
d=$(realpath "${PERF18_DIR:-build/perf18}")/gates
sed -e 's/005e5e6f1031/41fb5e0d5f91/;s/0x16a310/0x16ab10/' \
    -e 's/3be5736f8e62/ecb4885d21e6/;s/0x16ba00, 121/0x16a920, 118/' \
    -e 's/662e0f1f840000000000/660f1f840000000000/;s/4939da7587/4d39e3758a/' \
    scripts/perf16/placement.py > "$d/placement.py"
PYTHONPATH="$PWD/scripts/perf16" taskset -c "${CPU:-2}" python3 "$d/placement.py" "$d" "$@"
