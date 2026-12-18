#!/bin/bash
# Run inside the offline i686 build container. The checkout is mounted read-only.
set -euo pipefail
cd /repo
export LC_ALL=C.UTF-8
cp -r inc /tmp/inc
cp -r tools/injector/src /tmp/inj
sed -i 's/Windows.h/windows.h/g;s/TlHelp32.h/tlhelp32.h/g' /tmp/inc/*.h /tmp/inj/*

# Compile the named upstream primitives only. No AvZ scheduler, REPL or
# automatic gameplay. GCC i686 reserves EBP and widens a push to 32 bits.
python3 - <<'PY'
from pathlib import Path
import re
text = Path('src/avz_asm.cpp').read_text()
parts = ['#include "avz_asm.h"']
names = """GameFightLoop GameTotalLoop ClearObjectMemory EnterGame ChooseCard
 ChooseImitatorCard PickRandomSeeds PutPlant PlantCard ShovelPlant ReleaseMouse
 GetPlantRejectType GridToOrdinate IsSeedUsable MakeNewBoard SaveToMemory
 ReadBoardStream FreeMemory LoadFromMemory""".split()
for name in names:
    function, = re.findall(r'^\w+\*? AAsm::' + name + r'\([^\n]*\) \{.*?^}',text,re.M|re.S)
    if name == 'PutPlant':
        function = function.replace('"movl 0x6a9ec0, %%ebp;"','"pushl %%ebp;movl 0x6a9ec0, %%ebp;"')
        function = function.replace('"movl 0x768(%%ebp), %%edi;"','"movl 0x768(%%ebp), %%edi;popl %%ebp;"')
        assert 'popl %%ebp;' in function
    parts.append(function.replace('bool ok = 1;', 'int ok = 1;'))
Path('/tmp/asm.cpp').write_text('\n'.join(parts))
PY
cxx=i686-w64-mingw32-g++-posix
flags=(-std=c++20 -I/tmp/inc -DNOMINMAX -Wall -Wextra -Wno-unused-parameter -Wno-deprecated-declarations -Wno-volatile -Wno-unknown-pragmas -Wno-ignored-qualifiers -Wno-sign-compare)
$cxx --version | head -1
$cxx -std=c++20 -O2 -static -s -include cmath -include cstdint /tmp/inj/*.cpp -o /out/injector.exe &
inj=$!
$cxx "${flags[@]}" -O0 -fno-omit-frame-pointer -Wno-deprecated -c /tmp/asm.cpp -o /tmp/asm.o
$cxx "${flags[@]}" -O2 -c src/avz_rng.cpp -o /tmp/rng.o
$cxx "${flags[@]}" -O2 -c src/avz_branch.cpp -o /tmp/branch.o
$cxx "${flags[@]}" -O2 -static tests/avz_fork_selfcheck.cpp /tmp/rng.o -o /out/selfcheck.exe
wait "$inj"
if test -f tests/branch/probe.cpp; then
    $cxx "${flags[@]}" -O2 -static -shared tests/branch/probe.cpp /tmp/{asm,branch,rng}.o -o /out/libavz.dll -lgdi32
fi
