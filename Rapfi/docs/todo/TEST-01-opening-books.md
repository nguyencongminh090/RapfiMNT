# TEST-01 — Import and validate Momoku opening books

**Status:** done 2026-12-26

**Class:** C (offline test tooling)

**Suggested Codex effort** · Medium

[Execution guide](../instruction/TEST-01-opening-books.md) · [Momoku source and reuse steps](../notes/2026-12-26-momoku-reuse.md)

## Scope

Read the ten [Momoku opening books](https://github.com/mglyn/momoku/tree/ec762459468a8b76e6039a806317c781e4e791c3/bench/openings)
directly from the pinned checkout. Copy and adapt the JSON validator,
symmetry key and Rapfi process driver into `Rapfi/scripts/`. Generate
reproducible, rule-specific schedules for
[TEST-02](TEST-02-paired-sprt.md). Keep the short time control (STC)
screening set separate from the long time control (LTC) validation set.
Report deliberately unbalanced (UHO) openings separately.

The reference inventory is five families of 2,048 STC and 1,024 LTC records
each, all 15×15. Verify this locally with Rapfi. Take an explicit source
directory and write generated data under `build/`. Record provenance and
redistribution terms before considering checked-in data.

## Tests to write before implementation

| Proposed function | Test cases |
|---|---|
| `readBook` | `readBook_pinnedFamily_preservesSourceIds`, `readBook_unknownRule_rejectsRecord` |
| `replayOpening` | `replayOpening_asymmetricMoves_preservesCoordinatesAndTurn`, `replayOpening_occupiedOrOffBoard_rejectsMove`, `replayOpening_forbiddenBlackMove_rejectsRenjuRecord` |
| `positionKey` | `positionKey_pinnedSamples_matchesMomokuD4`, `positionKey_reflectionAndReorderedStones_collide`, `positionKey_changedRuleOrColors_staysDistinct` |
| Rapfi driver | `sendBoard_oddAndEvenPly_mapsOwnersRelativeToTurn`, `readReply_protocolError_reportsFailure` |
| `buildManifest` | `buildManifest_trainValidationOverlap_reportsBothIds`, `buildManifest_sameInput_isReproducible` |
| `parseScore` | `parseScore_whiteToMove_normalizesToBlack`, `parseScore_missingEval_rejectsSample`, `parseScore_explicitMate_keepsMateDistance` |

## Completion criteria

- Reconcile all 15,360 records by family and split. Report every rejection
  with file, record ID and reason. Require zero illegal or duplicate
  positions in the usable set, including cross-split symmetry matches.
- Save a manifest with source revision, file digests, stable IDs, rule,
  family, split and counts. Repeated imports must produce identical output.
- Share the tested Piskvork driver with TEST-02. Verify the importer and
  driver with tiny fixtures independently of the external checkout.
- Replay representative asymmetric openings through Rapfi for each rule.
  Verify coordinates, side to move and score handling in automated tests.
  Keep LTC results unavailable to screening and tuning.

## Results

2026-12-26. [Import command](../instruction/TEST-01-opening-books.md#reproduce-the-import).
All 10,240 STC and 5,120 LTC records passed Rapfi replay. No illegal,
terminal or duplicate positions, including across families and splits.
Each family contributed 2,048 STC and 1,024 LTC openings. UHO Freestyle
and UHO Renju each have separate schedules. All 15,360 source IDs, move
sequences and canonical keys matched Momoku. Two imports produced
byte-identical manifests and STC Freestyle schedules.

Input file, usable count / source count and SHA-256, followed by output SHA-256.

```text
stc_tune_256.json 2048 / 2048 49b8452aa2b7bee79fa3e81fd912ea3e19e8641c0c9fcfb9bbea66acbbf010b3
stc_standard_256.json 2048 / 2048 57d1826e4bd2f0fee598c6b8a507694f8a9de80e72c5676e7b7acbae5ea3991d
stc_renju_256.json 2048 / 2048 988cb52c71aec63f93f340bc2f341700801c03c0d647145b80d045e1561116c8
stc_uho_freestyle.json 2048 / 2048 fee356326da0abb8d3368d4aa036224d1e2692d420428da45b6bf77caee9279c
stc_uho_renju.json 2048 / 2048 22e130ed700caad75305131428173a14af5db73c27127f901c38050b3766e86c
ltc_validate_256.json 1024 / 1024 1d3f15a85f6d28bea491a823fe10ee7d1b90eba1d596c239196a0513260c4c9e
ltc_standard_256.json 1024 / 1024 780e220502a059110e61f0ab8b2dae8ea6108dd800279ff69e9496d259c3543b
ltc_renju_256.json 1024 / 1024 4622a61d5b37f78d20d8dc97ef993ecf730be1dbb3691f5c3d5627ba14a2aa8d
ltc_uho_freestyle.json 1024 / 1024 1669761846d435645e67b5b7a6e58a5468c763c87a5e907d4c0e1ac62d77f7ce
ltc_uho_renju.json 1024 / 1024 e3a8a58212a7019957e10375c4f88a5cac787467596155d4c46fdb3e3621fb56
manifest.json d70ca5122b18353f86a1dc613f1392709ca8b1914804e24e9cf1167d5600f68e
stc_freestyle.json d553fe4590afdf53779bb742e5735d5409cdb5f0f43e5f0c11b44a0b4311841c
```

### Verification

- 19/19 Python tests passed with both classical and mix9svq configs.
  TRACEBOARD verified asymmetric STC coordinates and the turn for both
  colors under all three rules. Only STC fixtures were searched.
- 436/436 C++ tests passed on the AVX-512 VNNI test preset. The assert
  sentinel aborted as expected. The batch replay command lives in
  `rapfi_tests` and uses Rapfi's Board patterns and forbidden-point check.
- `engine_bench.py verify` against the saved pre-task engine matched all
  ten cases. Classical AB retained `13847260 / faff749a` and network AB
  retained `3640842 / d0c6a886`. No production engine changes.

### Provenance

Adapted from mglyn/momoku `ec762459468a8b76e6039a806317c781e4e791c3`
under GPL-3.0-only, copyright 2024–2026 Momoku contributors.

- `scripts/momoku_tune.py` functions `load_match_openings_from_data` and
  `d4_canonical_key` became the reader, replay pipeline and `position_key`
  in `scripts/opening_books.py`. The key also includes size and rule.
- `scripts/openings/build_books.py` class `Rapfi` became `scripts/piskvork.py`.
  Score parsing follows Rapfi brief output. The caller controls search limits.
- `tests/test_momoku_tune.py` frozen-book checks informed the local
  `tests/test_openings.py` fixtures. Full input books remain external.
- The books combine tournament and published positions with generated
  openings. Separate redistribution rights for the underlying sources
  have not been established. Keep books, manifests and schedules local
  under `build/` and review source terms before distribution.
