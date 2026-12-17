# MEM-01 — Linux explicit huge pages (`MAP_HUGETLB` for TT & 18 MiB `VQMapping`) and cache-line alignment hygiene

**Status:** done (2026-12-17)
**Class:** C (allocator plumbing & type alignment hygiene). Allocation strategy and alignment assertions only; **must remain 100% bit-identical** on built-in `BENCH` (`17621937 / 8c1f72e5`) and `mix9svq` `BENCH` (`4587838 / 4447fd06`).

Audit reference: [`docs/audit/2026-12-17-deep-performance-research.md`](../audit/2026-12-17-deep-performance-research.md); sibling reference: `Rapfi_V3_PTR/dev/rapfi/Rapfi/docs/todo/MEM-01-hugetlb-large-pages.md`, `MEM-04`, `MEM-05`, `MEM-07`.

## Decision note (what / expected / how measured)

- **What:**
  1. **Port V3_PTR `MEM-01` + `MEM-07` (`core/platform.cpp`, `core/platform.h`):** On Linux, `MemAlloc::alignedLargePageAlloc()` currently calls `alignedAlloc(2MB, size)` + `madvise(MADV_HUGEPAGE)` (best-effort THP, which fails ~73% of the time under physical memory fragmentation without reporting anything). Attempt `mmap(..., MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB, ...)` first (rounding size up to 2 MiB), track `MAP_HUGETLB` allocations in a function-local static registry (avoiding V3_PTR's `MEM-07` static-init-order crash under LTO!) so `alignedFree()` calls `munmap` cleanly, and fall back to `alignedAlloc(2MB, size) + madvise(MADV_HUGEPAGE)` when no hugetlb pool is reserved. Print `MESSAGE Large page memory allocation enabled.` once when `MAP_HUGETLB` succeeds (matching Windows behaviour).
  2. **Why this is even bigger on V2 than V3_PTR:** `perf stat` measured **2.92M `dTLB-load-misses`** on `mix9svq` AB (50× Classical!) and **2.47M** on MCTS 4T. In V2, BOTH `HashTable` (32–256 MiB) AND `MixWeightLoader::load` (`make_unique_large_page<Weight<VQMapping>>()`, **18 MiB** = 4,608 4 KB pages vs **9** 2 MiB huge pages!) go through `alignedLargePageAlloc()`.
  3. **Port V3_PTR `MEM-04` & `MEM-05` (`search/searchthread.h`, `search/hashtable.cpp`, `core/platform.h`):** Add `alignas(MemAlloc::CacheLineSize)` to `SearchThread` and `TTBucket`, unify scattered `64` constants into `MemAlloc::CacheLineSize`, add `static_assert`s on `alignof(TTBucket)` / `sizeof(TTBucket)` and a runtime alignment check on the allocated TT pointer.
- **Expected:** On Linux hosts with reserved `nr_hugepages`, dTLB page-walk cost drops from ~2–3% to ~0.1% on both `VQMapping` and large TT; zero regression when `nr_hugepages == 0` (graceful fallback).
- **How measured:** `perf stat -e cycles:u,dTLB-load-misses:u,dtlb_load_misses.walk_active:u` on `mix9svq` AB `BENCH` and large-TT (64–256 MiB) searches with/without reserved hugepages; unit tests + ASan clean on alloc/free/fallback paths.

## Scope

- `core/platform.h`, `core/platform.cpp` — `CacheLineSize`, `MAP_HUGETLB` + safe function-local registry + fallback in `alignedLargePageAlloc` / `alignedFree`
- `search/hashtable.cpp` — `alignas(MemAlloc::CacheLineSize)` on `TTBucket` + `static_assert`s + pointer alignment assert
- `search/searchthread.h` — `alignas(MemAlloc::CacheLineSize)` on `SearchThread` + `static_assert`
- `tests/` — new memory/alignment test file registered in `CMakeLists.txt` & `tests/testmain.cpp`

## Function → test-case list (write before code)

`MemAlloc::alignedLargePageAlloc` / `MemAlloc::alignedLargePageFree` / `make_unique_large_page`:
- `alignedLargePageAlloc_validSize_returns2MiBAlignedWritableMemoryAndFreesCleanly` — allocate (2 MiB, 4 MiB, 18 MiB), verify 2 MiB alignment on Linux (cache-line alignment everywhere), write/read across page boundaries, free cleanly (both hugetlb and fallback paths).
- `alignedLargePageAlloc_zeroSize_handledSafelyWithoutCrash` — boundary check (`size == 0` handled safely without crash, `alignedLargePageFree(nullptr)` is a safe no-op).
- `alignedLargePageAlloc_multipleLiveAllocations_registryTracksAndFreesIndependently` — allocate 3 blocks of varying sizes (4 KB sub-threshold, 2 MiB, 18 MiB), verify distinct patterns survive non-LIFO frees, plus repeated alloc/free round-trips with zero leaks under ASan.
- `alignedLargePageAlloc_oversizedAndSubThreshold_fallsBackAndMaintainsAlignment` — 512 MiB fallback succeeds without returning null; sub-1 MiB and sub-cache-line requests (`1 B`, `64 B`, `4 KiB`, `64 KiB`, `512 KiB`) stay cache-line aligned (2 MiB aligned on Linux) and writable.
- `makeUniqueLargePage_largeNonTrivialObject_constructsAlignedAndRunsDestructor` — verifies `LargePagePtr` / `make_unique_large_page` (used by 18 MiB `VQMapping` weight loader) aligns to 2 MiB on Linux, constructs in place, and invokes the destructor before releasing via `alignedLargePageFree`.

`TTBucket` & `SearchThread` alignment:
- `ttBucket_typeLayout_alignedToAndDividesCacheLineSize` — compile-time `static_assert`s in `search/hashtable.cpp` (`alignof(TTBucket) == MemAlloc::CacheLineSize`, `sizeof(TTBucket) == MemAlloc::CacheLineSize`, exact padding sum) plus runtime `HashTable::hashSizeKB()` and `dump()`/`load()` round-trip verification.
- `hashTable_resize_bucketsLandOnCacheLineBoundary` — resizes an isolated `HashTable` across `{1, 4, 64, 1024, 2048, 4096}` KiB and reloads from a dump to drive the live `assertTableIsCacheLineAligned(table)` assertions in both `resize()` and `load()`.
- `searchThread_typeAlignment_atLeastCacheLineSize` — `static_assert(alignof(SearchThread) >= MemAlloc::CacheLineSize)` and `sizeof(SearchThread) % MemAlloc::CacheLineSize == 0`, plus runtime check with 8 live threads verifying every `SearchThread*` is 64-byte aligned, no two `&th->numNodes` share a cache line, and `nodesSearched()` sums accurately.

## Verification

1. `rapfi_tests --check-asserts-live` aborts and all tests pass (including ASan build and Clang LTO release build to verify no `MEM-07` static-init-order crash).
2. Built-in `BENCH` (`17621937 / 8c1f72e5`) and `mix9svq` `BENCH` (`4587838 / 4447fd06`) bit-identical.
3. Verify fallback when `nr_hugepages == 0`, and (if hugepages can be tested) measure `dTLB-load-misses:u` before/after on `mix9svq` `BENCH`.

## Deviations from instruction

1. **Protocol announcement (`core/platform.cpp`):** Kept the Windows-symmetric once-per-process `static bool announced` + `std::printf("MESSAGE Large page memory allocation enabled.\n")` instead of checking `Config::GeneralCfg.messageMode`. `Search::TT` invokes `alignedLargePageAlloc()` during global static initialization before `main()` and before `Command::loadConfig()` parses `config.toml`; reading `Config::GeneralCfg` from `core/platform.cpp` would add both a reverse layer dependency and a cross-TU static-init-order hazard. Because the announcement is guarded by a function-local static bool, it prints at most once per process (never on repeated weight loads or TT resizes) and stays completely silent when `nr_hugepages == 0` (fallback path).
2. **`alignedFree` vs `alignedLargePageFree` symmetry (`core/platform.cpp`):** Audited every caller of `alignedLargePageAlloc` (`HashTable` in `search/hashtable.cpp`, `LargePageDeleter`/`make_unique_large_page` in `core/platform.h`); every one frees strictly through `alignedLargePageFree`, while `alignedFree` is only called on `alignedAlloc`/`alignedArrayAlloc` pointers (`eval/mixcommon.h`). Registry lookup therefore stays in `alignedLargePageFree` (matching Windows `VirtualFree`), with a constant-initialized `std::atomic<size_t> hugetlbLiveCount {0}` fast-path so fallback frees pay zero mutex overhead and never construct the immortal `HugetlbRegistry` singleton when no hugetlb pool is reserved.

## Results (2026-12-17)

### Correctness

- **Unit tests (`x64-clang-AVX512VNNI`, `-UNDEBUG`):** **360/360 passed** (+8 new tests in `tests/mem_alignment_tests.cpp`: `alignedLargePageAlloc_validSize_returns2MiBAlignedWritableMemoryAndFreesCleanly`, `alignedLargePageAlloc_zeroSize_handledSafelyWithoutCrash`, `alignedLargePageAlloc_multipleLiveAllocations_registryTracksAndFreesIndependently`, `alignedLargePageAlloc_oversizedAndSubThreshold_fallsBackAndMaintainsAlignment`, `makeUniqueLargePage_largeNonTrivialObject_constructsAlignedAndRunsDestructor`, `ttBucket_typeLayout_alignedToAndDividesCacheLineSize`, `hashTable_resize_bucketsLandOnCacheLineBoundary`, `searchThread_typeAlignment_atLeastCacheLineSize`). TDD red-green confirmed (new tests failed to compile prior to `MemAlloc::CacheLineSize` and `SearchThread` alignment changes).
- **Asserts live (`rapfi_tests --check-asserts-live`):** Aborted as expected (exit 134).
- **ASan / LSan (`-DUSE_ASAN=ON -DBUILD_TESTS=ON`):** **360/360 passed**, zero sanitizer errors and zero leaks.
- **LTO static init / teardown safety (no `MEM-07` crash):**
  - **Clang ThinLTO + PGO (`PGO_NET_DIR=build/yixin-net scripts/pgo_build.sh x64-clang-AVX512VNNI`):** built-in `BENCH` **3/3 clean exit (`rc=0`)**, `mix9svq` `BENCH` **3/3 clean exit (`rc=0`)**, zero `Large page` output when `nr_hugepages == 0`.
  - **GCC LTO (`g++`, Release, `-DENABLE_LTO=ON -DUSE_AVX512=ON -DUSE_VNNI=ON`):** built-in `BENCH` **3/3 clean exit (`rc=0`)**, `mix9svq` `BENCH` **1/1 clean exit (`rc=0`)**.
- **Regression (`BENCH` bit-identity):**
  - Built-in Classical AB `BENCH`: **Nodes `17621937`, Hash `8c1f72e5`** (bit-identical on both Clang PGO+LTO and GCC LTO).
  - `mix9svq` AB `BENCH`: **Nodes `4587838`, Hash `4447fd06`** (bit-identical on both Clang PGO+LTO and GCC LTO).

### Interleaved `perf stat` on fallback path (`nr_hugepages = 0`, Clang PGO+LTO vs post-PERF-07 baseline)

Host state during run: `HugePages_Total = 0`, `/sys/kernel/mm/transparent_hugepage/enabled = [always]` (unfragmented host, so THP covered most pages on fallback).

| Workload | Pairs | `cycles:u` (median base → MEM-01) | `instructions:u` (median base → MEM-01) | `dTLB-load-misses:u` (median) | `walk_active:u` (median) |
|---|---:|---:|---:|---:|---:|
| Classical AB `BENCH` (17.62M) | 3 | 40.605G → 38.128G | 97.049G → 97.049G (+0.000004%) | 86.7K → 75.5K | 9.80M → 7.11M (0.02% cyc) |
| `mix9svq` AB `BENCH` (4.59M) | 3 | 44.466G → 44.166G (-0.67%) | 85.340G → 85.340G (-0.000013%) | 119.3K → 113.6K | 21.12M → 19.41M (0.04% cyc) |

- **Zero regression on `nr_hugepages == 0` fallback.**
- **Reserved `nr_hugepages > 0` pool note:** `/proc/sys/vm/nr_hugepages` is root-owned (`0644`), so explicit pool reservation was not modified during this unprivileged run. To activate explicit 2 MiB huge pages on a Linux host (covering e.g. 32 MiB TT + 18 MiB `VQMapping` = 25+ pages), run `echo 64 | sudo tee /proc/sys/vm/nr_hugepages` (or persist `vm.nr_hugepages = 64` in `/etc/sysctl.d/`) and verify `MESSAGE Large page memory allocation enabled.` + `HugePages_Free` drop during `mix9svq` `BENCH`.
