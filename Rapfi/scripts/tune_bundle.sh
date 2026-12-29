#!/usr/bin/env bash
# Pack TUNE-03 for a rented machine: tune_bundle.sh <bin dir> <net dir> <shard dir> <output.tgz>
# <bin dir> holds static builds: engine-avx2, engine-avx512 (both AB_TUNING=ON) and checker.
set -euo pipefail
[[ $# == 4 ]] || { sed -n '2,3s/^# //p' "$0"; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd)
bin=$1 net=$2 shards=$3 output=$4
dir=$(mktemp -d)
trap 'rm -r "$dir"' EXIT
top=$dir/tune03
mkdir -p "$top"/{bin,net,books,scripts,tests}
for name in engine-avx2 engine-avx512 checker; do
    file "$bin/$name" | grep -q 'statically linked' || { echo "$name is not static"; exit 1; }
    cp "$bin/$name" "$top/bin/"
done
cp "$net"/config.toml "$net"/*.bin "$net"/*.lz4 "$top/net/"
cp "$root/build/openings/stc_standard.json" "$top/books/"
n=0
for book in "$shards"/*.json; do
    n=$((n + 1))
    cp "$book" "$top/books/shard_$n.json"
done
cp "$root"/scripts/{spsa,paired_match,match_game,opening_books,piskvork,sprt,host_check,pool_matches}.py \
    "$root/scripts/spsa_params.json" "$top/scripts/"
cp "$root"/tests/{test_spsa.py,spsa_parity.json} "$top/tests/"
cp "$root/scripts/tune_remote.sh" "$top/tune.sh"
chmod +x "$top/tune.sh"
(cd "$top" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum >SHA256SUMS)
tar czf "$output" -C "$dir" tune03
sha256sum "$output"
echo "$n shards, $(du -h "$output" | cut -f1)"
