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

## v0.2.0：模型地基（已完成，已发布）

任务按“每个 PR 合入后 CI 仍能通过”切分：替换 `Project` 模型后 `io/cli` 必须改为访问 v2 结构才能编译，当时的现有测试（如 `tests/io/project_json_test.cpp`、`tests/cli_test.cpp`）也断言 v1 JSON 结构，因此 Project v2 数据结构、稳定 ID、JSON v2 与迁移、io/cli 适配、现有测试更新合并为 M-1 在同一个 PR 完成。

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| M-1 | v0.2.0 地基：Project v2 数据结构、稳定 ID、JSON v2 读写与 v1→v2 迁移、io/cli 适配、现有 `tests/` 53 个测试更新到 v2 | v0.2.0 FR-1, FR-7, FR-8（`tests/` 下 53 个测试；`midi2json`/`json2midi` 输出 v2；导入器单 Clip、`ImportReport`/`ExportReport` 保持） | — | 完成 |
| M-2 | TempoMap 换算（tick↔秒↔样本） | v0.2.0 FR-6 | M-1 | 完成 |
| M-3 | Editor：事务、快照 undo/redo、`baseVersion` | v0.2.0 FR-2 | M-1 | 完成 |
| M-4 | 命令集 A：轨道、音符、控制事件、时间线 | v0.2.0 FR-3 | M-3 | 完成 |
| M-5 | 命令集 B：Clip、混音、instrument、automation | v0.2.0 FR-3 | M-3 | 完成 |
| M-6 | 查询接口、命令 JSON、CLI（edit/show/notes/controls）、`testdata/midi/鸟之诗.mid` 往返 | v0.2.0 FR-4, FR-5, FR-8（`鸟之诗.mid` 往返部分） | M-1, M-4, M-5 | 完成 |
| M-7 | 独立黑盒验收套件 `tests/acceptance/` 更新到 v2（人工编译运行，在 PR 贴结果） | v0.2.0 FR-8（`tests/acceptance/` 部分）, NFR-3 | M-6 | 完成 |

## v0.3.0：离线引擎（已完成，已发布）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| E-1 | `engine` 模块与渲染快照：`RenderSnapshot`/`RenderTrack`/`RenderEvent`/`SynthPreset`、`buildRenderSnapshot`（速度/拍号归一化、轨道参数与 `audible`、instrument 解析、automation 过滤、音符展开/Clip 窗口裁剪、事件排序） | v0.3.0 FR-1 | — | 完成 |
| E-2 | `Renderer` 调度与离线渲染：`RenderConfig`、`prepare`（tick→sample、包络采样数、总帧数）、`renderBlock`（事件游标、`Voice` 池、合成、包络、低通）、`renderOffline` → `OfflineRenderResult` | v0.3.0 FR-2（不涉混音的部分）, FR-3, NFR-2 | E-1 | 完成 |
| E-3 | 混音与 automation 渲染：轨道 gain/pan/`audible`、balance law、gain/pan automation 按 sample 线性插值覆盖静态值 | v0.3.0 FR-2（多轨混音验收）, FR-4 | E-2 | 完成 |
| E-4 | `io::WavWriter` 与 CLI `render <project.json> <out.wav>` | v0.3.0 FR-5, FR-6, NFR-6 | E-2 | 完成 |
| E-5 | v0.3.0 验收测试：确定性、block size 无关、事件时序、混音、automation、Clip 窗口、空工程、WAV 头；错误处理与性能（NFR-5/NFR-6 由跨任务实现满足、E-5 验收）；跨平台与依赖由 Linux CI、开发机验证与构建检查覆盖（NFR-2/NFR-4） | v0.3.0 NFR-1, NFR-3, NFR-5 | E-2, E-3, E-4 | 完成 |

