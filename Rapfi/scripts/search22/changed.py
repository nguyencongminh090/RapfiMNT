#!/usr/bin/env python3
"""SEARCH-22. The searches that differ between two results.txt files of `compare search`.

Usage: scripts/search22/changed.py BASE_RUN/results.txt NEW_RUN/results.txt

Prints every search with other nodes, value or PV, and the claims that fallback adds to base or drops
in it, counted in the first run. A changed search without such a claim has another cause. A claim that
leaves the search as it was is normal: the node was cut off anyway.
"""
import sys

RULES = ("Freestyle", "Standard", "Renju")


def read(path):
    rows = {}
    for line in open(path):
        rule, index, nodes, added, dropped, *rest = line.split()
        rows[int(rule), int(index)] = int(nodes), int(added), int(dropped), rest[:1], rest[1:]
    return rows


def main(base, new):
    base, new = read(base), read(new)
    assert base.keys() == new.keys()
    for rule, name in enumerate(RULES):
        keys = [k for k in base if k[0] == rule]
        if not keys:
            continue
        total = [sum(side[k][0] for k in keys) for side in (base, new)]
        print(f"{name}: {len(keys)} searches, {total[0]} and {total[1]} nodes")
        changed, claimed = set(), set()
        for k in keys:
            (nodes, added, dropped, value, pv), other = base[k], new[k]
            if added or dropped:
                claimed.add(k)
            if (nodes, value, pv) != (other[0], other[3], other[4]):
                changed.add(k)
                print(f"  {k[1]}: nodes {nodes} -> {other[0]}, value {' '.join(value)} -> {' '.join(other[3])}, "
                      f"move {' '.join(pv[:1])} -> {' '.join(other[4][:1])}, "
                      f"PV {'same' if pv == other[4] else 'differs'}, claims added {added} dropped {dropped}")
        print(f"  {len(changed)} changed, {len(claimed)} with an added or dropped claim. "
              f"Changed without a claim: {sorted(k[1] for k in changed - claimed) or 'none'}. "
              f"Claim without a change: {sorted(k[1] for k in claimed - changed) or 'none'}")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
