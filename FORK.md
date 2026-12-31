# 薄 fork 维护约定

本仓直接派生自 [vector-wlc/AsmVsZombies](https://github.com/vector-wlc/AsmVsZombies)，组织默认维护分支为 `master`。对照起点为 AvZ 2.9.2 的 `c42676c269b5b482a1eb9203a5b979e9d8a2a5c7`。保留上游署名及 [GPL-3.0](LICENSE)。[旧组织仓](https://github.com/pvz-agent-lab/avz-legacy) 和 [LVZ 记录](docs/lvz/README.md) 用于追溯历史。

## 设计边界

- 服务于 C++ 高精度键控。按上游命名、风格和目录组织功能。普通脚本保留原有默认行为，显式调用新增能力。
- 控制单个游戏进程。RNG、游戏时钟、稳定推进边界、同进程恢复、游戏版本适配和必要生命周期钩子可以独立使用。恢复不会复制进程、复活已退出游戏或回滚任意脚本回调。
- [pvz-api](https://github.com/pvz-agent-lab/pvz-api) 负责在线 DLL 入口、文件通信、场景适配、原生套件发布、运行环境与多局管理。测试夹具可在隔离副本中验证通用能力。具体阵型和场景数据归 [fe-liangyi](https://github.com/pvz-agent-lab/fe-liangyi)。

## 差异登记

以下为本次基线上的维护状态。各项均未由本轮向上游提交。新增补丁随代码记录理由、位置、回归用例及上游 PR 状态。

| 变化与来源 | 目的和位置 | 验证与上游处理 |
| --- | --- | --- |
| `37e1eea`、`e266e18` | [随机流](inc/avz_rng.h)和 App 时钟，保留版本布局校验 | 通用候选。运行[离线自检](tools/en1051/selfcheck.cpp)和实机推进 |
| `c49e521`、`25ac2ae` | [受控推进和恢复](src/avz_branch.cpp)，分离[版本字段及音效恢复](src/avz_checkpoint_1051.cpp)，[脚本读写档](src/avz_asm_script.cpp)保留原有调度语义 | 分功能评审。运行普通脚本构建、[ABA/BAB](tests/branch/README.md)和[恢复核对](tools/en1051/checkpoint-1051.md) |
| `25ac2ae` | 补全头文件依赖，修正大小写敏感系统的包含路径，涵盖 [injector](tools/injector/src) | 可拆分提交。分别用 LLVM-MinGW 与 i686 GCC 构建 |
| `7bc85df`、`cc2feb7` | 旧探针曾包含在线 RPC。当前[固定探针](tests/branch/probe.cpp)只验证 ABA/BAB，[独立构建](tools/en1051/build.sh)输出通用对象和工具 | 保留在 fork。检查干净源码构建与两组实机对照 |
| RF01 空槽恢复 | [预检与重绑](src/avz_slots_1051.h)在原版读档前校验来源引用、空链与强边，仅重绑临时副本中的空槽，避免跨进程残留旧引用 | [同构建私有流](tools/en1051/checkpoint-1051.md)与旧版不互读。用 pvz-api 的 tests/native_slots.py 和 tests/run_slot_preflight.sh 验证同父恢复、复用及错误引用。尚未提交上游 |
| 旧实验 e0afc99 | [AAsm::CollectItem](src/avz_asm.cpp) 在游戏线程按有效物品指针调用 EN 1051 原生拾取 | 通用候选。以 pvz-api tests/pickup.py 检查同位置拾取、飞行到账与恢复 |

## 版本与回退

- 历史发布 [pvz-api v0.3.1](https://github.com/pvz-agent-lab/pvz-api/releases/tag/v0.3.1) 的 `avz-source.tar.gz` 对应 `351c58dff7c03c8e69c7ce7bfcae7afec696eb15`。其中包含在线入口，与原主线 `5f02e73` 不同。
- 此前通用源码固定为 `cc2feb7b89025442ccb6d403a5e7e358c62705c7`，沿用上述发布版通用编译单元。开发中的拾取与种植查询扩展未纳入该版本。验收见[独立构建记录](tools/en1051/README.md)。
- 消费方锁定完整提交和来源摘要。升级前保留上一组源码、工具链、在线协议和镜像摘要。在独立游戏副本运行新旧对照，通过后再切换。失败时恢复上一整组版本，新开游戏。原实例的内存句柄不能跨进程沿用。匹配构建可通过私有快照流在新实例重新绑定并核验。

## 向上游贡献和同步

从上游目标分支创建干净分支，按功能选取通用改动和相应测试。组织维护说明、外部产品约定与实验专用内容留在 fork。混合提交先拆分，确保上游可以逐项审阅。

同步上游时在临时分支核对基线和差异登记，重新构建普通脚本及受影响的独立目标。涉及随机数、帧或读档时重跑实机对照。上游已有等价实现时，验证通过后再移除重复代码和旧守卫，保留证据与原始出处。
