# Daw-Core 路线图与仓库范围

- 状态：已确认（2026-12-23 冻结；2027-01-01 更新：v0.9.2 已发布、v0.10.0 Android 音频后端设计冻结，当前状态见第 6 节）
- 说明：本文档定义 `daw-core` 仓库的边界、整体功能范围与分阶段路线。单版本的可验收需求写入 `docs/requirements.md`。

## 1. 定位与边界

`daw-core` 是平台无关的 C++20 DAW 核心库。目标形态为**线性时间线、MIDI 优先、Android 长期优先**。

**本仓库负责**：

- `core`：文档模型、编辑命令、事务 undo/redo、查询、时间与 tempo 换算
- `io`：SMF、工程 JSON、命令 JSON、WAV
- `engine`：快照、调度、合成器、混音、离线渲染、实时播放会话
- `platform`：音频设备抽象与各平台后端（Windows WASAPI、Android Oboe/AAudio 等）
- `cli`：开发期命令行驱动
- `gateway`（后续）：统一命令/查询接口的边界适配层
- 测试、测试语料、设计文档

**不在本仓库负责**：

- Android 应用壳、UI、Gradle/Kotlin 工程、权限、生命周期、商店发布
- 语音识别（ASR）、意图解析、LLM（大语言模型）集成、语音前端；它们作为外部客户端通过统一命令/查询接口接入
- 第三方插件加载、扫描、宿主与授权
- 打包、签名、分发

## 2. 外部需求对设计的约束

### 2.1 Android 长期优先

- 音频设备以回调抽象为主，不假设 JACK（Linux 上的音频连接框架）；引擎自带调度。
- 进程可能随时被终止：文档状态应可序列化，并有自动保存/恢复入口（撤销状态先只保存在内存，序列化持久化留到后续版本）；保存接口不假设只能用本地文件路径（预留流/字节串入口），供 Android 存储访问框架（SAF）使用。
- 实时路径按低延迟、低内存设计：固定容量、voice 上限、无分配/加锁/IO。
- 阶段 8 起 CI 需要 Android NDK（Clang）交叉编译验证；NDK 交叉编译任务放在阶段 8「Android 音频后端」加入（不在阶段 2 实时播放加入，避免阶段 2 范围膨胀与引入全局依赖）。
- Android 没有桌面级插件生态：内置合成器与效果优先，插件宿主延后。

### 2.2 语音助手接入

- UI、脚本、agent、语音助手必须走同一套命令/查询接口；CLI 只是其中一个消费者。
- 命令校验在前、失败无副作用、返回结构化错误与影响计数。
- 一次外部请求 = 一个事务 = 一步 undo；支持批量命令。
- 查询接口与命令接口同等重要：结构化、只读、版本化。
- 命令/查询的 JSON schema 显式版本化，不暴露内部布局。

## 3. 整体功能范围

按能力类别归入下列阶段（阶段定义见第 4 节）：

| 能力类别 | 内容摘要 | 所属阶段 |
|---|---|---|
| 时间线与传输 | 走带、循环、节拍器、tempo/拍号/调号、tick 换算 | 0、1、2 |
| 作品模型 | 轨道、Clip、音符、控制事件、混音字段、instrument、automation | 0 |
| 编辑 | 命令、事务 undo/redo、查询、量化、marker | 0、3、5 |
| 引擎 | 快照、调度、合成器、混音、自动化、离线渲染、实时播放、MIDI 语义 | 1、2、4 |
| I/O 与设备 | SMF、工程 JSON、命令 JSON、WAV、音频设备 | 0、1、2、3 |
| 工程与质量 | schema 迁移、版本化、测试、CI、NDK 交叉编译 | 0、8 |
| 音频与插件 | 音频 clip、采样器、内置效果、延迟补偿、插件宿主 | 6、7 |
| 平台 | Android 音频后端、后台播放、自动保存与崩溃恢复 | 8 |

## 4. 分阶段路线