## v0.4.0：实时播放（已完成，已发布）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| P-1 | `Renderer` 实时扩展：`prepare` 保存 `TempoMap` 成员；`locate(frame)`（截到 `totalFrames`；清 voice 池含 `filterState`、事件游标、`currentSample`、automation 游标复位）、`frameForTick(tick)`、`positionFrames()` | v0.4.0 FR-2 | — | 完成 |
| P-2 | `platform` 模块与 `AudioDevice` 抽象 + Windows WASAPI 共享模式事件驱动后端 + 非 Windows 抛错实现 | v0.4.0 FR-1, NFR-4 | — | 完成 |
| P-3 | `ClickTrack`：拍点生成（`kProjectPpq`、拍号段、强拍/弱拍、`endTick` 截断）、波形、`reset`/`mix`（绝对帧偏移、上限 8） | v0.4.0 FR-6 | P-1 | 完成 |
| P-4 | `PlaybackSession`：请求标志（`playRequested`/`stopRequested`/`locateRequest`/`metronomeResetRequest`）与块边界处理、`RenderProgram`（`snapshot`→`click`→`renderer`）、流式 `render`（段长 `min(剩余, blockSize, totalFrames)`）、`finished` 语义、节拍器开关与 `click.reset`/`mix` 接线 | v0.4.0 FR-3, FR-4, FR-6（会话接线） | P-1, P-3 | 完成 |
| P-5 | 循环区间与播放中快照切换：`setLoop`/`clearLoop`、区间外起播与回绕（段长 `endFrame` 项、回绕优先于结束）、`updateSnapshot`（`pending` exchange 所有权）、块边界切换（第 1 步）、退休栈 CAS 入栈、`collectRetired` | v0.4.0 FR-5, FR-7 | P-4 | 完成 |
| P-6 | CLI `play <project.json> [--seconds N]` 与测试（假设备、流式与离线逐样本一致等） | v0.4.0 FR-8, NFR-1, NFR-3 | P-2, P-5 | 完成 |

## v0.5.0：命令/查询入口完善（已完成，已发布）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| Q-1 | `io::QueryJson` 补齐与查询请求文件（改现有 `io/include/daw/io/query_json.hpp`、`io/src/query_json.cpp`）：`summary`/`tracks`/`automation`/`run`、`QueryJsonError`；`daw.query` schema 1 解析（8 个查询 op）与结果数组 | v0.5.0 FR-1, FR-2 | — | 完成 |
| Q-2 | CLI `query` 与 `automation`：`query <project.json> <query.json>`（读文件失败 `cannot open file: <path>`）、`automation <project.json> <trackId>`、`printUsage`/`argv` 个数校验、v1 迁移提示 | v0.5.0 FR-3 | Q-1 | 完成 |
| Q-3 | CLI `session` 编辑/查询命令：`Editor` 的 `undoDepth()`/`redoDepth()`、`runSession(Editor&, istream&, ostream&, ostream&, AudioDeviceFactory)` 入口与 `run` 装配、行协议、`batch`/`undo`/`redo`/`status`/`show`/`notes`/`controls`/`automation`/`save`/`help`/`quit` | v0.5.0 FR-4 | Q-1 | 完成 |
| Q-4 | CLI `session` 播放命令与 gateway 预留：`play`/`stop`/`loop`/`metronome`（使用 Q-3 的 `runSession` 入口 + `FakeDevice` 工厂测试）、播放中快照切换、`docs/decisions/0004`、路线图/文档同步 | v0.5.0 FR-5, FR-6 | Q-1, Q-3 | 完成 |

## v0.6.0：MIDI 语义补全（已完成，已发布）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| M-1 | `buildRenderSnapshot` 展开控制事件：clip 窗口内的 CC7/CC11/CC64 与 PitchBend → `RenderEvent`（`ControlChange`/`PitchBend`、`controller`/`value`、`channel`）；`tick`/`channel`/`value` 校验；其他控制事件忽略；事件排序改 `std::stable_sort`；`endTick` 含展开事件；更新两条既有“控制事件被排除”测试 | v0.6.0 FR-1, FR-6 | — | 完成 |
| M-2 | `Renderer` 通道增益：每通道 CC7/CC11 目标 + 5ms 一阶平滑；voice 混音乘通道增益；`locate` 恢复目标并直接置增益；通道隔离 | v0.6.0 FR-2 | M-1 | 完成 |
| M-3 | `Renderer` CC64 延音踏板：`pedalDown`、NoteOff 延音（sustained）、抬起释放该通道 sustained voice、未抬起兜底（`prepare` 追加合成 CC64=0）；总帧数 `hasRelease`/`lastRelease` 规则；`locate` 恢复踏板状态；同 tick 与折叠同 sample 事件顺序组合测试 | v0.6.0 FR-3, FR-5 | M-1 | 完成 |
| M-4 | `Renderer` Pitch Bend：每通道弯音比率（±2 半音，分母 8192），相位逐采样点乘比率；`locate` 恢复；`ScheduledEvent` 加 `controller`/`value` 与 `prepare` 全事件校验；回归与 block size/确定性 | v0.6.0 FR-4, FR-6 | M-1 | 完成 |

