#!/bin/bash
set -euo pipefail
cd /repo
bash tools/en1051/build.sh /tmp/core "$1"
cp /tmp/core/{injector.exe,selfcheck.exe} /out/
i686-w64-mingw32-g++-posix -std=c++20 -Iinc -DNOMINMAX -O2 -static -shared     tests/branch/probe.cpp /tmp/core/{asm,branch,checkpoint,rng}.o -o /out/libavz.dll -lgdi32
