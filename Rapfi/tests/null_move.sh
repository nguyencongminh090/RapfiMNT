#!/usr/bin/env bash
# SEARCH-23. Compare the step 9 fix with and without the PERF-05 reset.
# Usage from Rapfi/: bash tests/null_move.sh <corrected-engine> <cleanup-engine>
set -euo pipefail

search_earlyBreakWithoutReset_sameNodesMoveValueAndPv() {
    local engine pid line depth nodes value pv move
    local -a results=()
    for engine in "$@"; do
        depth='' nodes='' value='' pv='' move=''
        coproc ENG { "$engine" 2>&1; }
        pid=$ENG_PID
        printf '%s\n' 'START 15' 'INFO RULE 0' 'INFO THREAD_NUM 1' 'INFO PONDERING 0' \
            'INFO MAX_MEMORY 33554432' 'INFO TIMEOUT_TURN 600000' 'INFO MAX_DEPTH 15' \
            'INFO SHOW_DETAIL 2' 'BOARD' '7,7,2' '6,6,1' '5,5,2' '6,7,1' '6,8,2' 'DONE' >&"${ENG[1]}"
        # SHOW_DETAIL reports exact node counts. The brief summary rounds to thousands.
        while IFS= read -r -t 60 line <&"${ENG[0]}"; do
            case "$line" in
                'INFO DEPTH '*) depth=${line##* }; nodes='' value='' pv='' ;;
                'INFO TOTALNODES '*) nodes=${line##* } ;;
                'INFO EVAL '*) value=${line##* } ;;
                'INFO BESTLINE '*) pv=${line#INFO BESTLINE } ;;
                ERROR*|UNKNOWN*) echo "$line" >&2; break ;;
            esac
            if [[ $line =~ ^[0-9]+,[0-9]+$ ]]; then move=$line; break; fi
        done
        echo END >&"${ENG[1]}"
        wait "$pid"
        if [[ $depth != 15 || ! $nodes =~ ^[1-9][0-9]*$ || -z $value || -z $move || ${pv%% *} != "$move" ]]; then
            echo "$engine did not return a complete depth-15 result" >&2
            return 1
        fi
        results+=("$nodes $move $value $pv")
        echo "$engine ${results[-1]}"
    done
    [[ ${results[0]} == "${results[1]}" ]]
}

if [[ $# != 2 ]]; then
    echo "Usage: bash $0 <corrected-engine> <cleanup-engine>" >&2
    exit 2
fi
search_earlyBreakWithoutReset_sameNodesMoveValueAndPv "$@"