## v0.7.0：编辑增强（已完成，已发布）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| N-1 | `Marker` 模型与 `daw.project` v3：`Marker { id, tick, name }`、`Project.markers`、`IdKind::Marker = 'm'`、规范顺序（`tick` → `id` 字典序）、`validateProject`；`ProjectJson::kVersion = 3`、v3 读写（顶层 `markers` 位于 `keySignatures` 与 `tracks` 之间）、v2→v3 与 v1→v3 自动迁移、只写 v3、`LoadResult::sourceVersion` 取代 `migratedFromV1`；CLI 迁移提示 `note: migrated project from version <源版本> to version 3`（含 v2→v3 提示的 `cli_test` 用例）；更新 `project_json_test`/`roundtrip_test`/`roundtrip_migration_test`/`cli_test` 的 schema 版本与迁移断言；新增 `tests/io/project_json_v3_test.cpp`、`tests/core/marker_test.cpp`（含 1000 marker 校验/序列化计时） | v0.7.0 FR-1, FR-6 | — | 完成 |
| N-2 | marker 命令与查询：`add_marker`/`remove_marker`/`set_marker`（`CommandResult::affectedMarkers`、`createdIds`）；`core::query::listMarkers`；`QueryJson::markers` 与 `daw.query` op `list_markers`（共 9 个查询 op）；命令 JSON 3 个新 op；`query_test`/`query_json_test` 追加 | v0.7.0 FR-2 | N-1 | 完成 |
| N-3 | `quantize_notes`：`gridTicks` 1..`kMaxTick`、绝对 tick 0 对齐、半格进位（`2r >= gridTicks`）、只改 `Note.startTick`、`fitsInClip` 校验、`noteIds` 可选；命令 JSON op；`tests/core/editing_commands_test.cpp` 追加（含 1000 音符计时）；`cli_test` 追加 `edit`/`session batch` 用例 | v0.7.0 FR-3 | N-1, N-2 | 完成 |
| N-4 | `split_clip` / `merge_clips`：切点严格在 clip 内、跨切点音符拆成左右两个音符（左保留 ID，右新 `n` ID，新 ID 顺序：新 clip 先 → 跨切点音符按原规范顺序）、控制事件按绝对 tick 归属、计数规则；`merge_clips` 同轨相邻且 first 在前、second 事件相对右移、删 second；命令 JSON 2 个 op；`editing_commands_test.cpp` 追加（含 1000 音符计时）；`cli_test` 追加 `edit`/`session batch` 用例 | v0.7.0 FR-4 | N-1, N-2, N-3 | 完成 |
| N-5 | `Editor::setUndoLimit(limit)`：裁剪最旧快照、`redo_`/`project_`/`version_` 不变；`editor_test` 追加；`command_json_test` 37 个 op 汇总用例（保留原 31 op 用例；6 个新 op 的解析/执行一致性与缺字段/类型错用例） | v0.7.0 FR-5, FR-2, FR-3, FR-4 | N-2, N-3, N-4 | 完成 |
| N-6 | 独立黑盒验收套件更新到 v0.7.0：版本期望 3、`topKeys` 加 `markers`、迁移提示文本（6 处 `find` 断言）、`markers` 往返与 `list_markers`、marker 命令、`quantize_notes`、`split_clip`、`merge_clips`、`unsupported version 4`（`version: 0` 保持不变）；只改 `tests/acceptance/acceptance_test.cpp` | v0.7.0 FR-6, FR-2, FR-3, FR-4 | N-1, N-2, N-3, N-4, N-5 | 完成 |

