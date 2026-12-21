# Backlog

按优先级排列；每一项可由一个 PR 完成，完成条件 = 需求中的验收标准 + 全部测试通过 + 文档同步。

## v0.1.0：MIDI ↔ JSON 双向转换

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| T-1 | 测试骨架：轻量测试驱动、SMF 字节构造器、CMake 接入 | NFR-3 | — | 待开始 |
| T-2 | Project 模型头文件与 JSON 读写（含校验） | FR-3 | — | 待开始 |
| T-3 | SMF 解析器（头部、MTrk、VLQ、running status、通道事件、meta、SysEx 跳过、错误处理） | FR-1 | T-1 | 待开始 |
| T-4 | MIDI → Project 转换与 ImportReport（配对、换算、时间线合并、规范排序） | FR-2 | T-2, T-3 | 待开始 |
| T-5 | Project → SMF 导出与 ExportReport | FR-4 | T-2, T-3 | 待开始 |
| T-6 | CLI：`midi2json`、`json2midi` 与错误处理 | FR-5 | T-2, T-4, T-5 | 待开始 |
| T-7 | 往返测试（MIDI→JSON→MIDI→JSON、JSON→MIDI→JSON） | FR-6 | T-4, T-5, T-6 | 待开始 |
| T-8 | 独立子 agent 黑盒验收测试（只读需求文档，不看实现） | 全部 | T-6 | 待开始 |

## 后续版本（不在 v0.1.0 范围）

- 编辑命令、undo/redo、事务、`baseVersion`。
- Clip / 片段模型、局部坐标。
- 离线渲染、WAV、合成器、实时播放。
- 对象 ID 方案与 ADR。
- SMF format 2、SMPTE、SysEx 内容保留、歌词/标记元事件保留。
- 对象编号、`nextId`、命令行 `inspect` / `show` 等查询命令。
