#!/usr/bin/env bash
# SEARCH-22. Builds OUT/b/compare from a private copy of this tree. The copy asks three versions of
# the win check at every call: base (before the task), narrow (without the double-three fallback)
# and fallback (game/wincheck.h). See compare.cpp for the runs.
# Usage, from Rapfi/: scripts/search22/build.sh OUT (must not exist)
set -euo pipefail
s=$PWD/scripts/search22
[ ! -e "$1" ] || { echo "$1 exists" >&2; exit 1; }
mkdir -p "$1/src"
out=$(cd "$1" && pwd)
git ls-files -co --exclude-standard -z -- . | tar --null -T - -cf - | tar -C "$out/src" -xf -
cd "$out/src"
mv game/wincheck.h game/wincheck_fallback.h
patch -o game/wincheck_base.h game/wincheck_fallback.h "$s/base.patch"
patch -o game/wincheck_narrow.h game/wincheck_fallback.h "$s/narrow.patch"
cp "$s/wincheck_all.h" game/wincheck.h
cp "$s/compare.cpp" .
cat >> CMakeLists.txt <<'CMAKE'

set(COMPARE_SOURCES ${CORE_SOURCES})
list(REMOVE_ITEM COMPARE_SOURCES main.cpp)
add_executable(compare ${COMPARE_SOURCES} compare.cpp)
get_target_property(_defs rapfi COMPILE_DEFINITIONS)
get_target_property(_opts rapfi COMPILE_OPTIONS)
get_target_property(_libs rapfi LINK_LIBRARIES)
target_compile_definitions(compare PRIVATE ${_defs})
if(_opts)
    target_compile_options(compare PRIVATE ${_opts})
endif()
target_compile_options(compare PRIVATE -UNDEBUG)
target_include_directories(compare PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(compare PRIVATE ${_libs})
CMAKE
cmake --preset x64-clang-AVX512VNNI -B "$out/b" -DENABLE_LTO=OFF
cmake --build "$out/b" --target compare