| 阶段 | 名称 | 核心内容 | 退出标准 |
|---|---|---|---|
| 0 | 模型地基（v0.2.0） | `Project` 扩展为可编辑权威模型：Clip（局部 tick）、稳定 ID、轨道混音字段、乐器引用、automation lane；`Editor` 命令 + 事务 undo/redo + `baseVersion`；查询接口；tick↔秒↔样本换算与 tempo map；工程 schema 迁移；命令/查询 JSON 与 CLI 入口 | 所有修改经命令；undo/redo 往返一致；旧 v1 JSON 可迁移读取；命令/查询接口版本化并有测试 |
| 1 | 离线引擎（v0.3.0） | `RenderSnapshot`、采样级调度、内置合成器（`default` 预设：正弦 + ADSR（起音/衰减/保持/释放四段包络）；`0 < cutoffHz < 0.45 × sampleRate` 时一阶低通）、混音、自动化逐样本求值、WAV 导出、块大小无关与确定性测试 | 离线渲染结果与手算参考一致（golden 断言，即与预存的参考输出逐样本比对；对应 `docs/requirements.md` v0.3.0 FR-3 验收的 240/4079/12000/14399 采样点包络取值）；混音/automation 验收按 `docs/requirements.md` v0.3.0 FR-4；不同块大小结果一致；空工程输出合法 WAV |
| 2 | 实时播放（v0.4.0） | `PlaybackSession`（play/stop/locate）、不可变快照原子切换与无锁退役、循环区间、节拍器、locate 状态复位；`AudioDevice` 抽象 + Windows WASAPI 共享模式后端；CI 保持 `ubuntu-latest`（假设备测会话），Android NDK 交叉编译挪到阶段 8 | 无循环/无节拍器/无定位时流式与离线逐样本一致；播放中切换快照位置保留、不追音（后续版本做交叉淡化）；Windows 开发机 `daw_cli play` 可听音 |
| 3 | 命令/查询入口完善（v0.5.0） | 查询请求文件 `daw.query`（8 个查询 op）与 `QueryJson::run`；CLI `query`/`automation`；`daw_cli session` 交互式编辑/查询/播放（`batch`/`undo`/`redo`/`status`/`show`/`notes`/`controls`/`automation`/`save`/`play`/`stop`/`loop`/`metronome`，`Editor::undoDepth`/`redoDepth`）；命令 JSON 保持 schema 1；gateway 边界在 ADR-0004 预留（不建目录） | 查询请求文件与 `QueryJson` 逐字符一致；`query`/`automation`/`session` 由 stdin/参数驱动测试；既有命令 JSON 与 CLI 行为不变 |
| 4 | MIDI 语义补全（v0.6.0） | 引擎消费 CC7/CC11（通道增益，5ms 平滑）、CC64（延音踏板）、Pitch Bend（±2 半音）；Snapshot 展开这四类控制事件；`locate`/快照切换恢复通道状态；总帧数按 `lastRelease` 规则；Program Change/Pressure 保持存储不消费，SysEx 不进模型（2026-12-26 范围调整：原「Program Change/Pressure/SysEx 文档存储与基础消费」收窄为只消费四项） | 各控制器独立测试、通道隔离、定位与快照切换恢复；无控制事件工程与 v0.5.0 逐字节一致 |
| 5 | 编辑增强（v0.7.0） | 量化（`quantize_notes`，绝对 tick 0 对齐网格、半格进位）、clip 切分/合并（`split_clip`/`merge_clips`，跨切点音符拆成两个）、marker（`Marker { id, tick, name }`、`Project.markers`、`daw.project` v3 与 v1/v2→v3 迁移、`add/remove/set_marker`、`list_markers`）、撤销栈上限（`Editor::setUndoLimit`）；clip 循环推迟到阶段 6、轨道分组/总线推迟到阶段 7（2026-12-27 范围调整，ADR-0006 决策 1） | 编辑命令有命令级测试；验收套件更新到 v0.7.0 |
| 6 | 音频能力（v0.8.0） | 音频 clip 数据模型（`Clip.kind`、`sourceId`、`sourceOffsetTicks`、`gain`、`fadeInTicks`/`fadeOutTicks`、`loopEnabled`/`loopTicks`，`Project.audioSources`，`daw.project` v4 与 v1/v2/v3→v4 迁移，`add/remove_audio_source`、`add/set_audio_clip`、`set_clip_loop`、`list_audio_sources`）、MIDI clip 循环（快照展开）、WAV 读取（`io::WavReader`，16-bit PCM 立体声）、基础采样器（`builtin.sampler`，根音 60、重采样、线性插值）；流式磁盘读取与时间拉伸/变调推迟到后续版本（2026-12-28 范围调整，ADR-0007 决策 1） | 音频 clip 与 MIDI 同时间线混合渲染；离线与实时一致；验收套件更新到 v0.8.0 |
| 7 | 效果与插件（v0.9.0） | 内置效果（`eq`/`compressor`/`delay`/`reverb`，DSP 公式见 `docs/data-models.md` 15.3）、每轨插入链（`Track.effects`，post-fader）、`daw.project` v5 与 v1–v4→v5 迁移、效果命令 `add/remove_effect`/`set_effect_enabled`/`set_effect_param`/`move_effect`、Track JSON 输出 `effects`；发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象推迟到 v0.10.0（2026-12-29 范围调整，ADR-0008 决策 1） | 效果可序列化进快照并在 `Renderer` 中渲染；无效果工程与 v0.8.0 逐字节一致；验收套件更新到 v0.9.0（插件宿主抽象推迟到 v0.10.0，「宿主缺失时核心仍可构建」在无宿主实现时平凡成立） |
| 8 | Android 音频后端 | Oboe/AAudio 后端、后台播放、生命周期适配；自动保存与崩溃恢复；CI 加 Android NDK 交叉编译 | 真机播放；NDK 交叉编译通过；切后台/回前台状态正确；恢复后工程可继续编辑 |

