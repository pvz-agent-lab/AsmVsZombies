# AvZ EN 1051 同父分支验证

只在游戏线程、稳定战斗边界、隔离副本上使用。`ALiveCheckpoint` 是同进程实验原语。不能把实例序列化给另一个 worker。它不保存任意用户回调、AvZ 任务队列、外部策略状态或运行中脚本。恢复失败后丢弃该执行实例。在线模式由后端与游戏线程共同验证 generation。

## 受控判负后的恢复

普通 `Restore()` 只在战斗中使用。在线夹具在单次更新实际进入 `ZOMBIES_WON` 且仍持有原棋盘时，写出终局边界，停止继续更新。由原游戏线程调用 `RestoreAfterLoss`，核对宿主、场景、终局棋盘和 UI，切回战斗并从快照重新建立棋盘、随机流、分配键和时钟。控制器在新代次核对状态投影后才发布父位置。

只允许从这条已确认、未经后续推进的终局路径恢复。未知结果、失效材料或宿主退出时不能使用。分支身份和原失败记录仍然保留。配套验收见 [pvz-control 的 loss_restore.py](https://github.com/pvz-agent-lab/pvz-control/blob/main/tests/loss_restore.py)。

## 在线 worker 的寿命

`RPC` 模式由 Docker Engine 独立托管。控制端退出不会触发超时销毁。游戏线程完成已接收的有界命令后停在下一处安全边界，等下一条命令。每份回执都带进程实例标识、序号和请求 ID，控制端落盘前保留原始回执。重新接入时，私有文件通道的只读检查返回随机挑战值、实例、边界状态、活动分支、检查点句柄和最后完成的请求。检查本身不会消耗命令序号或推进游戏。

正常结束在线局使用 `pvz session close`。仅停止控制端会保留容器及资源。一次性 ABA / BAB 测试仍在完成后退出，并保留原有的启动器超时清理。仅支持重新接入仍存活的原游戏进程，不支持把句柄迁移至新进程。

## 复跑

从本仓库根目录在 WSL Linux 运行。依赖 Python 3、Git、Docker 和预先准备好的 `liangyi:local` 镜像。构建脚本使用 i686 MinGW GCC，worker 使用 Wine32、Xvfb、xdotool 和隔离用户档。每次选择不存在的输出目录。

```bash
python3 -B tests/branch/run.py "$GAME_ZIP" build/sample-empty
python3 -B tests/branch/run.py "$GAME_ZIP" build/sample-cross \
  --seed 1773310299 --prefix 1100 --horizon 2700 --base ice-doom-v2
python3 -B tests/branch/verify.py build/sample-cross
python3 -B tests/branch/test_verify.py build/sample-cross
```

启动器校验用户提供的英文 1.0.0.1051 压缩包及启动 EXE。旧 fork 说明中的离线镜像哈希与本机包装 EXE 不同。只跑不带镜像的 31 项离线检查；引擎载入后再用 `AIsRngLayoutValid` 核对实际布局。夹具使用已有 AvZ 工具及两仪测试的游戏线程入口，按名称编译用到的上游函数并在临时构建副本适配 GCC。没有运行完整 AvZ 脚本调度器。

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