## v0.8.0：音频能力（已完成，已发布）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| O-1 | `Clip` 新字段、`AudioSource` 与 `daw.project` v4：`ClipKind`（`midi`/`audio`）、`Clip` 8 个新字段（`controlEvents` 之后，带默认值）、`AudioSource { id, path, sampleRate, channels, frameCount }`、`IdKind::AudioSource = 's'`、`Project.audioSources`、`validateProject` 校验（14.1 表与顺序）、`clipKindName`/`parseClipKind`；`ProjectJson::kVersion = 4`（`kProjectVersion = 4`）、v4 读写（顶层 `audioSources`、clip 8 个新键总是写出）、v1/v2/v3→v4 自动迁移、只写 v4；`LoadResult::sourceVersion` 1..4；CLI 迁移提示 `to version 4`；更新 `project_json_test`/`project_json_v3_test`/`roundtrip_test`/`roundtrip_migration_test`/`query_json_test`/`command_json_test`（`queryJsonShowLineAndStructuredResults` 的 `QueryJson` 输出期望）/`cli_test` 的版本、迁移、clip 文本断言；新增 `tests/core/audio_clip_test.cpp`（模型与 `validateProject` 部分）、`tests/io/project_json_v4_test.cpp` | v0.8.0 FR-1, FR-6 | — | 完成 |
| O-2 | 音频源与音频 clip 命令/查询：`add_audio_source`/`remove_audio_source`/`add_audio_clip`/`set_audio_clip`/`set_clip_loop`（`CommandResult.affectedAudioSources`、`createdIds`、错误文本、引用检查）；既有命令对 audio clip 的允许/拒绝与采样器源校验；`core::query::listAudioSources`/`findAudioSource`、`ProjectSummary.audioSources`；`QueryJson::audioSources`/`daw.query` op `list_audio_sources`（10 个查询 op）、`QueryJson::clip`/`track` 输出 8 个新字段；命令 JSON 5 个新 op（共 42 个）；`exportSmf` 跳过 audio clip（`ExportReport.skippedAudioClips`）；`query_test`/`query_json_test`/`command_json_test`/`cli_test` 追加，`audio_clip_test.cpp` 补命令/查询用例 | v0.8.0 FR-2, FR-6 | O-1 | 完成 |
| O-3 | `io::WavReader`：`wav_reader.hpp/.cpp`（`WavData`、`WavParseError`、`parse`/`readFile`）、16-bit PCM 立体声 RIFF/WAVE 解析、未知块跳过、解码 `int16 / 32767`、错误消息；`tests/io/wav_reader_test.cpp`（往返、手算解码、错误、计时） | v0.8.0 FR-4 | — | 完成 |
| O-4 | `buildRenderSnapshot` 音频模型与 MIDI clip 循环：`AudioSourceBuffer`/`AudioSourceTable`、`RenderAudioSource`/`RenderAudioClip`、`RenderTrack.samplerSourceIndex`、`RenderSnapshot.audioSources`/`audioClips`、带表重载与无表兼容行为、校验；MIDI 循环展开（14.5：周期截断 + 窗口截断、`rel >= loopTicks` 隐藏、`noteInstance` k 升序 → 规范序）；`endTick` 纳入音频 clip；`tests/engine/render_snapshot_audio_test.cpp` | v0.8.0 FR-3 | O-1 | 完成 |
| O-5 | `Renderer` 音频 clip 与采样器：`prepare` 校验与换算（14.3/14.6）、音频 clip 逐采样点求值（源偏移/增益/淡入淡出/循环/不乘通道增益）、采样器 voice（`builtin.sampler`、根音 60、步长 `2^((pitch−60)/12)`、线性插值、无 ADSR/低通、NoteOff 瞬间失活、踏板/弯音/通道增益/64 voice 池）、混音顺序、总帧数、`locate`、`PlaybackSession` 流式=离线一致；`tests/engine/renderer_audio_test.cpp` | v0.8.0 FR-3 | O-4 | 完成 |
| O-6 | CLI 接线：`render`/`play`/`session`（含播放中快照更新）通过 `WavReader` 读取被引用音频源（相对路径相对工程文件目录）并构造 `AudioSourceTable`；读取/不匹配错误 `error: ...` 退出 1；无音频工程行为不变；`tests/cli_test.cpp` 追加 | v0.8.0 FR-5, FR-6 | O-3, O-4, O-5 | 完成 |
| O-7 | 独立黑盒验收套件更新到 v0.8.0：夹具改 v4（`audioSources` 空数组、clip 8 个新字段）、`topKeys` 加 `audioSources`（10 项）、版本/迁移/未知版本断言、clip 键列表；新增 v0.8.0 用例（`add_audio_source`/`add_audio_clip`/`set_audio_clip`/`set_clip_loop`、`list_audio_sources`、`get_clip` 新字段、v3→v4 迁移提示、含音频 clip 与采样器的 `render` WAV）；`testV07ListMarkersQueryOp` 的 9-op 查询逐字符期望输出同步 clip 新字段；只改 `tests/acceptance/acceptance_test.cpp` | v0.8.0 FR-6 | O-1, O-2, O-3, O-4, O-5, O-6 | 完成 |

