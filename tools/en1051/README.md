# EN 1051 独立构建

普通脚本继续使用上游 CMake 的 `avz` 目标和 LLVM-MinGW。这里提供一个额外的 i686 GCC 构建入口，供需要自带游戏线程入口的消费者使用。两个工具链的对象文件请分别链接。

## 从干净目录构建

在 Linux 或 WSL 的仓库根目录执行。准备 Bash、Python 3、i686 MinGW GCC 14-posix 和带 Wine32 的 Wine 10。也可在包含这些工具的离线容器中执行最后一条命令。工具链镜像由调用者固定，源码目录可只读。

```bash
set -euo pipefail
rev=cc2feb7b89025442ccb6d403a5e7e358c62705c7
tmp=$(mktemp -d)
mkdir "$tmp/source"
git archive "$rev" inc src tools/injector/src tools/en1051 LICENSE > "$tmp/source.tar"
sha256sum "$tmp/source.tar"
tar xf "$tmp/source.tar" -C "$tmp/source"
bash "$tmp/source/tools/en1051/build.sh" "$tmp/out" "$rev"
```

传入的完整提交由调用者从可信仓库取得，同时校验归档。构建脚本检查参数格式及编译器版本，无 Git 元数据时无法自行证明提交身份。输出目录必须为空。构建不读取游戏、存档、场景和测试目录。

- `asm.o` 使用 `-O0 -fno-omit-frame-pointer`，保持汇编压栈期间的参数寻址。其余正式单元为 `rng.o`、`branch.o` 和 `checkpoint.o`。与使用相同工具链编译的入口一起链接，示例见[固定测试构建](../../tests/branch/build.sh)。对象仅作为本次链接输入，不承诺跨工具链 ABI。
- `injector.exe`、`selfcheck.exe` 分别供注入和自检使用。自检在临时 Wine 前缀验证常量、布局、合成缓冲区读写和相邻字节。未传入原始引擎镜像时不检查镜像字节。仅在全部 31 项通过后生成 `manifest.json`，含提交、编译器、架构、目标游戏、检查结果与六项文件的 SHA-256。
- 重新分发时保留 [LICENSE](../../LICENSE)、对应源码和构建方法。检查点范围见[恢复契约](checkpoint-1051.md)。

## 本次验证

以下记录对应上面固定的代码提交。离线工具链镜像 ID 为 `sha256:eb9818abc9ca8a512c53f473dabffeb66408ee078cf0027772e1b477aafc9123`，编译器为 i686 MinGW GCC 14-posix，Wine 为 10.0。镜像 ID 仅作复核记录。不同环境应记录自己的版本和摘要。

| 验证 | 结果 |
| --- | --- |
| 干净目录、禁网构建 | 31 项自检通过。[生成清单](verified-cc2feb7.json)对应上述六个文件 |
| [固定 ABA/BAB](../../tests/branch/README.md) 的 empty-v1 | 同种子独立进程比对 4,287 个边界，全部匹配，7 项复核通过 |
| ice-doom-v2 | 同种子独立进程比对 11,915 个边界，全部匹配，7 项复核通过 |
| 普通 C++ 脚本 | LLVM-MinGW 20261215 (Clang 23.1.8) 构建完整 CMake `avz` 目标，28 个编译单元和最小 `AScript` 链接成 PE32 DLL。仅验证构建 |

两组对照各自比较同源分支。两组的种子与动作不同，不要求跨组匹配。以上结果不覆盖任意脚本运行、受控绘制或外部通信。

在 LLVM-MinGW 的 `bin` 已加入 PATH 的 Linux 环境复核普通脚本构建时，使用独立源码副本并执行以下命令。

```bash
cmake -S . -B build/sdk -G Ninja -DCMAKE_SYSTEM_NAME=Windows \
    -DCMAKE_C_COMPILER=i686-w64-mingw32-clang -DCMAKE_CXX_COMPILER=i686-w64-mingw32-clang++
cmake --build build/sdk --target avz
printf '#include "libavz.h"\nvoid AScript() {}\n' > build/script.cpp
i686-w64-mingw32-clang++ -m32 -static -std=c++2b -fexperimental-library \
    -Werror=return-type -Werror=unused-result build/script.cpp -isystem inc \
    -lavz -lgdi32 -ldbghelp -L bin -shared -o build/script.dll
```
