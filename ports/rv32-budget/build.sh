#!/bin/sh
# PocketOS frame budget: retired RV32 instructions per rendered frame, built
# with the Tab5 firmware's compiler, options and C library. See README.md.
set -eu
TARGET=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=${POCKETOS_CORE_DIR:?Run through root build.sh}
cd "$ROOT"
usage() {
    echo 'Usage: build.sh rv32-budget [count|profile|compare BASE.tsv|selftest|toolchain] [APP...] [frames=N]' >&2
    exit 2
}
MODE=${1:-count}
[ "$#" -gt 0 ] && shift
OUT=${BUDGET_BUILD:-"$TARGET/build"}

# ESP-IDF 5.5.2 pins this compiler for the ESP32-P4 (tools/tools.json), and
# pioarduino 55.03.37 installs the same one for the tab5 environment.
GCC=esp-14.2.0_20251107
GCC_ARCHIVE=riscv32-esp-elf-${GCC#esp-}-x86_64-linux-gnu.tar.xz
GCC_SHA256=1d3a1b6a064686d9b77c4db7731f82e26c072e312e27969c45fe96410ecb2671
if [ "$MODE" = toolchain ]; then
    [ "$(uname -s):$(uname -m)" = Linux:x86_64 ] || {
        echo 'Only the Linux x86_64 archive is pinned here. Elsewhere, install the ESP-IDF 5.5.2' >&2
        echo 'tools or build the tab5 target once, or set RV32_CXX to riscv32-esp-elf-g++.' >&2
        exit 2
    }
    mkdir -p "$OUT/toolchain"
    curl -fL --retry 3 -o "$OUT/toolchain/$GCC_ARCHIVE" \
        "https://github.com/espressif/crosstool-NG/releases/download/$GCC/$GCC_ARCHIVE"
    echo "$GCC_SHA256  $OUT/toolchain/$GCC_ARCHIVE" | sha256sum -c -
    tar -xJf "$OUT/toolchain/$GCC_ARCHIVE" -C "$OUT/toolchain"
    rm -f "${OUT:?}/toolchain/$GCC_ARCHIVE"
    "$OUT/toolchain/riscv32-esp-elf/bin/riscv32-esp-elf-g++" --version | head -1
    exit 0
fi
case "$MODE" in count|profile|compare|selftest) ;; *) usage ;; esac
if [ "$MODE" = compare ]; then
    [ "$#" -ge 1 ] && [ -f "$1" ] || usage
    BASE=$1
    shift
fi

# The compiler: an explicit one, the Tab5 build's own copy, a fetched copy,
# then the usual ESP-IDF and PlatformIO locations.
CXX=
if [ -n "${RV32_CXX:-}" ]; then
    CXX=$(command -v "$RV32_CXX") || { echo "RV32_CXX is not a program: $RV32_CXX" >&2; exit 2; }
