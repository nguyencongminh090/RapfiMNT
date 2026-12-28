#!/usr/bin/env bash
# TEST-03 and TEST-04: color-paired match, RapfiMNT (candidate) against the Momoku engine (base).
# Run from anywhere. Needs a built rapfi_tests (the referee) and the Rapfi binary under test.
#
# Fixed turns (TEST-03):
#   scripts/momoku_match.sh [--rule R] <new-work-dir> [pairs] [turn_ms] [seed]
# Game clock (TEST-04):
#   scripts/momoku_match.sh [--rule R] --clock-ms B [--inc-ms I] <new-work-dir> [pairs] [seed]
# Options, before the directory:
#   --rule freestyle|standard|renju   also selects the book and the networks (default standard)
#   --split ltc|stc                   TEST-01 book split (default ltc)
#   --workers N                       parallel pairs (default 4, or 1 on a game clock)
#   --grace-ms G                      default 5000 per turn, or 0 on a game clock
# Environment: MOMOKU_SRC (default ../../momoku), NET_DIR (default build/yixin-net),
#   RAPFI (default the PGO release), CHECKER (default the AVX-512 VNNI test build),
#   MOMOKU_BIN (an engine already built from MOMOKU_SRC, to use one binary in several matches)
# Exit code: 0 for a valid match, 1 for an invalid one that replays, 2 for anything else.
set -euo pipefail

die() { echo "momoku_match: $*" >&2; exit 2; }

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
RULE=standard SPLIT=ltc CLOCK_MS="" INC_MS="" WORKERS="" GRACE_MS=""
while [ $# -gt 0 ]; do
    case "$1" in
        --rule|--split|--clock-ms|--inc-ms|--workers|--grace-ms) [ $# -ge 2 ] || die "$1 needs a value" ;;&
        --rule) RULE=$2 ;;
        --split) SPLIT=$2 ;;
        --clock-ms) CLOCK_MS=$2 ;;
        --inc-ms) INC_MS=$2 ;;
        --workers) WORKERS=$2 ;;
        --grace-ms) GRACE_MS=$2 ;;
        -*) die "unknown option $1" ;;
        *) break ;;
    esac
    shift 2
done
[ $# -ge 1 ] || die "usage: $0 [options] <new-work-dir> [pairs] [turn_ms, not on a game clock] [seed]"
[ ! -e "$1" ] || die "$1 already exists"
case "$SPLIT" in ltc|stc) ;; *) die "unknown split $SPLIT" ;; esac
case "$RULE" in
    freestyle) NETWORKS=(mix9svqfreestyle_bsmix.bin.lz4) ;;
    standard) NETWORKS=(mix9svqstandard_bs15.bin.lz4) ;;
    renju) NETWORKS=(mix9svqrenju_bs15_black.bin.lz4 mix9svqrenju_bs15_white.bin.lz4) ;;
    *) die "unknown rule $RULE" ;;
esac
PAIRS=${2:-50}
if [ -n "$CLOCK_MS" ]; then
    SEED=${3:-100}
    LIMITS=(--clock-ms "$CLOCK_MS" --inc-ms "${INC_MS:-0}" --grace-ms "${GRACE_MS:-0}"
        --timeout-ms $((CLOCK_MS + ${GRACE_MS:-0} + 60000)))
    WORKERS=${WORKERS:-1}
    EXPECTED=("${NETWORKS[@]}") # The game logs of a game clock name the loaded networks.
else
    [ -z "$INC_MS" ] || die "--inc-ms needs --clock-ms"
    SEED=${4:-100}
    LIMITS=(--turn-ms "${3:-1000}" --grace-ms "${GRACE_MS:-5000}")
    WORKERS=${WORKERS:-4}
    EXPECTED=()
