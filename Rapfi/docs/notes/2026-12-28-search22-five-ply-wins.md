# Five-ply wins against hidden and double fours (SEARCH-22)

2026-12-28 · [Task and results](../todo/SEARCH-22-false-five-ply-wins.md) · [Original finding](2026-12-28-momoku-upstream-review.md#false-five-ply-wins-search-22)

This note covers how the corrected check works, how it was compared with the old one, and how to
repeat that.

## When the claim holds

A four-three or a double three wins in five plies unless the defender has a legal move that makes a
four right after it. The two threats share only the attack cell, so one stone cannot block both.
After a four-three only the forced block counts. The pattern counts in
[`wincheck.h`](../../game/wincheck.h) answer this with four additions:

1. A cell counts only under its strongest pattern. A double four is `B_FLEX4` and appears in none of
   the single-four counts.
2. In Renju a foul mark hides the four of a Black cell. The mark is provisional. A double three with a
   false three is legal, and then the four is a real reply.
3. White stones only take fours away from Black. So if no Black cell has a direction of `B4` or more, no
   four exists before or after White's attack. A double four within one line reads `OL` at the cell that
   makes it. The outermost four point of a line has exactly one five point, so it always reads `B4` or `B4S`.
   The review's `probe lines` found no exception in 13,210,219 lines.
4. A hidden four does not refute the attack by itself. It can be a real foul before and after it, as in
   the four forbidden corners. The attack can also break one half of a double four and leave a legal
   four. The fallback therefore plays each double three and looks at Black's fours again.

Black's four-three in Renju is still played out as before, because its three can need a forbidden four.
Neither version finds every mate in five. A position where the check gives up can still be won in
another way.

## Comparison

[`scripts/search22/`](../../scripts/search22/compare.cpp) compiles three versions into one engine and
asks all of them at every win check. One version drives the search.

- **base** is the working tree before the task.
- **narrow** has the guard for double and hidden fours.
- **fallback** adds the look after a double three. This is the version in the tree.

[`tests/mate5.h`](../../tests/mate5.h) settles every distinct claim of any version, not a sample. It keeps
its own stones and finds fives and fours itself. Only Renju legality comes from `Board`. A claim is
proven if one of its attack cells leaves no legal counter-four and wins against every legal reply.
A claim that was given up is explained only if every attack cell leaves a legal counter-four.

"Dropped" below means a claim of base that the fallback version no longer makes.

| Input | Rule | Calls with a claim | Distinct claims | Added | Dropped | Narrow loses |
|---|---|---:|---:|---:|---:|---:|
| 160 recorded positions per rule, 120,000 nodes, `SQUARE3_LINE4` | Freestyle | 306,396 | 136,847 | 0 | 0 | 0 |
| | Standard | 384,078 | 142,915 | 0 | 0 | 0 |
| | Renju | 293,114 | 152,933 | 6 | 0 | 0 |
| The same with `FULL_BOARD` | Freestyle | 311,759 | 135,817 | 0 | 0 | 0 |
| | Standard | 385,444 | 143,268 | 0 | 0 | 0 |
| | Renju | 296,357 | 157,669 | 10 | 0 | 0 |
| 12,000 seeded games per rule, sizes 5, 15, 20 and 22 | Freestyle | 11,060 | 11,060 | 0 | 0 | 0 |
| | Standard | 12,628 | 12,628 | 0 | 0 | 0 |
| | Renju | 12,763 | 12,763 | 6 | 0 | 0 |
| 2,628 wins lost by upstream's guard, 63 with a pass | Renju | 2,628 | 2,628 | 0 | 0 | 0 |
| 20,000 mutations, only double fours against a four-three | Freestyle | 4,423 | 4,423 | 0 | 1,234 | 0 |
| | Standard | 15,577 | 15,577 | 0 | 5,684 | 0 |
| 20,000 mutations, only hidden fours against a four-three | Renju | 20,000 | 20,000 | 0 | 6,797 | 0 |
| 20,000 mutations, only hidden fours against a double three | Renju | 20,000 | 20,000 | 0 | 9,870 | 10,130 |

The rows for recorded positions are the searches that follow base. The searches that follow narrow and
fallback were settled as well. They made the same claims in Freestyle and Standard. In Renju they had 4
added claims with `SQUARE3_LINE4` and 7 with `FULL_BOARD`.

Every claim of the fallback version is proven, in every run. No dropped claim had a safe attack. 6,824 of
the 23,585 dropped claims were still won within five plies by some other attack. The counts of the seeded
games include calls that ask for wins by fours only. The mutations were asked that way as well. The
results for the four-threes were the same, and no version claimed a double three.

The mutations are needed because the games and the recorded searches never separate narrow from
fallback. The last row covers the four outcomes of the fallback: the first double three is safe (6,384),
only a later one is safe (3,746), the first one frees an ordinary four (4,491), or a hidden four stays
legal after it (5,379).

Attack searches (`YXVCN` levels 2 to 4) from the same 480 positions at 60,000 nodes gave the same
picture. Levels 3 and 2 had 2 and 4 added claims in Renju, all proven, and nothing was dropped.
MCTS at 5,000 nodes per position made 47,449 claims, all shared. MCTS at level 4 made 120, all shared.
MCTS at level 3 was too slow for this set. The golden `vc3-std` covers it for Standard.

## Changed searches

Freestyle and Standard searched the same trees with base and with the final version, with both candidate
ranges. In Renju these searches differ. Positions are counted from zero.

| Input | Position | Nodes | Root value | Best move |
|---|---:|---|---|---|
| 160 recorded, `SQUARE3_LINE4` | 43 | 120,100 → 120,126 | −159 → −147 | 5,11 |
| | 49 | 120,008 → 120,105 | 431 → 435 | 11,8 |
| | 81 | 80,148 → 80,145 | −29,990 | 8,10 |
| 160 recorded, `FULL_BOARD` | 43 | 120,077 → 120,193 | −202 → −215, other PV | 5,11 |
| | 49 | 120,008 → 120,105 | 431 → 435 | 11,8 |
| | 75 | 120,166 → 120,158 | −14 | 4,7 |
| | 81 | 80,078 → 80,075 | −29,990 | 8,10 |
| | 134 | 120,110 → 120,104 | −107 | 10,11 |
| 144 STC openings, depth 16, network | 88 | 55,305 → 53,913 | −29 → −32, other PV | 7,9 |
| | 92 | 164,289 → 135,629 | 8 → −57, other PV | 5,4 |
| | 103 | 131,435 → 131,437 | −18 | 3,4 |
| 144 STC openings, depth 16, built-in evaluator | 17 | 79,450 → 79,448 | 55 | 6,4 |
| | 19 | 255,609 → 255,610 | −181 | 9,4 |
| | 20 | 455,361 → 455,358 | −55 | 5,5 |
| | 88 | 186,489 → 341,662 | −123 → −105, other PV | **10,7 → 7,9** |
| | 94 | 291,643 → 307,444 | 28 → 37, other PV | 7,6 |
| | 121 | 204,437 → 204,434 | −97 | 3,5 |
| 160 recorded, attack search level 3, 60,000 nodes | 144 | 60,010 → 60,012 | −100 | 10,9 |
| 160 recorded, attack search level 2, 60,000 nodes | 5 | 60,082 → 60,102 | −105 | 6,7 |

Every search in the table contains an added claim, and none contains a dropped one. So no change is left without
its cause. Two more searches have an added claim and stay the same. MCTS gave the same result in every search,
without an attack search and at level 4.

The openings are those of the cost run below. The tool repeats all 144 with both evaluators and both versions,
and nodes, value and move match the timed PGO builds every time. It proved the 12 added claims too.

`YXANALZ` and `YXNBEST 4` gave the same output in 287 of 288 searches (24 openings per rule, both evaluators,
100,000 nodes). The other one is `YXNBEST` with the network in Renju opening 0202, where the best move changes from 9,3 to
7,5. The tool repeats that search too. It has one added claim, which is proven, and no dropped one.

An added claim can have only one cause in the code. The forced block after White's four-three carries a foul
mark, is legal and makes no four. The old check took any legal block with a mark for a counter-four. Narrow
changes the same searches in the same way.

The new code runs rarely. In the 160 Renju searches Black's cells were scanned for hidden fours 11,407 times
in 15,423,783 win checks. The fallback never played a move there. In MCTS it was 265 scans in 1,710,248 checks,
and no fallback either.

**The fallback was never needed.** All searches of this note with the final version make 80,653,323 Renju win checks.
In none of them does a hidden four alone stop a White double three. In a search of 20,000 nodes from the
four-corner position it happens 1,086 times, but narrow and final find the win with the same tree.

## Cost

[`cost.py`](../../scripts/search22/cost.py) searches 144 STC Renju openings to depth 16 and counts only the search
itself, with the PERF-11 worker window. Base, narrow and fallback are separate PGO builds with the network
training. Every round runs all builds, one thread on CPU 2 of the i7-1165G7. The table takes the roots where
both builds search the same tree. Narrow differs from base in 3 of 144 roots with the network (9,577,253 →
9,547,203 nodes in total) and in 6 with the built-in evaluator (26,110,415 → 26,281,382). Fallback has the
trees of narrow.

First run, one binary per build, eight rounds. Changes per search node, with the range over the pairs:

| Comparison | Evaluator | Cycles | Instructions | Branch misses |
|---|---|---:|---:|---:|
| Base against itself | network | −0.54% [−2.53, +1.15] | 0.00% | −0.09% [−0.54, +0.28] |
| | built-in | −0.40% [−1.54, +2.45] | 0.00% | +0.02% [−0.22, +0.30] |
| Base → narrow | network | −0.13% [−2.02, +0.35] | +0.04% | **+5.50% [+4.94, +5.79]** |
| | built-in | +0.37% [−1.56, +3.70] | +0.15% | −0.25% [−0.34, +0.16] |
| Narrow → fallback | network | +0.56% [−0.87, +1.94] | 0.00% | −1.15% [−1.81, +0.49] |
| | built-in | −0.55% [−4.25, +2.19] | +0.03% | −0.47% [−0.86, −0.03] |

The extra misses of narrow come from code placement. To test that, `scripts/perf14/pad.py` relinked each build
at three more addresses, 16, 32 and 48 bytes further. Misses per node with the network, median of four rounds:

| Build | +0 | +16 | +32 | +48 | Mean |
|---|---:|---:|---:|---:|---:|
| Base | **17.67** | 18.90 | 18.67 | 18.64 | 18.47 |
| Narrow | 18.63 | 18.65 | **17.60** | 18.73 | 18.40 |
| Fallback | 18.52 | 18.91 | **17.86** | 18.86 | 18.54 |

Each build has one layout with about 5% fewer misses. In base it happens to be the original one. In all three
it is the layout where `Accumulator::move<VQMapping>` starts 16 bytes into a 64-byte line.
[PERF-14](2026-12-28-perf14-branch-misses.md) traced the same effect to the pooling loop of that function.
The means over the four layouts agree:

| Comparison, mean of four layouts | Evaluator | Cycles | Instructions | Branch misses |
|---|---|---:|---:|---:|
| Base → narrow | network | +0.33% [−0.60, +1.81] | +0.04% | −0.29% [−0.62, +0.46] |
| | built-in | 0.00% [−1.01, +1.01] | +0.15% | −0.26% [−0.31, −0.20] |
| Narrow → fallback | network | −0.26% [−1.70, +0.82] | 0.00% | +0.68% [−0.31, +1.04] |
| | built-in | −0.07% [−0.12, +0.43] | +0.03% | +0.62% [+0.59, +0.90] |
| Base → fallback | network | +0.04% [−0.19, +0.32] | +0.04% | +0.39% [+0.12, +0.47] |
| | built-in | −0.02% [−1.06, +0.84] | +0.18% | +0.35% [+0.28, +0.66] |

Reading of the two tables:

- **Cycles:** no cost shown, neither for narrow nor for the fallback.
- **Instructions:** they repeat exactly, so the small rise is real. It is 0.04% with the network and 0.18% with
  the built-in evaluator. The fallback's own share is 0.00% and 0.03%. It never ran in these searches (see
  above), so that share is other machine code around the same work. The cost of a running fallback is not
  measured.