else
    for candidate in .pio/tab5-core-*/core/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-g++ \
        "$OUT/toolchain/riscv32-esp-elf/bin/riscv32-esp-elf-g++" \
        "$(command -v riscv32-esp-elf-g++ || true)" \
        "$HOME/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-g++" \
        "$HOME"/.espressif/tools/riscv32-esp-elf/*/riscv32-esp-elf/bin/riscv32-esp-elf-g++; do
        if [ -n "$candidate" ] && [ -x "$candidate" ]; then CXX=$candidate; break; fi
    done
fi
[ -n "$CXX" ] || {
    echo 'No riscv32-esp-elf-g++ found. Build the tab5 target once, export ESP-IDF 5.5.2,' >&2
    echo 'set RV32_CXX, or fetch the pinned compiler (307 MB) with:' >&2
    echo '  sh build.sh rv32-budget toolchain' >&2
    exit 2
}
QEMU=${RV32_QEMU:-qemu-system-riscv32}
command -v "$QEMU" >/dev/null || {
    echo "Missing $QEMU. Ubuntu: sudo apt install qemu-system-misc. macOS: brew install qemu." >&2
    exit 2
}
command -v python3 >/dev/null || { echo 'Missing python3' >&2; exit 2; }
PREFIX=${CXX%g++}
case "$("$CXX" --version | head -1)" in
    *"$GCC"*) ;;
    *) echo "Note: $CXX is not $GCC, the compiler of the Tab5 image. Counts will differ." >&2 ;;
esac

OPT=${BUDGET_OPT:-tab5}
case "$OPT" in tab5|perf|size|o3) ;; *) echo 'BUDGET_OPT must be tab5, perf, size or o3' >&2; exit 2 ;; esac
SETTINGS=${BUDGET_SETTINGS:-src/platform/tab5_native}
SIZE=${BUDGET_SIZE:-720x1280}
case "$SIZE" in
    *[!0-9x]*|x*|*x|*x*x*) echo 'BUDGET_SIZE must be WIDTHxHEIGHT' >&2; exit 2 ;;
    *x*) ;;
    *) echo 'BUDGET_SIZE must be WIDTHxHEIGHT' >&2; exit 2 ;;
esac
BUILD="$OUT/$OPT-$SIZE"
mkdir -p "$BUILD"

ROOT=.
. ./src/sources.sh
SOURCES="$POCKETOS_ALL_SOURCES $POCKETOS_APP_SOURCES $TARGET/budget.cpp $TARGET/machine.cpp"

# What ESP-IDF 5.5.2 passes to every C++ source of an esp32p4 app, less the
# warnings-as-errors switch: a diagnostic should not hide a measurement. The
# P4's own extensions are left out of -march (xesppie is in effect for the
# Tab5's chip revision): QEMU does not execute them, and the compiler writes
# the same assembly for every source of this tree with and without.
ARCH="-march=rv32imafc_zicsr_zifencei -mabi=ilp32f"
COMMON="$ARCH -ffunction-sections -fdata-sections -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare \
-Wno-enum-conversion -gdwarf-4 -ggdb -fstrict-volatile-bitfields -fno-jump-tables -fno-tree-switch-conversion \
-std=gnu++2b -fno-exceptions -fno-rtti -fuse-cxa-atexit -D_GNU_SOURCE \
-DBUDGET_WIDTH=${SIZE%x*} -DBUDGET_HEIGHT=${SIZE#*x} -DBUDGET_OPTIONS=$OPT -Isrc -I$SETTINGS"

# One compile command per source, in the order CMake gives the options: the
# level of the IDF configuration named by BUDGET_OPT, the options of the Tab5
# component, the options of the single source. The last two are read from
# the component's CMakeLists.txt, so that the budget keeps up with that file.
python3 - "$OPT" "$BUILD" "$CXX" "$COMMON" $SOURCES > "$BUILD/commands.new" <<'PY'
import re, sys
opt, build, cxx, common, sources = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5:]
levels = {
    "tab5": "-Og -fno-shrink-wrap",                         # COMPILER_OPTIMIZATION_DEBUG, the IDF default
    "perf": "-O2",                                          # COMPILER_OPTIMIZATION_PERF
    "size": "-Os -freorder-blocks",                         # COMPILER_OPTIMIZATION_SIZE
    "o3": "-Og -fno-shrink-wrap -O3 -fno-strict-aliasing",  # component-wide, as before fdd7bc2
}
path = "src/platform/tab5_native/main/CMakeLists.txt"
cmake = re.sub(r"#[^\n]*", "", open(path).read())
shared = [source for source in sources if "/rv32-budget/" not in source]
whole = re.findall(r"target_compile_options\(\$\{COMPONENT_LIB\}\s+PRIVATE\s+([^)]*)\)", cmake)
single = re.findall(r"set_source_files_properties\((.*?)PROPERTIES\s+COMPILE_OPTIONS\s+\"([^\"]*)\"\s*\)", cmake, re.S)
# Refuse a form that is not understood here instead of measuring another build.
stated = re.findall(r"\b(?:target_compile_options|add_compile_options|set_source_files_properties|set_property|"
                    r"set_target_properties|target_compile_definitions|add_compile_definitions|add_definitions)\s*\(", cmake)
if len(stated) != len(whole) + len(single):
    sys.exit(path + " sets compile options in a form the budget does not read")
component = " ".join(" ".join(options.split()) for options in whole)
special = {}
for files, options in single:
    names = ["./" + name for name in re.findall(r"\"\$\{ROOT\}/([^\"]+)\"", files)]
    if "${sources}" in files:
        names += shared
    if not names:
        sys.exit(path + " gives options to sources the budget cannot name")
    for name in names:
        if name not in shared:
            sys.exit("The Tab5 component gives options to a source that is not built: " + name)
        special[name] = options.replace(";", " ")
for source in sources:
    flags = " ".join(filter(None, [levels[opt], component, special.get(source)]))
    # The harness itself costs the same in every configuration.
    if source not in shared:
        flags = "-O2"
    obj = build + "/" + re.sub(r"[^A-Za-z0-9]+", "_", source).strip("_") + ".o"
    print(f"{cxx} {common} {flags} -c {source} -o {obj}")
PY
# Rebuild everything when a command or a source changed: the budget is only
# worth something when it describes the tree in front of you.
fresh=yes
[ -f "$BUILD/budget.elf" ] && cmp -s "$BUILD/commands.new" "$BUILD/commands" || fresh=no
if [ "$fresh" = yes ] && [ -n "$(find src "$SETTINGS" "$TARGET/budget.cpp" "$TARGET/machine.cpp" "$TARGET/machine.ld" "$TARGET/build.sh" -name build -prune -o -type f \
    \( -name '*.cpp' -o -name '*.h' -o -name '*.hpp' -o -name '*.ld' -o -name CMakeLists.txt \) \
    -newer "$BUILD/budget.elf" -print -quit)" ]; then
    fresh=no
fi
if [ "$fresh" = no ]; then
    rm -f "${BUILD:?}"/*.o "${BUILD:?}/budget.elf" "${BUILD:?}/commands"
    JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)
    tr '\n' '\0' < "$BUILD/commands.new" | xargs -0 -P "$JOBS" -I{} sh -c '{}'
    # newlib from the compiler's own library directory; no libstdc++.
    "$CXX" $ARCH -fno-rtti -nostartfiles -nostdlib++ -T "$TARGET/machine.ld" -Wl,--gc-sections \
        -Wl,--no-warn-rwx-segments -Wl,-Map="$BUILD/budget.map" "$BUILD"/*.o -lm -o "$BUILD/budget.elf"
    mv "$BUILD/commands.new" "$BUILD/commands"
else
    rm -f "${BUILD:?}/commands.new"
fi

run() {
    # $1 output file; the remaining words reach the guest.
    out=$1
    shift
    config=enable=on,target=native,chardev=budget,arg=budget
    for word in "$@"; do
        case "$word" in ''|*[!A-Za-z0-9_=]*) echo "Unsupported argument: $word" >&2; exit 2 ;; esac
        config="$config,arg=$word"
    done
    # -icount shift=0: one virtual nanosecond per instruction, so the guest's
    # counters do not depend on the host. Guest output goes to the file only.
    "$QEMU" -M virt -m 256 -icount shift=0 -display none -serial none -monitor none -bios none \
        -chardev "file,id=budget,path=$(printf '%s' "$out" | sed 's/,/,,/g')" \
        -semihosting-config "$config" -kernel "$BUILD/budget.elf" < /dev/null || {
        echo 'RV32 budget: the guest stopped with an error' >&2
        tail -3 "$out" >&2
        exit 1
    }
}

case "$MODE" in
count)
    run "$BUILD/budget.tsv" "$@"
    python3 "$TARGET/report.py" table "$BUILD/budget.tsv"
    printf 'Budget: %s\n' "$BUILD/budget.tsv"
    ;;
compare)
    run "$BUILD/budget.tsv" "$@"
    python3 "$TARGET/report.py" compare "$BASE" "$BUILD/budget.tsv"
    ;;
profile)
    run "$BUILD/profile.tsv" profile "$@"
    python3 "$TARGET/report.py" profile "$BUILD/profile.tsv" "$BUILD/budget.elf" "$PREFIX"
    printf 'Profile: %s\n' "$BUILD/profile.tsv"
    ;;
selftest)
    python3 "$TARGET/report.py" selftest
    run "$BUILD/first.tsv" FLAPPY frames=5
    run "$BUILD/second.tsv" FLAPPY frames=5
    cmp "$BUILD/first.tsv" "$BUILD/second.tsv"
    run "$BUILD/sampled.tsv" profile FLAPPY frames=5
    python3 "$TARGET/report.py" check "$BUILD/first.tsv" "$BUILD/sampled.tsv"
    echo 'RV32 budget: repeatable counts, same frames with and without sampling PASS'
    ;;
esac
