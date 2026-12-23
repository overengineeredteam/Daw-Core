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

## v0.2.0：模型地基（规划）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| M-1 | Project v2 数据结构类型定义（Clip、混音字段、instrument、automation、`nextId`）与校验辅助 | v0.2.0 FR-1 | — | 待开始 |
| M-2 | 稳定 ID 生成与加载校验 | v0.2.0 FR-1 | M-1 | 待开始 |
| M-3 | JSON v2 读写 + v1→v2 迁移 | v0.2.0 FR-7 | M-1, M-2 | 待开始 |
| M-4 | TempoMap 换算（tick↔秒↔样本） | v0.2.0 FR-6 | M-1 | 待开始 |
| M-5 | Editor：事务、快照 undo/redo、`baseVersion` | v0.2.0 FR-2 | M-1, M-2 | 待开始 |
| M-6 | 命令集 A：轨道/音符/控制事件/时间线 | v0.2.0 FR-3 | M-5 | 待开始 |
| M-7 | 命令集 B：Clip/混音/instrument/automation | v0.2.0 FR-3 | M-5 | 待开始 |
| M-8 | 查询接口 + 命令 JSON + CLI（edit/show/notes/controls）+ v0.1.0 适配 | v0.2.0 FR-4, FR-5, FR-8 | M-3, M-6, M-7 | 待开始 |
| M-9 | 独立黑盒验收测试更新到 v2 | 全部 | M-8 | 待开始 |

## 后续版本

见 `docs/roadmap.md` 第 4 节阶段 1–8（1 离线引擎、2 实时播放、3 命令/查询入口完善、4 MIDI 语义补全、5 编辑增强、6 音频能力、7 效果与插件、8 Android 音频后端）。