fi
MOMOKU_SRC=$(cd "${MOMOKU_SRC:-$ROOT/../../momoku}" && pwd)
NET_DIR=$(cd "${NET_DIR:-$ROOT/build/yixin-net}" && pwd)
RAPFI=$(realpath "${RAPFI:-$ROOT/build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi}")
CHECKER=$(realpath "${CHECKER:-$ROOT/build/x64-clang-AVX512VNNI-tests/rapfi_tests}")
mkdir -p "$1"
W=$(cd "$1" && pwd)

if [ -n "${MOMOKU_BIN:-}" ]; then
    cp "$MOMOKU_BIN" "$W/momoku.bin"
else
    # Clang for C and C++: a GCC-built lz4 does not link under Clang LTO.
    cmake -S "$MOMOKU_SRC" -B "$W/momoku-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DMOMOKU_NNUE_ISA=AVX512VNNI -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
        -DMOMOKU_ENABLE_IPO=ON >"$W/momoku-cfg.log"
    cmake --build "$W/momoku-build" >"$W/momoku-build.log"
    cp "$(cat "$W/momoku-build/engine-path-Release.txt")" "$W/momoku.bin"
fi
cp "$RAPFI" "$W/rapfi"
for name in "${NETWORKS[@]}"; do cp "$NET_DIR/$name" "$W/"; done
if [ "$RULE" = renju ]; then
    WEIGHTS="--nnue-black \"$W/${NETWORKS[0]}\" --nnue-white \"$W/${NETWORKS[1]}\""
else
    WEIGHTS="--nnue \"$W/${NETWORKS[0]}\""
fi
(cd "$W" && sha256sum momoku.bin "${NETWORKS[@]}") >"$W/momoku.sha256"
# The match plan hashes only this wrapper, so the wrapper carries the digests of the real files.
# Without a weight file Momoku silently plays with its classical evaluation.
cat >"$W/momoku.sh" <<WRAPPER
#!/bin/sh
# Ignores the runner's --config argument. SHA-256 of the files it runs:
$(sed 's/^/# /' "$W/momoku.sha256")
exec "$W/momoku.bin" --piskvork --rule $RULE $WEIGHTS --threads 1 --hash 128
WRAPPER
chmod +x "$W/momoku.sh"
sha256sum "$W/rapfi" "$W/momoku.bin" >"$W/binaries.sha256"
git -C "$MOMOKU_SRC" rev-parse HEAD >"$W/momoku-commit.txt"
printf 'START 15\nEND\n' | "$W/momoku.sh" >"$W/momoku-start.log" 2>&1 || true
for name in "${NETWORKS[@]}"; do
    grep "NNUE" "$W/momoku-start.log" | grep -qF "$name" ||
        die "Momoku did not load the network $name, see $W/momoku-start.log"
done

cd "$ROOT"
# A nonzero exit of `run` may be only a recorded game failure; the replay is the check.
python3 scripts/paired_match.py run --checker "$CHECKER" --output "$W/match" \
    --book "build/openings/${SPLIT}_$RULE.json" --base "$W/momoku.sh" --candidate "$W/rapfi" \
    --config "$NET_DIR/config.toml" --threads 1 "${LIMITS[@]}" \
    --memory-mb 128 --draw-ply 225 --workers "$WORKERS" --seed "$SEED" --min-pairs "$PAIRS" \
    --max-pairs "$PAIRS" --elo0 0 --elo1 10 >"$W/match.log" 2>&1 || true
[ -f "$W/match/report.json" ] || die "no report, see $W/match.log"
(cd "$W" && sha256sum --quiet -c momoku.sha256) || die "the Momoku files changed during the match"
# Exit 1 means that the replay agrees with an invalid run. That still gets its report.
STATUS=0
python3 scripts/paired_match.py replay --checker "$CHECKER" --output "$W/match" >"$W/replay.log" || STATUS=$?
[ "$STATUS" -le 1 ] || die "the replay does not confirm the match, see $W/replay.log"
python3 scripts/momoku_report.py match "$W/match" "${EXPECTED[@]}"
exit "$STATUS"
