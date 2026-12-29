# TT-02 — Shared transposition table words

[Task and verification](../todo/TT-02-atomic-entries.md) · [Execution guide](../instruction/TT-02-atomic-entries.md)

## Class A audit before implementation · 2026-12-26

### Capacity and lifetime

- `ABSearcher::setMemoryLimit` gives KiB to `HashTable::resize`.
  `MCTSSearcher::setMemoryLimit` gives just the capped VCF share, keeping
  the graph separate. `ABSearcher::getMemoryLimit` reads `hashSizeKB()`,
  the integer bucket count divided by 16. Keep the one-bucket minimum,
  same-size no-op and allocation retry by halving. `firstEntry` maps
  `mulhi64(key, numBuckets)` into that array for probe, store and prefetch.
- MEM-01's `MemAlloc::alignedLargePageAlloc` returns raw storage, including
  HugeTLB/THP paths. Start a real contiguous C++17 array with placement
  new, check alignment, initialize all atomic words before use and keep
  parallel first touch. The bucket must be trivially destructible so
  `alignedLargePageFree` can end its lifetime on resize, failed load,
  successful replacement and destruction. Global TT construction must
  work before the global Engine is initialized.
- A stop only signals the workers. Serialize lifecycle operations on the
  controlling thread. Wait for `SearchEngine::waitForIdle` **before**
  changing either size or pointer (the old resize changed size first).
  `SearchEngine::clear` drains workers before `ABSearcher::clear` or
  `MCTSSearcher::clear`. Clear disjoint whole buckets and join before reuse.
  The protocol's `loadHash` commits only after validation and worker drain.
  `main` and the Gomocup loop drain workers before global teardown.
  Entry atomics cannot protect simultaneous external resize or destruction.

### Identity and layout

- AB `search` uses `Board::zobristKey()` XOR the optional
  `Hash::LCHash(skipMove)` and `Vcn::hashXor(options, vcnLevel)`.
  AB `vcfsearch` uses the board and VCN salt. Child prefetch follows
  `zobristKeyAfter` and the child level. MCTS `SimpleVCF::vcfsearch`
  uses the board with optional `VcnContext::keyXor`. The pass solver's
  `VcnPassTest::cacheProbe/cacheStore` also distinguishes the salted VC3
  key and checks its exact marker. No changes to these producers, the
  MCTS node table, Zobrist tables or `constructDBKey/toSmallestDBKey`.
- No compile-time lookup table takes an entry as its index. Assert lock-free
  4-byte atomic words, 12-byte entries, five entries plus four explicit
  bytes per aligned 64-byte bucket. The plain native record has a 32-bit
  XOR key, signed 16-bit value and eval, 16-bit flags (PV 15, bound 14–13,
  move 9–0), depth byte and generation byte. Move + 1 maps PASS to 0,
  NONE to 1 and the maximum playable coordinate to a code below 1024.
  Adding 20 maps depths −19…235 to codes 1…255. Depth byte zero is always empty,
  even for a zero tag. Keep ply conversion at the probe/store boundary.

### Derived state and consistency

- Adapt Momoku ec762459 `src/tt.cpp`'s three relaxed atomic loads and
  stores. Use a plain snapshot for decoding and for each replacement
  candidate. Match the low 32 bits against key XOR both payload words.
  The words are individually race-free. A reader can see different
  writers' words, including after stores finish. XOR rejects many mixes,
  but equal XOR deltas can cancel, and different positions can share
  bucket and tag. There is no 96-bit consistency or ordering guarantee.
- On every hit recompute the key for the refreshed local snapshot and
  publish it. A concurrent newer store may win, lose to the older snapshot
  or leave a mixed entry. Never XOR against a second read of live data.
  No same-generation suppression, locks or change to search policy.
- `ABSearcher::searchMain` advances generation before `runOnAllThreads`.
  MCTS does not advance it. Use an atomic generation for overlap with
  protocol `showHashUsage` and `dumpHash` during stop. Sample once per
  operation. Keep modulo-256 age, first minimum of depth byte minus age,
  deep non-exact protection and occupied matching move inheritance.
  `hashUsage` counts current, occupied slots in the first max(1, N/1024)
  buckets. Clear and resize reset generation. No secondary cache, board
  bitboard, history or reduction table needs rebuilding.
- VER 001 remains an LZ4 frame with the 32-byte magic, native size_t count,
  one generation byte and explicit plain buckets including padding. Keep
  native byte order and ABI. Never serialize atomic objects. Validate the
  header, allocation bounds, every bucket, exact payload length and LZ4
  footer into separately owned storage before commit. This temporarily
  needs both allocations. Failure keeps the old size, generation and data.
  A live dump has the same per-word consistency as a probe.
