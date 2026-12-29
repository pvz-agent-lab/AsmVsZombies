# AvZ EN 1051 同父分支验证

只在游戏线程、稳定战斗边界、隔离副本上使用。`ALiveCheckpoint` 是同进程实验原语。不能把实例序列化给另一个 worker。它不保存任意用户回调、AvZ 任务队列、外部策略状态或运行中脚本。恢复失败后丢弃该执行实例。在线模式由后端与游戏线程共同验证 generation。

本目录保留固定阵型与固定动作的 ABA / BAB 负载，用于检查原生保存与恢复。在线入口由 [pvz-api](https://github.com/pvz-agent-lab/pvz-api) 维护。本探针不提供 RPC 模式。

## 游戏线程绘制回执

`inc/avz_draw.h` 仅用于 EN 1051 的独占游戏线程。普通推进无需安装。调用方在无其他绘制钩子时显式调用 `AFightDraw<>::Install()`，结束时调用 `Uninstall()`。可选的作用域对象只包围原始绘制调用，构造和析构期间不得抛异常、让出线程或推进游戏。

`Poll(tick, yield, raw)` 只交还一次主循环。调用方提供的 `yield` 必须在下一更新入口、推进前返回。仅当原绘制成功、棋盘和时钟保持不变且浮点检查通过时返回 `Drawn`。未绘制时返回 `Pending`，由调用方决定是否重试。`Failed` 时丢弃该实例。即使没有绘制，每次主循环返回也会用 `AFinishFightFp` 留下原始异常位，执行 masked-clear-v1 清理并严格检查控制位。

独立回归 `tests/branch/capture_fp.cpp` 用 i686 MinGW 编译，链接 EN 1051 的四个对象，随后在隔离 Wine 前缀运行。覆盖屏蔽后的 inexact、重复清理、精度、舍入、异常屏蔽、FTZ 和 DAZ。三组同起点实机对照见 pvz-api 的 `video_recorder/README.md`。

## 复跑

从本仓库根目录在 WSL Linux 运行。依赖 Python 3、Git、Docker 和预先准备好的 `pvz-worker-wine:local` 镜像。可设置 `PVZ_IMAGE` 指定其他标签。构建脚本使用 i686 MinGW GCC，worker 使用 Wine32、Xvfb、xdotool 和隔离用户档。每次选择不存在的输出目录。

```bash
python3 -B tests/branch/run.py "$GAME_ZIP" build/sample-empty
python3 -B tests/branch/run.py "$GAME_ZIP" build/sample-cross \
  --seed 1773310299 --prefix 1100 --horizon 2700 --base ice-doom-v2
python3 -B tests/branch/verify.py build/sample-cross
python3 -B tests/branch/test_verify.py build/sample-cross
```

启动器校验用户提供的英文 1.0.0.1051 压缩包及启动 EXE。旧 fork 说明中的离线镜像哈希与本机包装 EXE 不同。启动时跑不带镜像的 31 项离线检查，引擎载入后再用 `AIsRngLayoutValid` 核对实际布局。夹具以 probe.cpp 为入口，与在线程序共用[低层编译目标](../../tools/en1051/README.md)，无需改写上游源码，也没有运行完整 AvZ 脚本调度器。

## 运行语义

- 两个新进程从固定配方分别建立雾夜高旗测试局。初始 9990 阳光，按种子调用游戏原生初始化与抽波函数，未固定出怪表。战斗开始时明确对齐两个 App 计数器和浮点控制状态。无自动收集、补壳或应急操作。
- 前缀每步调用一次 `AAdvanceFight(1)`。同一父边界只捕获一次。进程一直接执行 A，恢复后执行 B，再恢复执行 A。进程二按 B、A、B 的顺序执行。每条分支都与未经过恢复的对应首条分支比较。两个进程的初始列表与前缀也必须相同。
- A 仅执行显式 base。`empty-v1` 为空清单。`ice-doom-v2` 在父边界后第 200 次更新种 1-4 冰，第 700 次更新种 5-5 核。B 只额外在父时刻种 5-7 小喷。每次执行记录单独的动作边界，实际进战、种植和扣费需可核验。动作不合法、游戏提前离开战斗均报告失败。
- 快照保留原版棋盘流副本、全局 MT 全部字与游标、游戏线程 CRT、MjClock、AppUpdateCount、浮点控制及七个对象池分配键。每次用新的临时流重建棋盘。`masked-clear-v1` 在异常已屏蔽的情况下清除边界的浮点异常累计标志，保留舍入与精度控制。`raw-fp.csv` 单列动作与更新后的原始异常标志。
- `verification.json` 报告 JSONL 逐边界比较与文件 SHA-256。首个差异含路径、行序和字段。`run.json` 记录版本与输入指纹。总比较数包括前缀的一次对照和每条后缀两次对照。恢复计时包含原生重建和辅助状态读回，不含轨迹写盘、离线核验与进程启动。

## JSONL 字段

每行保留 n、event、ui、tick、wave、refresh、sun、mj、app、x87、mxcsr、crt、cursor、mt、poolKeys 和下列实体。坐标行列从 1 开始。浮点坐标按原始 IEEE 754 单精度位模式表示。

| 字段 | 列顺序 |
| --- | --- |
| cards | 类型、模仿类型、已冷却、总冷却、可用标志 |
| plants | ID、行、列、类型、血量、状态、状态倒计时、发射倒计时、爆炸倒计时、压扁、睡眠 |
| zombies | ID、行、类型、x、y、速度、本体血量、第一与第二类护具血量、状态、状态倒计时、冻结、减速、定身、啃食 |
| projectiles | ID、类型、存在时长 |
| items | ID、类型、x、y、是否已收取 |

没有记录完整伤害调用、曾的逐次命中、全部动画粒子或所有引擎内部状态。本测试只判定上述投影。原始浮点标志另附统计，它们不属于规范化后逐行比较的对象。