## v0.9.0：效果与插件（已完成，已发布）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| R-1 | `Effect` 模型、参数表与 `daw.project` v5：`EffectKind`/`effectKindName`/`parseEffectKind`、`EffectParameter`、`Effect { id, kind, enabled, parameters }`、`IdKind::Effect = 'f'`、`Track.effects`（`automation` 之后，不排序）、`EffectParameterSpec`/`effectParameterSpecs(EffectKind)`（15.2 参数表）、`validateProject`（15.1 的 5 步校验与消息/路径）；`kProjectVersion = 5`、`ProjectJson::kVersion = 5`、v5 写出（Track 键序 `instrument` → `effects` → `clips`，空 `"effects": [],`、效果对象与参数文本）、v5 解析（`effects` 可省略、类型错误消息）、v1–v4 不解析 `effects`、v4→v5 等迁移、`parseV5`、只写 v5、CLI 迁移提示 `to version 5`；`QueryJson::track`/`tracks` 输出 `effects`（`instrument` 与 `clips` 之间）；更新 `project_json_test`/`project_json_v3_test`/`project_json_v4_test`/`roundtrip_test`/`query_json_test`/`command_json_test`/`cli_test` 的版本、迁移与 Track 文本断言；新增 `tests/core/effect_test.cpp`、`tests/io/project_json_v5_test.cpp` | v0.9.0 FR-1, FR-4 | — | 完成 |
| R-2 | 效果命令与命令 JSON：`add_effect`/`remove_effect`/`set_effect_enabled`/`set_effect_param`/`move_effect`（`CommandResult.affectedEffects`、`createdIds`、默认参数、参数覆盖、错误文本、`remove_track` 计数）；`isKnownOp` 共 47 个 op；`commandJsonParsesAllFortySevenOps`（保留 42 op 用例）与 5 个新 op 解析/执行一致性/缺字段/类型错；`effect_test` 追加；`command_json_test`/`cli_test` 追加 | v0.9.0 FR-2 | R-1 | 完成 |
| R-3 | `RenderSnapshot` 效果模型与 `effects.hpp/.cpp`：`RenderTrack.effects`（末尾）、`buildRenderSnapshot` 拷贝与校验（`render snapshot: effect '<id>' has invalid parameters`/`parameter '<name>' is out of range`）；新 `engine/include/daw/engine/effects.hpp`、`engine/src/effects.cpp`（4 个效果系数与按 15.3 的状态机、`prepare` 系数/缓冲预分配、状态初值/复位）；`tests/engine/render_snapshot_effects_test.cpp` | v0.9.0 FR-3 | R-1 | 完成 |
| R-4 | `Renderer` 效果链：`prepare` 校验（`RenderSnapshot: effect ...` 前缀含 `has unknown kind`）、效果状态初始化与预分配、每采样点 ⑦ 每轨效果链（post-fader、按 `trackIndex` 升序、`enabled == false` 旁路）、`locate` 复位效果状态、无效果轨道恒等（无效果工程与 v0.8.0 逐字节一致）、`PlaybackSession` 流式=离线与循环/快照切换复位；`tests/engine/renderer_effects_test.cpp` | v0.9.0 FR-3 | R-3 | 完成 |
| R-5 | 独立黑盒验收套件更新到 v0.9.0：夹具版本 5、Track `effects` 文本/键列表、迁移提示 `to version 5`、未知版本 6、`query` Track 输出 `"effects":[]`；新增 v0.9.0 用例（效果命令与错误、`get_track`/`list_tracks` 输出 `effects`、v4→v5 迁移提示、含 `delay`/`eq` 的 `render` 与干声比较及 `enabled:false` 等于干声）；只改 `tests/acceptance/acceptance_test.cpp` | v0.9.0 FR-4, FR-1, FR-2, FR-3 | R-1, R-2, R-3, R-4 | 完成 |


## v0.9.1：审计修复（已完成，已发布）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| V-1 | `Renderer::prepare` 强异常安全 + 分配失败注入：`prepare` 全部可能抛出的步骤先在局部对象完成，全部成功后一次提交 `Impl`（任何抛错保留旧 prepared 状态或未准备状态，`positionFrames()`/`totalFrames()`/`renderBlock()` 行为不变）；`tests/allocation_hook.hpp` 增加 `failAllocationsAfter(n)`/`clearAllocationFailure()`，`tests/engine/click_track_test.cpp` 的全局 `operator new` 读取开关；新增 `tests/engine/renderer_prepare_exception_test.cpp`（校验错误路径 + 逐分配点注入失败 + 未准备态保持 + 自检） | v0.9.1 FR-2 | — | 完成 |
| V-2 | `PlaybackSession` 内存序与 `automation` lane 唯一性：`engine/src/playback.cpp` 音频线程对 `playing_`/`finished_`/`positionFrames_`/`totalFrames_` 的 store 改 `release`（构造函数 `totalFrames_` 同），getter 保持 `acquire`；`core/src/document.cpp` 的 `Validator::checkTrack` 对重复 `automation` lane 报 `automation parameter '<parameter>' is duplicated at /tracks/<ti>/automation/<ai>`（`<` 仍报 `automation must be sorted by parameter`，位置不变）；`tests/core/document_test.cpp` 与 `tests/io/project_json_test.cpp` 追加用例 | v0.9.1 FR-1, FR-3 | — | 完成 |
| V-3 | 目录路径与 `WavWriter` 上限：`ProjectJson::loadFile`/`CommandJson::loadFile`/`SmfReader::readFile`/CLI `runQueryFile` 对目录报 `cannot open file: <path>`（各前缀同现有）；`ProjectJson::save` 报 `ProjectJsonError("Project JSON: output path is a directory: <path>")`、CLI `writeBytesAtomically` 报 `std::runtime_error("output path is a directory: <path>")`（均在创建 `.tmp` 之前，目录保留、无 `.tmp`）；`WavWriter::validate` 增加 `sampleRate > 0x3FFFFFFF` → `std::invalid_argument("WavWriter: sampleRate exceeds 32-bit byteRate limit")`（在 `sampleRate <= 0` 后、`frameCount` 溢出检查前）；`tests/io/project_json_test.cpp`/`command_json_test.cpp`/`smf_reader_test.cpp`/`wav_writer_test.cpp`/`tests/cli_test.cpp` 追加用例 | v0.9.1 FR-4, FR-5 | — | 完成 |
| V-4 | CLI `play` 观察 `device->running()` 与 `runPlay` 入口：`cli/cli_app.cpp` 等待循环加 `device->running()`（设备线程退出按播完路径 `session.stop()`/`device->stop()` 返回 0）；新增 `int daw::cli::runPlay(const std::filesystem::path&, bool hasSeconds, double seconds, AudioDeviceFactory)`（`cli/cli_app.hpp` 声明；异常在内部捕获输出 `error: <message>` 返回 1，工厂返回空指针输出 `error: audio device factory returned null` 返回 1），`run()` 的 `play` 分支调用它；`tests/cli_test.cpp` 追加自定义设备（`running()` 变 false）与错误路径用例 | v0.9.1 FR-6 | — | 完成 |
| V-5 | 独立黑盒验收套件追加 v0.9.1 可见行为检查（重复 `automation` lane 的工程读取报错、`query`/`show`/`edit`/`midi2json`/`json2midi` 的目录路径错误消息与目录保留）并跑全过；只改 `tests/acceptance/acceptance_test.cpp` | v0.9.1 FR-3, FR-4 | V-1, V-2, V-3, V-4 | 完成 |


