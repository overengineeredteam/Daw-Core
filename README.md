# Daw-Core

平台无关的 DAW 核心，C++20。长期目标是 Android 优先的完整 DAW；当前只做核心库，UI 与平台壳延后。

## 当前版本

**v0.10.0：Android 音频后端**（已发布，2027-01-01：AAudio 音频后端（`platform` 的 Android 实现 + 可注入的 AAudio 函数表用于假实现单测）、自动保存与崩溃恢复（`io` 的自动保存槽与恢复入口、`daw.project` 流/字节串写读入口）、CLI `autosave save`/`recover` 与黑盒验收 `testV010`、生命周期回调约定（`platform` 的音频焦点丢失/设备热插拔/前后台约定）、Android NDK 交叉编译 preset `android-arm64`；不改 `daw.project` schema/命令/查询/正常输出；发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象另立后续；真机播放与前后台切换留待未来的 Android 壳验收）

**v0.9.2：测试反馈修复**（已发布，2026-12-31：修 issue #128 的 12 项：原子写唯一临时文件、跨目录另存重算音频源路径、非 UTF-8 轨道名替换警告、`Editor` 历史栈分配失败不变、`nextId` 上限、JSON 原始 NUL 拒绝、`eq` 按采样率校验频段频率、导入 `lengthTicks` 覆盖最后控制事件、`session` 设备退出清理、`TempoMap` 精确累计、旁路效果不参与 `locate` 重置、SMF 数据字节 7 位校验；验收套件追加 v0.9.2 检查、3206 检查；issue #128 第 13/14/16 项为设计取舍不改、第 15 项补往返保证范围文档；不改数据结构/schema/命令/查询/正常输出）
**v0.9.1：审计修复**（已发布，2026-12-30：修复 6 项实现与冻结文档不一致的问题：`PlaybackSession` 状态发布 release/acquire、`Renderer::prepare` 强异常安全、`automation` lane 唯一性、文件读写目录路径、`WavWriter` 的 `sampleRate` 上限、CLI `play` 观察设备退出；验收套件追加 v0.9.1 检查、3099 检查；不改数据结构/schema/命令/查询/正常输出）

**v0.9.0：效果与插件**（已发布，2026-12-29：`Effect` 模型、`Track.effects` 插入链与 `daw.project` v5（v1–v4 自动迁移）；Track JSON 输出 `effects` 与效果命令 `add/remove_effect`/`set_effect_enabled`/`set_effect_param`/`move_effect`（命令 JSON 47 op）；内置效果 `eq`/`compressor`/`delay`/`reverb` 与 `Renderer` 每轨效果链；验收套件更新到 v0.9.0、3076 检查；发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象推迟到 v0.10.0）

**v0.8.0：音频能力**（已发布，2026-12-28：音频 clip 数据模型（`Clip.kind`、源引用、源偏移、增益、淡入淡出、循环）与 `Project.audioSources`；`daw.project` v4（v1/v2/v3 自动迁移）；音频命令 `add/remove_audio_source`/`add/set_audio_clip`/`set_clip_loop` 与查询 `list_audio_sources`；MIDI clip 循环；`io::WavReader`；基础采样器 `builtin.sampler`；CLI 音频源接线；验收套件更新到 v0.8.0、2789 检查；流式磁盘读取与时间拉伸/变调推迟到后续版本）

**v0.7.0：编辑增强**（已发布，2026-12-27：`Marker` 模型与 `daw.project` v3（v1/v2 自动迁移）；marker 命令 `add/remove/set_marker` 与查询 `list_markers`；量化命令 `quantize_notes`；clip 切分/合并 `split_clip`/`merge_clips`；`Editor::setUndoLimit`；验收套件更新到 v0.7.0、2505 检查）

**v0.6.0：MIDI 语义补全**（已发布，2026-12-27：`buildRenderSnapshot` 展开 CC7/CC11/CC64 与 Pitch Bend 并改为稳定排序；`Renderer` 消费 CC7/CC11 通道增益（5ms 平滑）、CC64 延音踏板与总帧数规则、Pitch Bend（±2 半音）；`locate`/快照切换恢复通道状态；Program Change/Pressure 不消费、SysEx 不进模型）

**v0.5.0：命令/查询入口完善**（已发布，2026-12-26：`daw.query` 与 `QueryJson::run`、CLI `query`/`automation`、`daw_cli session` 交互式会话（编辑/查询/播放命令）、gateway 边界预留）

**v0.4.0：实时播放**（已发布，2026-12-25：`platform` `AudioDevice` 与 WASAPI 后端、`Renderer` 实时扩展、`ClickTrack` 节拍器、`PlaybackSession` 走带/流式渲染/循环与快照切换、CLI `play`）

