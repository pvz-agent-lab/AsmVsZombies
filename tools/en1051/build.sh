#!/bin/bash
# Build only the game-side objects and tools. The caller supplies its own entry point.
set -euo pipefail
export LC_ALL=C.UTF-8
if [[ $# != 2 || ! $2 =~ ^[0-9a-f]{40}$ ]]; then
    echo "usage: bash tools/en1051/build.sh EMPTY_OUTPUT_DIRECTORY FULL_COMMIT_SHA" >&2
    exit 2
fi
mkdir -p "$1"
out=$(realpath "$1")
[[ -z $(find "$out" -mindepth 1 -print -quit) ]] || { echo "output directory is not empty" >&2; exit 2; }
cd "$(dirname "$0")/../.."
cxx=i686-w64-mingw32-g++-posix
compiler=$("$cxx" --version | head -1)
[[ "$compiler" == 'i686-w64-mingw32-g++-posix (GCC) 14-posix' ]] || { echo "unsupported compiler: $compiler" >&2; exit 2; }
flags=(-std=c++20 -Iinc -DNOMINMAX -Wall -Wextra -Wno-unused-parameter
       -Wno-deprecated-declarations -Wno-volatile -Wno-unknown-pragmas
       -Wno-ignored-qualifiers -Wno-sign-compare)
"$cxx" -std=c++20 -O2 -static -s -Wl,--no-insert-timestamp tools/injector/src/*.cpp -o "$out/injector.exe"
# Calls in this translation unit may push arguments before reading other operands.
"$cxx" "${flags[@]}" -O0 -fno-omit-frame-pointer -Wno-deprecated -c src/avz_asm.cpp -o "$out/asm.o"
"$cxx" "${flags[@]}" -O2 -c src/avz_rng.cpp -o "$out/rng.o"
"$cxx" "${flags[@]}" -O2 -c src/avz_branch.cpp -o "$out/branch.o"
"$cxx" "${flags[@]}" -O2 -c src/avz_checkpoint_1051.cpp -o "$out/checkpoint.o"
"$cxx" "${flags[@]}" -O2 -static -Wl,--no-insert-timestamp tools/en1051/selfcheck.cpp "$out/rng.o" -o "$out/selfcheck.exe"

# Isolate the offline self-check from any running game or user Wine profile.
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
export XDG_RUNTIME_DIR="$tmp" HOME="$tmp" WINEPREFIX="$tmp/prefix" WINEARCH=win32 WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml='
wine "$out/selfcheck.exe" | tee "$tmp/result"
wineserver -w
grep -q '^31 checks, 0 failures' "$tmp/result"
python3 - "$out" "$2" "$compiler" <<'PY'
import hashlib, json, pathlib, sys

out = pathlib.Path(sys.argv[1])
manifest = {
    "avz_revision": sys.argv[2], "architecture": "i686", "game": "EN-1051",
    "compiler": sys.argv[3], "selfcheck": "passed", "checks": 31,
    "sha256": {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(out.iterdir())}
}
(out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
PY