## v0.9.2：测试反馈修复（已冻结，待实现）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| X-1 | 原子写与 NUL 检查：`io/src/project_json.cpp`、`io/src/wav_writer.cpp`、`cli/cli_app.cpp` 三处写入口改为「创建临时文件前 `is_directory` 检查 → `fopen("<目标文件名>.<N>.tmp", "wbx")` 独占创建（N 1..32）→ 写 → `rename` 替换；失败只删本次临时文件、不先 `remove(path)`；`ProjectJson::read`/`CommandJson::parse`/`QueryJson::run` 输入含原始 `0x00` 字节报 `<前缀> invalid JSON: raw NUL byte in input`；测试 `tests/io/project_json_test.cpp`/`wav_writer_test.cpp`/`command_json_test.cpp`/`query_json_test.cpp`/`tests/cli_test.cpp` | v0.9.2 FR-1, FR-6 | — | 待开始 |
| X-2 | 跨目录另存重算音频源路径：`cli/cli_app.cpp` 的 `editProject` 与 `session save` 写盘前按 17.2 把相对 `audioSources[].path` 重算为相对新输出目录（`/` 分隔 UTF-8，绝对路径不变、同目录不改、保存失败不改内存工程）；`runSession` 公开签名不变（内部上下文传原工程目录）；测试 `tests/cli_test.cpp` | v0.9.2 FR-2 | — | 待开始 |
| X-3 | 非 UTF-8 轨道名与 SMF 数据字节校验：`io/src/midi_importer.cpp` 的 `importSmf` 对非法 UTF-8 `Track.name` 替换为 `Track <N>` 并写 warning `SMF track <N>: non-UTF-8 track name replaced with "Track <N>"`（严格的 UTF-8 校验）；`io/src/smf_reader.cpp` 通道消息数据字节 `>= 0x80` 抛 `SmfParseError("SMF: data byte out of range: 0xNN")`（显式/ running status 共用，元事件/SysEx/系统消息/VLQ 不检查）；测试 `tests/io/midi_importer_test.cpp`、`tests/io/smf_reader_test.cpp`、`tests/cli_test.cpp` | v0.9.2 FR-3, FR-12 | — | 待开始 |
| X-4 | `Editor` 强异常安全与 `nextId` 上限：`core/src/editor.cpp` 的 `executeBatch`/`undo`/`redo` 先完成可抛的历史存储再提交状态（任何抛出含 `std::bad_alloc` 后 `project()`/`version()`/栈不变）；`core/src/document.cpp` 的 `allocateId` 在 `nextId >= kMaxIdSequence` 时抛 `std::out_of_range("ID sequence exhausted")` 且不改 `nextId`；测试 `tests/core/editor_test.cpp`（`failAllocationsAfter` 逐点注入）、`tests/core/document_test.cpp`、`tests/io/project_json_test.cpp`（`allocateId(nextId = kMaxIdSequence)` 断言改抛错；`v1MigrationShiftsRelativeTicksAndClampsLength` 的 `lengthTicks == 600` → `601`） | v0.9.2 FR-4, FR-5 | — | 待开始 |
| X-5 | `eq` 按采样率校验与旁路效果 `reset`：`engine/src/effects.cpp` 的 `EffectProcessor::prepare` 对 `eq` 非恒等频段检查 `2.0 * freqHz < sampleRate`，不满足抛 `prefix + "effect '<id>' parameter '<name>' is out of range for sampleRate"`（low → mid → high 首个）；恒等段不检查；`EffectProcessor::reset()` 在 `bypassed_` 时直接返回；测试 `tests/engine/render_snapshot_effects_test.cpp` / `renderer_effects_test.cpp` / `renderer_locate_test.cpp`（含宽松耗时上界） | v0.9.2 FR-7, FR-11 | — | 待开始 |
| X-6 | 导入 `lengthTicks` 覆盖最后控制事件：`io/src/midi_importer.cpp` 的 `clipContentLength` 改为 `max(note.end, control.tick + 1)`；`io/src/project_json.cpp` 的 `migrateV1` 同公式（零跨度取 1、上限截断不变）；测试 `tests/io/midi_importer_test.cpp`（`pedal.mid` 字节 → `lengthTicks == 961`、渲染 26400 帧；控制事件 tick 0 独有轨道 → 1）与既有 `tests/acceptance/acceptance_test.cpp` 两处长度断言更新（`0` → `1`、`400` → `401`） | v0.9.2 FR-8 | — | 待开始 |
| X-7 | `session` 设备退出清理与 `TempoMap` 精确累计：`cli/cli_app.cpp` 的 `runSession` 每条非空命令前若 `active && !device->running()` 先清理为 `inactive`（不输出 `stopped`、保留 loop/metronome 配置）；`core/src/tempo_map.cpp` 改为整数「微秒·tick」精确累计、`framesForTick` 对精确有理数 `llround` 半离零（不用 GCC 专用扩展），等价分段结果完全一致；测试 `tests/cli_test.cpp`、`tests/core/tempo_map_test.cpp`（3082 tick → 96313、多插同速分段全 tick 相等、精确有理数基准对照） | v0.9.2 FR-9, FR-10 | — | 待开始 |
| X-8 | 独立黑盒验收套件追加 v0.9.2 可见行为检查：非 UTF-8 轨道名导入（`midi2json` 成功、stderr warning、`show` 可读）、末尾 CC64 渲染帧数（`render` 得到 26400 帧）、含原始 NUL 的工程/命令/查询文件被拒（`error: ... invalid JSON: raw NUL byte in input`）、`edit` 跨目录另存后 `render` 同源、`json2midi`/`render` 不覆盖预置的 `<目标>.tmp`；只改 `tests/acceptance/acceptance_test.cpp` | v0.9.2 FR-1, FR-2, FR-3, FR-6, FR-8 | X-1..X-7 | 待开始 |