**v0.3.0：离线引擎**（已发布，2026-12-25：`engine` 渲染快照、`Renderer` 调度/合成/混音/automation、`io` `WavWriter`、CLI `render`、验收套件更新）

**v0.2.0：模型地基**（已发布，2026-12-24：Project v2 模型、稳定 ID、JSON v2 与 v1 迁移、TempoMap 换算、Editor 事务与 undo/redo、命令集 A/B（全部 31 个编辑命令）、查询接口与命令 JSON、CLI `edit`/`show`/`notes`/`controls`、验收套件更新到 v2）

**v0.1.0：MIDI ↔ JSON 双向转换**（已发布，2026-12-21）

- SMF（`.mid`，format 0/1）解析为 SMF 原始模型
- MIDI → `Project`（`ImportReport` 记录转换结果与告警）
- `Project` ↔ `daw.project` JSON v5（读取 v1–v4 时自动迁移为 v5）；v5 含 Clip（MIDI 与音频 clip）、稳定 ID、混音字段、instrument、效果插入链 `effects`、automation lane、marker、音频源 `audioSources`
- `Project` → SMF format 1 导出（`ExportReport`）
- CLI：`daw_cli midi2json <in.mid> <out.json>`、`daw_cli json2midi <in.json> <out.mid>`；另有 `edit`/`show`/`notes`/`controls`/`automation`/`query`/`session`、离线渲染 `render <project.json> <out.wav>` 与实时播放 `play <project.json> [--seconds N]`
- 往返一致性：`MIDI → JSON → MIDI → JSON`、`JSON → MIDI → JSON` 语义逐字段相等（`JSON → MIDI → JSON` 的无损保证以同一轨道同一通道同一音高的音符不嵌套/重叠为约束；SMF 普通 `NoteOff` 不带音符实例 ID，超出该约束时不做逐字段相等保证，见 `docs/data-models.md` 17.13）

## 构建与测试

```bash
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

## 用法

```bash
build/dev/bin/daw_cli.exe midi2json input.mid project.json
build/dev/bin/daw_cli.exe json2midi project.json output.mid
build/dev/bin/daw_cli.exe edit project.json commands.json output.json   # commands.json 顶层 baseVersion 须为 0
build/dev/bin/daw_cli.exe show project.json
build/dev/bin/daw_cli.exe notes project.json <clipId>
build/dev/bin/daw_cli.exe controls project.json <clipId>
build/dev/bin/daw_cli.exe query project.json query.json
build/dev/bin/daw_cli.exe automation project.json <trackId>
build/dev/bin/daw_cli.exe session project.json   # 交互式会话（无提示符；stdin 逐行命令，quit 退出）
build/dev/bin/daw_cli.exe render project.json out.wav
build/dev/bin/daw_cli.exe play project.json --seconds 5   # 实时播放（Windows WASAPI）
```

## 文档

- [路线图与范围](docs/roadmap.md)
- [需求](docs/requirements.md)
- [数据模型](docs/data-models.md)
- [ADR-0001：模型 v2 决策](docs/decisions/0001-model-v2-decisions.md)
- [ADR-0002：离线引擎决策](docs/decisions/0002-offline-engine-decisions.md)
- [ADR-0003：实时播放决策](docs/decisions/0003-realtime-playback-decisions.md)
- [ADR-0004：命令/查询入口决策](docs/decisions/0004-command-query-surface-decisions.md)
- [ADR-0005：MIDI 语义补全决策](docs/decisions/0005-midi-semantics-decisions.md)
- [ADR-0006：编辑增强决策](docs/decisions/0006-editing-enhancement-decisions.md)
- [ADR-0007：音频能力决策](docs/decisions/0007-audio-capability-decisions.md)
- [ADR-0008：效果与插件决策](docs/decisions/0008-effects-decisions.md)
- [ADR-0009：审计修复决策](docs/decisions/0009-audit-fix-decisions.md)
- [ADR-0010：测试反馈修复决策](docs/decisions/0010-test-feedback-fix-decisions.md)
- [ADR-0011：Android 音频决策](docs/decisions/0011-android-audio-decisions.md)
- [Backlog](docs/backlog.md)
- [开发约束](CLAUDE.md)

## 范围

本仓库仅负责平台无关的 C++ 核心库。当前已有代码的模块是 `core/`、`io/`、`engine/`、`platform/`、`cli/`；`gateway/` 更晚。Android 应用壳、UI 与语音前端不在本仓库。详见 [路线图](docs/roadmap.md)。

## 技术方向

C++20 · CMake · Ninja · GCC（开发期）· Android NDK（AAudio，见 ADR-0011）。核心不依赖 JUCE。