- **Branch misses:** three ranges in the last table lie above zero, up to +0.62% for the fallback with the
  built-in evaluator. Every round repeats the same four layouts, so these ranges leave out the spread between
  layouts. The four layouts of the built-in fallback build alone span 1.8% (10.61 to 10.81 per node). The
  steps are smaller than that, so they are not evidence of a cost.

## Reproduce

Every block starts in `Rapfi/`. Both build scripts copy the tree first. If `game/wincheck.h` has changed since,
`base.patch` and `narrow.patch` may need an update.

The comparison with the oracle:

```sh
export CMAKE_BUILD_PARALLEL_LEVEL=6
o=$PWD/build/five-ply; scripts/search22/build.sh $o/tool; mkdir $o/run
python3 scripts/search22/test_compare.py $o/tool/b/compare
cp build/yixin-net/{*.lz4,*.bin} $o/run/
sed 's/^default_thread_num = .*/default_thread_num = 1/; s/^coord_conversion_mode = .*/coord_conversion_mode = "none"/' \
    build/yixin-net/config.toml > $o/run/config.toml
xz -dc docs/notes/2026-12-28-search22-lost-wins.txt.xz > $o/run/lost-wins.txt
cp scripts/search22/seeds.txt docs/notes/2026-12-28-momoku-upstream-review/*positions.txt $o/run/
cd $o/run; t=$o/tool/b/compare
$t check positions.txt seeds.txt lost-wins.txt
$t search base 120000 s3 recorded_positions.txt      # also narrow, fallback, and full for s3
$t games 3000
$t mutate 20000 positions.txt seeds.txt
VCN=4 $t search base 60000 s3 recorded_positions.txt # levels 4, 3 and 2
NBEST=4 MEMORY_MB=64 $t search base 100000 full FILE # like YXNBEST 4
```