## v0.9.2：测试反馈修复（已冻结，待实现）

| 编号 | 任务 | 需求 | 依赖 | 状态 |
|---|---|---|---|---|
| X-1 | 原子写与 NUL 检查：`io/src/project_json.cpp`、`io/src/wav_writer.cpp`、`cli/cli_app.cpp` 三处写入口改为「创建临时文件前 `is_directory` 检查 → `_wfopen(..., L"wbx")`（Windows）/ `fopen(..., "wbx")` 独占创建 `<目标文件名>.<N>.tmp`（N 1..32）→ 写 → `rename` 替换；失败只删本次临时文件、不先 `remove(path)`；`ProjectJson::read`/`CommandJson::parse`/`QueryJson::run` 输入含原始 `0x00` 字节报 `<前缀> invalid JSON: raw NUL byte in input`；测试 `tests/io/project_json_test.cpp`/`wav_writer_test.cpp`/`command_json_test.cpp`/`query_json_test.cpp`/`tests/cli_test.cpp` | v0.9.2 FR-1, FR-6 | — | 待开始 |
| X-2 | 跨目录另存重算音频源路径：`cli/cli_app.cpp` 的 `editProject` 与 `session save` 写盘前按 17.2 把相对 `audioSources[].path` 重算为相对新输出目录（`/` 分隔 UTF-8，绝对路径不变、同目录不改、保存失败不改内存工程）；`runSession` 公开签名不变（内部上下文传原工程目录）；测试 `tests/cli_test.cpp` | v0.9.2 FR-2 | — | 待开始 |
| X-3 | 非 UTF-8 轨道名与 SMF 数据字节校验：`io/src/midi_importer.cpp` 的 `importSmf` 对非法 UTF-8 `Track.name` 替换为 `Track <N>` 并写 warning `SMF track <N>: non-UTF-8 track name replaced with "Track <N>"`（严格的 UTF-8 校验）；`io/src/smf_reader.cpp` 通道消息数据字节 `>= 0x80` 抛 `SmfParseError("SMF: data byte out of range: 0xNN")`（显式/ running status 共用，元事件/SysEx/系统消息/VLQ 不检查）；测试 `tests/io/midi_importer_test.cpp`、`tests/io/smf_reader_test.cpp`、`tests/cli_test.cpp` | v0.9.2 FR-3, FR-12 | — | 待开始 |
| X-4 | `Editor` 强异常安全与 `nextId` 上限：`core/src/editor.cpp` 的 `executeBatch`/`undo`/`redo` 先完成可抛的历史存储再提交状态（任何抛出含 `std::bad_alloc` 后 `project()`/`version()`/栈不变）；`core/src/document.cpp` 的 `allocateId` 在 `nextId >= kMaxIdSequence` 时抛 `std::out_of_range("ID sequence exhausted")` 且不改 `nextId`；测试 `tests/core/editor_test.cpp`（`failAllocationsAfter` 逐点注入）、`tests/core/document_test.cpp`、`tests/io/project_json_test.cpp`（`allocateId(nextId = kMaxIdSequence)` 断言改抛错；`v1MigrationShiftsRelativeTicksAndClampsLength` 的 `lengthTicks == 600` → `601`） | v0.9.2 FR-4, FR-5 | — | 待开始 |
| X-5 | `eq` 按采样率校验与旁路效果 `reset`：`engine/src/effects.cpp` 的 `EffectProcessor::prepare` 对 `eq` 非恒等频段检查 `2.0 * freqHz < sampleRate`，不满足抛 `prefix + "effect '<id>' parameter '<name>' is out of range for sampleRate"`（low → mid → high 首个）；恒等段不检查；`EffectProcessor::reset()` 在 `bypassed_` 时直接返回；测试 `tests/engine/render_snapshot_effects_test.cpp` / `renderer_effects_test.cpp` / `renderer_locate_test.cpp`（含宽松耗时上界） | v0.9.2 FR-7, FR-11 | — | 待开始 |
| X-6 | 导入 `lengthTicks` 覆盖最后控制事件：`io/src/midi_importer.cpp` 的 `clipContentLength` 改为 `max(note.end, control.tick + 1)`；`io/src/project_json.cpp` 的 `migrateV1` 同公式（零跨度取 1、上限截断不变）；测试 `tests/io/midi_importer_test.cpp`（`pedal.mid` 字节 → `lengthTicks == 961`、渲染 26400 帧；控制事件 tick 0 独有轨道 → 1）与既有 `tests/acceptance/acceptance_test.cpp` 两处长度断言更新（`0` → `1`、`400` → `401`） | v0.9.2 FR-8 | — | 待开始 |
| X-7 | `session` 设备退出清理与 `TempoMap` 精确累计：`cli/cli_app.cpp` 的 `runSession` 每条非空命令前若 `active && !device->running()` 先清理为 `inactive`（不输出 `stopped`、保留 loop/metronome 配置）；`core/src/tempo_map.cpp` 改为 64 位整数「微秒·tick」精确累计（`U = q·D + r` 商余、`tick > kMaxTick` 夹取）、`framesForTick` 用整数 `llround` 半离零（不用 GCC 专用扩展），等价分段结果完全一致；测试 `tests/cli_test.cpp`、`tests/core/tempo_map_test.cpp`（3082 tick → 96313、多插同速分段全 tick 相等、精确有理数基准对照） | v0.9.2 FR-9, FR-10 | — | 待开始 |
| X-8 | 独立黑盒验收套件追加 v0.9.2 可见行为检查：非 UTF-8 轨道名导入（`midi2json` 成功、stderr warning、`show` 可读）、末尾 CC64 渲染帧数（`render` 得到 26400 帧）、含原始 NUL 的工程/命令/查询文件被拒（`error: ... invalid JSON: raw NUL byte in input`）、`edit` 跨目录另存后 `render` 同源、`json2midi`/`render` 不覆盖预置的 `<目标>.tmp`；只改 `tests/acceptance/acceptance_test.cpp` | v0.9.2 FR-1, FR-2, FR-3, FR-6, FR-8 | X-1..X-7 | 待开始 |

## 后续版本

见 `docs/roadmap.md` 第 4 节阶段 1–8（1 离线引擎、2 实时播放、3 命令/查询入口完善、4 MIDI 语义补全、5 编辑增强、6 音频能力、7 效果与插件、8 Android 音频后端）；NDK 交叉编译与 Android 后端在阶段 8 一起做。阶段 6 的音频能力已在 v0.8.0 发布（音频 clip、MIDI clip 循环、WAV 读取、基础采样器，ADR-0007 决策 1）；流式磁盘读取与时间拉伸/变调推迟到后续版本（v0.9.0 候选）。
