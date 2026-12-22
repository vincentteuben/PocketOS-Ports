#!/bin/sh
set -eu
PORTS=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$PORTS"
case "$PORTS" in *' '*) echo 'Use a checkout path without spaces (upstream source manifest).' >&2; exit 2;; esac
MODE=${1:-fast}
[ "$#" -eq 0 ] || shift
if [ "$MODE" = fast ]; then
    mkdir -p build
    "${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -pedantic tests/renderer.cpp -o build/renderer-test
    build/renderer-test
    sh -n build.sh
    sh -n ports/rv32-budget/build.sh
    python3 ports/rv32-budget/report.py selftest
    exit 0
fi
case "$MODE" in ascii-mono|ascii-color|rv32-budget) ;; *) echo 'Usage: sh build.sh [fast|ascii-mono|ascii-color|rv32-budget] [run|--smoke|RV32 arguments]' >&2; exit 2;; esac
PIN=$(cat core.rev)
CORE=${POCKETOS_CORE_DIR:-"$PORTS/.deps/PocketOS"}
if [ ! -d "$CORE/.git" ]; then
    [ -z "${POCKETOS_CORE_DIR:-}" ] || { echo 'POCKETOS_CORE_DIR must be a Git checkout' >&2; exit 2; }
    mkdir -p "$PORTS/.deps"
    git init "$CORE"
    git -C "$CORE" remote add origin https://github.com/vincentteuben/PocketOS.git
fi
if ! git -C "$CORE" cat-file -e "$PIN^{commit}" 2>/dev/null; then
    [ -z "${POCKETOS_CORE_DIR:-}" ] || { echo 'Fetch the pinned commit in POCKETOS_CORE_DIR first' >&2; exit 2; }
    git -C "$CORE" fetch --depth 1 origin "$PIN"
fi
if [ -z "${POCKETOS_CORE_DIR:-}" ]; then
    [ -z "$(git -C "$CORE" status --porcelain --untracked-files=no)" ] || { echo 'Cached core has local changes; refusing to overwrite' >&2; exit 2; }
    git -C "$CORE" checkout --detach "$PIN"
fi
[ "$(git -C "$CORE" rev-parse HEAD)" = "$PIN" ] && [ -z "$(git -C "$CORE" status --porcelain --untracked-files=no)" ] ||
    { echo "Core must be clean at $PIN" >&2; exit 2; }
CORE=$(CDPATH= cd -- "$CORE" && pwd)
export POCKETOS_CORE_DIR="$CORE"
case "$CORE" in *' '*) echo 'Use a core checkout path without spaces' >&2; exit 2;; esac
if [ "$MODE" = rv32-budget ]; then
    # Compare's baseline is relative to the Ports checkout, not the upstream directory.
    if [ "${1:-}" = compare ] && [ "$#" -ge 2 ]; then
        shift
        BASE=$(realpath "$1")
        shift
        set -- compare "$BASE" "$@"
    fi
    exec sh "$PORTS/ports/rv32-budget/build.sh" "$@"
fi
TARGET="$PORTS/ports/ascii"
OUT="$PORTS/build/$MODE"
mkdir -p "$PORTS/build"
cd "$CORE"
ROOT=.
. ./src/sources.sh
MONO=0
[ "$MODE" != ascii-mono ] || MONO=1
"${CXX:-clang++}" -std=c++17 -O2 -I"$TARGET" -Isrc -DPORT_MONO="$MONO" \
    $POCKETOS_ALL_SOURCES $POCKETOS_APP_SOURCES "$TARGET/main.cpp" -pthread -o "$OUT"
case "${1:-}" in
    '') printf 'Built %s\n' "$OUT";;
    run) exec "$OUT";;
    --smoke) exec "$OUT" --smoke;;
    *) echo 'Expected run or --smoke' >&2; exit 2;;
esac