**近期不做**：clip launcher、pattern 步进、和弦轨、完整波形编辑器、视频同步、记谱、云同步、第三方插件商店。

## 5. 设计原则

- 用命名、文档与测试纪律区分“拍位置”与“时间/样本位置”，避免单位混用（不做强类型包装，见 `docs/decisions/0001-model-v2-decisions.md` 决策 4）。
- 文档命令/撤销 与 控制器（走带、保存）分层；走带与保存不进撤销栈。
- 实时与离线复用同一条块渲染路径。
- Clip 是“对源的引用 + 时间线位置”，为音频 clip 预留模型。
- 撤销事务用内存快照（事务前拷贝整棵 `Project`，对象通过稳定 ID 被引用）；把撤销状态序列化持久化留到需要跨进程恢复的后续版本再考虑。

## 6. 当前状态

- v0.1.0 已完成（2026-12-21）：MIDI ↔ JSON 双向转换（仅 I/O 基础层）。
- v0.2.0 已完成（2026-12-24）：阶段 0 模型地基（Project v2、稳定 ID、JSON v2 与迁移、TempoMap、Editor、命令集 A/B、查询接口、命令 JSON、CLI、验收套件）。
- v0.3.0 已完成（2026-12-25）：阶段 1 离线引擎（`engine` 渲染快照、`Renderer` 调度/合成/混音/automation、`io::WavWriter`、CLI `render`、验收套件 2288 检查 0 失败）。
- v0.4.0 已完成（2026-12-25）：阶段 2 实时播放（`platform` `AudioDevice` 与 Windows WASAPI 共享模式后端、`Renderer` 实时扩展、`ClickTrack` 节拍器、`PlaybackSession` 走带/流式渲染/循环与快照切换、CLI `play`、330 个测试）。
- v0.5.0 已完成（2026-12-26）：阶段 3 命令/查询入口完善（查询请求文件 `daw.query` 与 `QueryJson::run`、CLI `query`/`automation`、`daw_cli session` 交互式编辑/查询/播放、gateway 边界预留、369 个测试）。
- v0.6.0 已完成（2026-12-27）：阶段 4 MIDI 语义补全（`buildRenderSnapshot` 展开 CC7/CC11/CC64 与 Pitch Bend 并改为稳定排序；`Renderer` 通道增益（CC7/CC11，5ms 平滑）、CC64 延音踏板与总帧数规则（`hasRelease`/`lastRelease`、未抬起兜底合成事件）、Pitch Bend（±2 半音、分母 8192）；`locate`/快照切换恢复每通道状态；Program Change/Pressure 不消费、SysEx 不进模型；442 个测试、验收套件 2288 检查 0 失败）。
- v0.7.0 已完成（2026-12-27）：阶段 5 编辑增强（`Marker` 模型与 `daw.project` v3、v1/v2→v3 自动迁移；marker 命令 `add/remove/set_marker` 与 `list_markers` 查询；量化 `quantize_notes`；clip 切分/合并 `split_clip`/`merge_clips`；`Editor::setUndoLimit`；验收套件更新到 v0.7.0、2505 检查；548 个测试）。
- v0.8.0 已完成（2026-12-28）：阶段 6 音频能力（音频 clip 数据模型与 `Project.audioSources`、`daw.project` v4 与 v1/v2/v3→v4 自动迁移、音频命令 `add/remove_audio_source`/`add/set_audio_clip`/`set_clip_loop` 与 `list_audio_sources`、MIDI clip 循环（快照展开）、`io::WavReader`、基础采样器 `builtin.sampler`、CLI 音频源接线；验收套件更新到 v0.8.0、2789 检查；691 个测试）。
- v0.9.0 已完成（2026-12-29）：阶段 7 效果与插件（`Effect` 模型与 `Track.effects` 插入链、内置效果 `eq`/`compressor`/`delay`/`reverb` 与 `Renderer` 每轨效果链、`daw.project` v5 与 v1–v4→v5 自动迁移、效果命令 `add/remove_effect`/`set_effect_enabled`/`set_effect_param`/`move_effect`（命令 JSON 47 op）与 Track JSON `effects`；验收套件更新到 v0.9.0、3076 检查；791 个测试）。
- v0.9.1 已完成（2026-12-30）：审计修复补丁版本（`PlaybackSession` 状态发布内存序、`Renderer::prepare` 强异常安全、`automation` lane 唯一性校验、文件读写目录路径、`WavWriter` 的 `sampleRate` 上限、CLI `play` 观察设备退出；验收套件追加 v0.9.1 检查、3099 检查；809 个测试）；不改数据结构/schema/命令/查询/正常输出；issue #111 其余条目按 `docs/requirements.md` v0.9.1 回应表处理。
- v0.9.2 已完成（2026-12-31）：测试反馈修复补丁版本（修 issue #128 的 12 项：原子写唯一临时文件、跨目录另存重算音频源路径、非 UTF-8 轨道名替换警告、`Editor` 历史栈分配失败不变、`nextId` 上限、JSON 原始 NUL 拒绝、`eq` 按采样率校验频段频率、导入 `lengthTicks` 覆盖最后控制事件、`session` 设备退出清理、`TempoMap` 精确累计、旁路效果不参与 `locate` 重置、SMF 数据字节 7 位校验；issue #128 第 13/14/16 项为设计取舍不改，第 15 项只补往返保证范围文档；验收套件更新到 v0.9.2、3206 检查；856 个测试）。
- v0.10.0 Android 音频后端（2027-01-01 设计冻结）：阶段 8——`platform` 的 Android AAudio 后端（API 26+、共享模式、float32 双声道、数据/错误回调、`running()` 在设备断连或错误后为 false、设备可重建；AAudio 函数表可注入用于假实现单测）、自动保存与崩溃恢复（`io` 的自动保存槽：单文件原子写 + 代际标记，恢复入口只接受完整文档）、生命周期回调约定（`platform` 的音频焦点丢失/设备热插拔/前后台状态的库级契约，壳不在本仓库）、Android NDK 交叉编译 preset `android-arm64`（`core`/`io`/`engine`/`platform` 四个静态库）；不改 `daw.project` schema/命令/查询/正常输出；发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象另立后续版本；未安装模拟器/无真机，真机播放与前后台切换留待未来的 Android 壳验收（详见 `docs/requirements.md` v0.10.0 退出标准说明）。
- 下一阶段：阶段 8 Android 音频后端（Oboe/AAudio、后台播放、生命周期适配、自动保存与崩溃恢复、NDK 交叉编译）；阶段 7 推迟的发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象（v0.10.0 候选）与阶段 6 推迟的流式磁盘读取、时间拉伸/变调待后续立项。
