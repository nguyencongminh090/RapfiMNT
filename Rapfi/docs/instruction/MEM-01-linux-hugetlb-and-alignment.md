# MEM-01 — execution guidance

Task: `docs/todo/MEM-01-linux-hugetlb-and-alignment.md`.

## Approach (recommended order)

1. **Read V3_PTR's reference notes before coding** (`Rapfi_V3_PTR/dev/rapfi/Rapfi/docs/todo/MEM-01-hugetlb-large-pages.md` and `MEM-07-hugetlb-registry-static-init-order.md`) for exact Linux `mmap`/`MAP_HUGETLB` edge cases (do NOT copy any WALL/Portal code).
2. **Avoid the `MEM-07` static-init-order trap from day 1:**
   - Do NOT store the `MAP_HUGETLB` pointer→size map as a namespace-scope global `std::unordered_map`! Under LTO, global `TT` or `WeightRegistry` destructors can run after a namespace-scope map is destroyed, crashing on exit.
   - Use a **Meyer's singleton** (`static HugetlbRegistry &registry() { static auto *r = new HugetlbRegistry(); return *r; }` — intentionally leaked or guarded so teardown after `main()` never touches a destroyed mutex/map), protected by a `std::mutex`.
3. **Check `alignedFree` symmetry:**
   - Confirm every caller of `alignedLargePageAlloc` (including `LargePagePtr` / `make_unique_large_page` in `core/platform.h`, `HashTable` in `search/hashtable.cpp`) releases memory through the matching free function (`alignedLargePageFree` or `alignedFree`). Check whether `alignedFree` is called on BOTH normal and large-page allocations — if so, `alignedFree` must check the `HugetlbRegistry` (fast empty-flag atomic check before locking the mutex so normal frees pay zero mutex overhead!).
4. **Alignment hygiene:**
   - Add `inline constexpr size_t CacheLineSize = 64;` in `MemAlloc` (`core/platform.h`), apply `alignas(MemAlloc::CacheLineSize)` to `TTBucket` and `SearchThread`, and verify `std::make_unique<SearchThread>` uses C++17 over-aligned `operator new` cleanly on Clang/GCC.
5. **Write tests first**, register in `CMakeLists.txt` (`TEST_DRIVER_SOURCES`) and `tests/testmain.cpp`.

## Pitfalls

- **`MAP_HUGETLB` rounding:** `mmap` with `MAP_HUGETLB` fails with `EINVAL` if `size` is not a multiple of 2 MiB (`2 << 20`). Always round `allocSize = (size + HugePageSize - 1) & ~(HugePageSize - 1)` and store `allocSize` (not original `size`) for `munmap`.
- **Small allocations:** Don't burn a 2 MiB huge page for a tiny `< 1 MiB` request if `alignedLargePageAlloc` is ever called for small sizes — only try `MAP_HUGETLB` when `size >= 1 << 20` (1 MiB) or match V3_PTR's threshold.
- **LTO destruction order:** Test clean exit of `echo BENCH | ./pbrain-rapfi` AND `mix9svq` `BENCH` on a Clang **LTO + PGO** build (not just non-LTO Debug!) — `MEM-07` only reproduced under LTO!
- **Protocol message spam:** Ensure `MESSAGE Large page memory allocation enabled.` does NOT break Piskvork/Yixin parsers or spam on every weight load (check `Config::GeneralCfg.messageMode != MsgMode::NONE` and match existing Windows message behaviour).

## Do not touch

- `HashTable::probe()` / `store()` logic (V3_PTR `MEM-02` measured conditional generation writes as null).
- Windows / macOS / Emscripten paths in `core/platform.cpp`.

## Definition of done

1. All unit tests pass with asserts live (`--check-asserts-live`), ASan clean.
2. Clean exit (no crash in destructors) under Clang ThinLTO + PGO on both built-in and `mix9svq` `BENCH`.
3. Built-in `BENCH` (`17621937 / 8c1f72e5`) and `mix9svq` `BENCH` (`4587838 / 4447fd06`) bit-identical.
