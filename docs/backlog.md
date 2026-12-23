# Backlog

按优先级排列；每一项可由一个 PR 完成，完成条件 = 需求中的验收标准 + 全部测试通过 + 文档同步。
每个任务在实现时转成 GitHub Issue（用 `docs/requirements.md` 对应 FR 作为验收标准）。

## v0.1.0：MIDI ↔ JSON 双向转换（已完成，已发布）

| 编号 | 任务 | 需求 | 状态 |
|---|---|---|---|
| T-1 | 测试骨架：轻量测试驱动、SMF 字节构造器、CMake 接入 | v0.1.0 NFR-3 | 完成 |
| T-2 | Project 模型头文件与 JSON 读写（含校验） | v0.1.0 FR-3 | 完成 |
| T-3 | SMF 解析器 | v0.1.0 FR-1 | 完成 |
| T-4 | MIDI → Project 转换与 ImportReport | v0.1.0 FR-2 | 完成 |
| T-5 | Project → SMF 导出与 ExportReport | v0.1.0 FR-4 | 完成 |
| T-6 | CLI：`midi2json`、`json2midi` 与错误处理 | v0.1.0 FR-5 | 完成 |
| T-7 | 往返测试 | v0.1.0 FR-6 | 完成 |
| T-8 | 独立子 agent 黑盒验收测试 | 全部 | 完成 |

## v0.2.0：模型地基（已冻结，待实现）

任务按“每个 PR 合入后 CI 仍能通过”切分：替换 `Project` 模型后 `io/cli` 必须改为访问 v2 结构才能编译，现有测试（如 `tests/io/project_json_test.cpp`、`tests/cli_test.cpp`）也断言 v1 JSON 结构，因此 Project v2 数据结构、稳定 ID、JSON v2 与迁移、io/cli 适配、现有测试更新必须在同一个 PR 完成，合成 M-1。

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| M-1 | v0.2.0 地基：Project v2 数据结构、稳定 ID、JSON v2 读写与 v1→v2 迁移、io/cli 适配、现有 `tests/` 53 个测试更新到 v2 | v0.2.0 FR-1, FR-7, FR-8（`tests/` 下 53 个测试；`midi2json`/`json2midi` 输出 v2；导入器单 Clip、`ImportReport`/`ExportReport` 保持） | — | 待开始 |
| M-2 | TempoMap 换算（tick↔秒↔样本） | v0.2.0 FR-6 | M-1 | 待开始 |
| M-3 | Editor：事务、快照 undo/redo、`baseVersion` | v0.2.0 FR-2 | M-1 | 待开始 |
| M-4 | 命令集 A：轨道、音符、控制事件、时间线 | v0.2.0 FR-3 | M-3 | 待开始 |
| M-5 | 命令集 B：Clip、混音、instrument、automation | v0.2.0 FR-3 | M-3 | 待开始 |
| M-6 | 查询接口、命令 JSON、CLI（edit/show/notes/controls）、`testdata/midi/鸟之诗.mid` 往返 | v0.2.0 FR-4, FR-5, FR-8（`鸟之诗.mid` 往返部分） | M-1, M-4, M-5 | 待开始 |
| M-7 | 独立黑盒验收套件 `tests/acceptance/` 更新到 v2（人工编译运行，在 PR 贴结果） | v0.2.0 FR-8（`tests/acceptance/` 部分）, NFR-3 | M-6 | 待开始 |

## 后续版本

见 `docs/roadmap.md` 第 4 节阶段 1–8（1 离线引擎、2 实时播放、3 命令/查询入口完善、4 MIDI 语义补全、5 编辑增强、6 音频能力、7 效果与插件、8 Android 音频后端）。