Require exit status zero and all three failure counts on the last line to be zero. If a mutation
path falls short of its requested count, the tool reports it on stderr and exits 1 after checking
the other paths. Search records distinguish board sizes even with identical stones. A search writes
`results.txt`, and `scripts/search22/changed.py` compares two of them. For MCTS take `config_mcts.toml` with the
same two changes, `MEMORY_MB=256`, and 5,000 nodes.

The tests against the version before the task, against narrow and against 42 broken variants. `BUILD` is a
finished test build of the tree (`BUILD_TESTS=ON`, `ENABLE_LTO=OFF`):

```sh
scripts/search22/variants.py BUILD $o/variants
```

The builds, the cost and the match. The machine has to be idle for the last two:

```sh
scripts/search22/pgo.sh $o/pgo build/yixin-net
p=$o/pgo; e=build/x64-clang-AVX512VNNI-pgo-use/pbrain-rapfi
scripts/search22/cost.py run $o/cost $o/run 8 base=$p/w-base/$e again=$p/w-base/$e narrow=$p/w-narrow/$e fallback=$p/w-fallback/$e
scripts/search22/cost.py report $o/cost base:again base:narrow narrow:fallback
builds=; for n in "" 1 2 3; do for v in base narrow fallback; do
    builds+=" $v$n=$p/$([ -z "$n" ] && echo w-$v/$e || echo pad-$v/bin/pad0$n)"; done; done
scripts/search22/cost.py run $o/layouts $o/run 4 $builds
scripts/search22/cost.py report $o/layouts base,base1,base2,base3:narrow,narrow1,narrow2,narrow3
DEPTH=16 $o/tool/b/compare search base 0 s3 $o/cost/positions.txt    # in $o/run, or in an empty directory
python3 scripts/paired_match.py run --output $o/match --book build/openings/stc_renju.json --checker BUILD/rapfi_tests \
    --base $p/base/$e --candidate $p/fallback/$e --config build/yixin-net/config.toml --seed 23 --workers 3 \
    --threads 1 --memory-mb 128 --turn-ms 100 --grace-ms 5000 --draw-ply 225 --elo0 -20 --elo1 0 \
    --alpha .05 --beta .05 --min-pairs 32 --max-pairs 2000
python3 scripts/paired_match.py replay --output $o/match --checker BUILD/rapfi_tests
scripts/search22/turns.py $o/match 350
```

The engines measured above were built by the same steps one by one, before `pgo.sh` existed. Later the script was run
for narrow. That engine has both `BENCH` signatures and the node totals of the cost run.

`2026-12-28-search22-lost-wins.txt.xz` holds the 2,628 Renju positions in which upstream's guard gives up a
proven win. They come from the review's searches on the sources before SEARCH-23, which this task repeated.
On the current tree the same searches lose 2,576 proven wins to that guard.

## Limits

- The oracle takes Renju legality from `Board::checkForbiddenPoint`. A mistake there would stay unseen.
- The comparison asks whether a claim is true and whether an old claim survived. It does not look for other
  mates in five that no version claims.
- MCTS with an attack search at level 3 ran only through the golden `vc3-std`, in Standard.
- The numbers are for the tree before the task plus this change. PERF-17 entered the shared tree later. The
  comparison and the searches were repeated with it and stayed the same. Cost and match were not repeated.
