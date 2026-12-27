# ADR-0007：音频能力（v0.8.0）的关键决策

- 状态：已确认（2026-12-28 冻结）
- 背景：`docs/roadmap.md` 第 4 节阶段 6「音频能力」列出五项：音频 clip 数据模型（源引用、偏移、长度、淡入淡出、循环，并补上 MIDI clip 循环）、WAV 读取、流式磁盘读取、采样器、时间拉伸/变调。数据模型与命令语义见 `docs/data-models.md` 第 14 节与 `docs/requirements.md` v0.8.0 节。v0.7.0 已按 ADR-0006 决策 1 把 clip 循环推迟到本阶段；v0.2.0 的 `Clip`（`docs/data-models.md` 8.1 节）已确定「`Clip` 是对源的引用 + 时间线位置」，但 `Clip` 目前只有 MIDI 内容（`notes`/`controlEvents`）。本 ADR 确定 v0.8.0 的范围收窄、数据模型与实现规则。

## 决策 1：v0.8.0 只做「音频 clip + MIDI clip 循环 + WAV 读取 + 基础采样器」；流式磁盘读取与时间拉伸/变调推迟

- v0.8.0 做：
  - 音频 clip 数据模型：`Clip.kind`（`midi`/`audio`）、音频字段（`sourceId`/`sourceOffsetTicks`/`gain`/`fadeInTicks`/`fadeOutTicks`）、工程级音频源表 `Project.audioSources`、音频 clip 与音频源命令/查询、`daw.project` schema v4 与 v1/v2/v3→v4 迁移；
  - MIDI clip 循环：`Clip.loopEnabled`/`loopTicks`（v0.7.0 推迟项），`buildRenderSnapshot` 按循环周期展开重复事件；音频 clip 共用同一组循环字段；
  - `io::WavReader`：读取 16-bit PCM 立体声 RIFF/WAVE（`WavWriter` 写出的同一子集），解码为浮点立体声帧；
  - 基础采样器：`Track.instrument` 的 `id` 新增 `builtin.sampler`、`preset` 引用 `Project.audioSources` 中的源 ID，按音符音高以重采样方式回放源音频；
  - `engine` 消费音频 clip 与采样器：`RenderSnapshot` 携带音频源与音频 clip，`Renderer` 把音频 clip 与 MIDI voice 在同一时间线上混合，离线与实时一致。
- 推迟到后续版本（v0.9.0「音频进阶」候选，未立项）：
  - **流式磁盘读取**：需要「控制线程按窗口预读 + 内存上限 + 多 clip 共享源的缓存淘汰 + `PlaybackSession::updateSnapshot` 与预读的同步」一整套线程模型，且依赖 v0.8.0 先确定音频 clip 与源的内存表示；放在 v0.9.0 单独设计。
  - **时间拉伸/变调**：需要定义拉伸比参数模型、算法（相位声码器或重采样）与质量/延迟权衡，并给 `Clip` 再加拉伸字段；v0.8.0 先交付「源 1:1 回放 + 采样器按音高变调」这个基线，拉伸在基线上更容易验证。
  - 录音、效果/插件（阶段 7）、Android 后端（阶段 8）不在本版本。
- 理由：v0.8.0 的边界是「`Project` 里第一次有音频数据」——模型（`Clip` 种类 + 音频源）、IO（WAV 读取）、引擎（音频 clip 回放 + MIDI clip 循环）三件必须同时改才能满足路线图阶段 6 的退出标准「音频 clip 与 MIDI 同时间线混合渲染；离线与实时一致」。流式读取与时间拉伸不改「能出声」的模型部分，是性能与质量维度的增量，各需一组独立的验收与设计，放在后续版本；每个版本只交付一组能共同验收的边界能力（v0.3.0–v0.7.0 都按此执行）。
- 被否方案：五项全做（同一版本同时定模型 + WAV 读取 + 流式线程模型 + 拉伸算法，范围和评审成本过大）；只做 MIDI clip 循环（阶段 6 的「音频能力」缺失）；做音频 clip 但先不做采样器（`Track.instrument` 无法引用音频源，采样器与音频 clip 共享 `AudioSource` 模型，分开做会把同一套源表设计两遍）。

## 决策 2：`Clip` 增加 `kind`（`midi`/`audio`）与 8 个新字段；新字段追加在 `controlEvents` 之后

- `Clip` 新增 `enum class ClipKind { Midi, Audio }`（JSON 字符串 `"midi"`/`"audio"`，默认 `Midi`）；8 个新字段追加在结构体现有字段 `controlEvents` 之后（新字段带默认值，既有聚合初始化 `Clip{id, startTick, lengthTicks, notes, controlEvents}` 继续合法，既有测试的 `Clip{...}` 写法不需要改）：
  - `ClipKind kind = ClipKind::Midi`
  - `std::string sourceId`（仅 audio：引用 `Project.audioSources[].id`；midi 必须为空）
  - `Tick sourceOffsetTicks = 0`（仅 audio：从源第 0 帧起跳过的 tick 时长；midi 必须为 0）
  - `double gain = 1.0`（仅 audio：clip 增益，有限数且 `>= 0`；midi 必须为 1.0）
  - `Tick fadeInTicks = 0`、`Tick fadeOutTicks = 0`（仅 audio：淡入/淡出时长，`0..kMaxTick`；midi 必须为 0）
  - `bool loopEnabled = false`、`Tick loopTicks = 0`（两种 clip 共用：`loopEnabled` 为 true 时 `loopTicks` 必须在 `1..kMaxTick`；为 false 时 `loopTicks` 必须为 0）
- JSON 键序与结构体顺序一致（新键在 `controlEvents` 之后）：`id`、`startTick`、`lengthTicks`、`notes`、`controlEvents`、`kind`、`sourceId`、`sourceOffsetTicks`、`gain`、`fadeInTicks`、`fadeOutTicks`、`loopEnabled`、`loopTicks`。
- 校验（`validateProject`）：
  - midi clip：`sourceId` 必须为空、`sourceOffsetTicks`/`fadeInTicks`/`fadeOutTicks` 必须为 0、`gain` 必须为 1.0（否则分别报 `midi clip must not have a sourceId`、`midi clip sourceOffsetTicks must be 0`、`midi clip fadeInTicks must be 0`、`midi clip fadeOutTicks must be 0`、`midi clip gain must be 1`，路径 `/tracks/<ti>/clips/<ci>/<field>`）；
  - audio clip：`sourceId` 非空（`audio clip sourceId must not be empty`）、必须引用存在的 `audioSources` ID（`audio clip source '<id>' does not exist`）、`gain` 有限且非负（`audio clip gain must be finite` / `audio clip gain must not be negative`）、`notes` 与 `controlEvents` 必须为空（`audio clip must not contain notes` / `audio clip must not contain control events`，路径 `/tracks/<ti>/clips/<ci>/notes` 与 `/controlEvents`）；
  - 循环：`loopEnabled == true && loopTicks < 1` 报 `clip loopTicks must be positive when loop is enabled`（路径 `/loopTicks`）；`loopEnabled == false && loopTicks != 0` 报 `clip loopTicks must be 0 when loop is disabled`；`loopTicks > kMaxTick` 报 `clip loopTicks out of range`；
  - `sourceOffsetTicks`/`fadeInTicks`/`fadeOutTicks` 必须在 `0..kMaxTick`（越界报 `<field> out of range`）。
- 理由：`Clip` 在一个版本里同时承担「MIDI 内容容器」与「音频源引用 + 时间线窗口」两个角色，用 `kind` 显式区分，`validateProject`、命令、查询、快照、SMF 导出都能一眼分流；v3 文档与默认构造都是 `midi`。音频字段直接放在 `Clip` 上而不是另建 `AudioClip` 类型，是因为 v0.2.0 已把「对源的引用 + 时间线位置」建模在 `Clip` 上（ADR-0001 决策 1），轨道是 `std::vector<Clip>`、`clips` 规范顺序、`split_clip`/`merge_clips` 等都按 `Clip` 工作。midi clip 的音频字段强制默认值，避免「midi clip 带着无意义的音频参数」进入模型与 JSON。不用「`sourceId` 为空即 midi」的隐式规则，因为空字符串无法区分 midi 与损坏的 audio clip。
- 被否方案：单独的 `AudioClip` 结构体 + `Track.audioClips`（复制时间线、命令、查询、JSON、快照逻辑）；`std::variant<MidiClip, AudioClip>`（现有 `Clip` 相关代码全部要改）；把音频 clip 挂到 `Track`（丢失同轨多个 clip 各自的起止/淡入淡出/循环）。

## 决策 3：音频源是工程级命名表 `Project.audioSources[]`（`s` 前缀 ID），`Project` 只存路径与元数据；解码后的 PCM 由 `buildRenderSnapshot` 的显式参数传入

- 新增 `struct AudioSource { std::string id; std::string path; int sampleRate = 48000; int channels = 2; std::uint64_t frameCount = 0; }`；`IdKind::AudioSource = 's'`（与 `t`/`c`/`n`/`e`/`a`/`m` 共享全局 `nextId` 与序号唯一性）；`Project.audioSources` 放在 `markers` 与 `tracks` 之间（与 JSON 顶层顺序一致），数组保持原顺序（与 `tracks` 相同，不排序）。
- 校验：`id` 用 `checkId`（`s` 前缀、全局序号唯一、`nextId` 上限）；`path` 非空（`audio source path must not be empty`）；`sampleRate` 在 `1..0x7FFFFFFF`（`audio source sampleRate out of range`）；`channels` 必须为 2（`audio source channels must be 2`）；`frameCount >= 0`（字段类型 `uint64`，`validateProject` 不再判负）。`core` 不读文件、不校验文件存在（红线 5/6）。
- 引擎不碰文件系统（红线 6）：`RenderSnapshot` 中的音频数据由调用方在构建快照时提供。`engine` 新增：
  - `struct AudioSourceBuffer { int sampleRate = 48000; std::size_t frameCount = 0; std::shared_ptr<const std::vector<float>> interleaved; }`（交错的立体声浮点帧，长度 `frameCount * 2`；`shared_ptr` 让快照拷贝共享同一份不可变数据）；
  - `using AudioSourceTable = std::map<std::string, AudioSourceBuffer>`（按源 ID 索引；`#include <map>`）；
  - `RenderSnapshot buildRenderSnapshot(const core::Project& project, const AudioSourceTable& audio);`
  - 既有 `RenderSnapshot buildRenderSnapshot(const core::Project& project)` 保持签名不变：工程不含音频 clip、也不含 `builtin.sampler` 乐器时行为与 v0.7.0 完全一致；工程需要音频数据（有 audio clip 或 sampler 轨道）而没有数据表时抛 `std::invalid_argument("render snapshot: audio data is required for '<sourceId>'")`。
  - 带数据表的重载对工程中每个被引用的源（audio clip 的 `sourceId`，或 sampler 轨道的 `instrument.preset`）要求表中有该 ID（缺报 `render snapshot: audio data is missing for '<sourceId>'`），并校验 `buffer.sampleRate == source.sampleRate`、`buffer.frameCount == source.frameCount`、`interleaved` 非空且大小等于 `frameCount * 2`（不符报 `render snapshot: audio data for '<sourceId>' does not match the project`）；快照只为被引用的源携带数据（未被引用的源不进快照）。同时校验 `source.sampleRate` 为 1..0x7FFFFFFF、`channels == 2`（`validateProject` 的同一规则；未校验工程也适用）。
- CLI 负责读取：`render`/`play`/`session` 用 `io::WavReader` 按 `Project.audioSources[].path` 读 WAV 并解码，再构造 `AudioSourceTable` 传入 `buildRenderSnapshot`。`path` 为相对路径时相对于**工程 JSON 文件所在目录**解析（见 14.6）。
- 理由：`Project` 要可序列化、可比较、可 undo（整棵 `Project` 拷贝进快照）；把 PCM 放进 `Project` 会让每次 undo/redo 拷贝几 MB 采样，JSON 也无法承载。`core` 不碰文件系统，所以 `Project` 只存路径与元数据；读文件属于 `io`；引擎只读不可变快照，数据在快照里以共享只读缓冲存在。用显式数据表而不是让引擎按路径读文件，保证 `engine` 不碰文件系统、实时线程行为可预测、测试可以构造任意 PCM 而不落盘。
- 被否方案：PCM 放进 `Project`（快照拷贝成本 + JSON 体积 + 违反「文档只存音乐内容」）；引擎按 `path` 懒加载（违反红线 6，实时线程不能读文件）；`core` 校验文件存在（违反红线 5/6）；把 `path` 直接放进 `RenderSnapshot` 让 `prepare` 读文件（违反红线 6）。

## 决策 4：时间换算统一用 `TempoMap::framesForTick(值)` 的「从 tick 0 起的时长」口径；音频源采样率必须等于 `RenderConfig.sampleRate`，引擎不做重采样

- 音频相关的 tick 时长（`sourceOffsetTicks`、`fadeInTicks`、`fadeOutTicks`、`loopTicks`）的帧数一律用 `TempoMap::framesForTick(值, sampleRate)` 换算——即「从工程 tick 0 起经过 `值` 个 tick 的帧数」；单 tempo 工程中它等于该时长在任何位置的帧数，多 tempo 工程中它是相对 tick 0 的固定时长（与 `TempoMap` 既有语义一致，纯函数、可用手算验证）。clip 窗口仍是绝对位置：`startFrame = framesForTick(clip.startTick)`、`endFrame = framesForTick(clip.startTick + lengthTicks)`。
- 音频源 1:1 回放：引擎按源采样率逐帧取数，不做重采样。`Renderer::prepare` 要求每个被引用的源的 `sampleRate == config.sampleRate`，否则抛 `std::invalid_argument("RenderSnapshot: audio source '<id>' sample rate must match the render sample rate")`（`prepare` 失败保留原有 prepared 状态，与 v0.3.0 起的约定一致）。
- 淡入/淡出（仅 audio clip）用 tick 长度；在 `prepare` 中换算为帧数 `fadeInFrames = framesForTick(fadeInTicks)`、`fadeOutFrames = framesForTick(fadeOutTicks)`。设 clip 窗口内偏移 `t = s − startFrame`（0-based），窗口帧长 `L = endFrame − startFrame`：
  - 淡入因子：`fadeInFrames == 0` 或 `t >= fadeInFrames` 时为 1.0，否则 `t / fadeInFrames`（`t = 0` 为 0，`t = fadeInFrames − 1` 为 `(fadeInFrames − 1) / fadeInFrames`，`t = fadeInFrames` 为 1；与 ADSR 起音同形）；
  - 淡出因子：`fadeOutFrames == 0` 或 `L − 1 − t >= fadeOutFrames` 时为 1.0，否则 `(L − t) / fadeOutFrames`（最后一个窗口帧 `t = L − 1` 为 `1 / fadeOutFrames`，`t = L − fadeOutFrames` 为 1；与 ADSR 释放同形）；进入该公式时 `L − 1 − t < fadeOutFrames` 蕴含 `L − t <= fadeOutFrames`，所以因子在 `[0, 1]` 内（即使 `fadeOutFrames > L`，`t = 0` 也取 `L / fadeOutFrames < 1`，不会放大）；
  - 两者相乘再乘 `clip.gain`；`fadeInFrames + fadeOutFrames > L` 时两段重叠，仍相乘（不做比例缩放）。
- 循环（`loopEnabled && loopTicks > 0`）：周期帧数 `loopFrames = framesForTick(loopTicks)`。
  - audio clip：源帧位置 = `sourceOffsetFrame + t % loopFrames`（`loopFrames == 0` 时不回绕，退化为 `sourceOffsetFrame + t`），其中 `sourceOffsetFrame = framesForTick(sourceOffsetTicks)`；`t` 是窗口内偏移（淡入淡出不受循环影响）。
  - midi clip：在 tick 域展开（14.5），展开后的每个事件再按绝对 tick 换算为帧。
- 理由：红线 4 要求文档字段只用 tick；`TempoMap` 是唯一的 tick→帧换算口（`docs/data-models.md` 9.5）；淡入淡出与 ADSR 同为线性包络，用同一 `llround(seconds × sampleRate)` 口径（9.5 的 `attackSamples` 等）保证全引擎取整规则一致。音频源采样率一致是 v0.8.0 的显式限制：在实时路径里做任意比例重采样需要持有重采样器状态与滤波表（且不能分配），而 v0.8.0 本就不做时间拉伸/变调算法；不一致时在 `prepare` 报错比静默变调好。
- 被否方案：淡入淡出用秒（违背红线 4）；用 `framesForTick(clip.startTick + d) − framesForTick(clip.startTick)` 的位置相关时长口径（多 tempo 时依赖 clip 位置，`sourceOffsetTicks` 的定义会随 clip 移动而变化，难验证）；引擎内实现任意采样率重采样（超出本版本范围）。

## 决策 5：采样器是 `Track.instrument = { id: "builtin.sampler", preset: <sourceId> }`，根音固定 MIDI 60，线性插值重采样回放

- `Track.instrument.id == "builtin.sampler"` 表示采样器；此时 `instrument.preset` 是 `Project.audioSources` 中的源 ID。校验：`validateProject` 在采样器轨道的 `preset` 不指向已存在的 `audioSources` 时报 `sampler source '<preset>' does not exist`（路径 `/tracks/<ti>/instrument/preset`）；`SetTrackInstrumentCommand` 与 `AddTrackCommand`（带 `instrument` 时）在 `id == "builtin.sampler"` 且工程里没有该源时抛 `CommandError("sampler source '<id>' does not exist")`。其他 `instrument.id` 仍查内置合成器预设表（`findBuiltinPreset`，当前只有 `builtin.synth`/`default`）。
- 采样器回放规则（`Renderer`）：
  - NoteOn 占用 64 个 `Voice` 之一（与合成器共用池；满时同样忽略并计入 `ignoredNoteOns`）；voice 指向源缓冲（快照中的只读缓冲），源帧位置 `position = 0.0`，步长 `step = 2^((pitch − 60) / 12)`（根音 MIDI 60，`pitch = 60` 时 1.0；`pitch = 72` 时 2.0，`pitch = 48` 时 0.5）；每采样点推进 `position += step × bendRatio[voice.channel]`（Pitch Bend 同样作用于采样器）。
  - 每采样点输出（立体声）：`i = floor(position)`；若 `frameCount == 0` 或 `i >= frameCount`，该 voice 立即失活、本采样点输出 0；否则取 `i` 与 `j = min(i + 1, frameCount − 1)` 两帧，`frac = position − i`，左声道 `L = buf[2i] + (buf[2j] − buf[2i]) × frac`，右声道 `R = buf[2i + 1] + (buf[2j + 1] − buf[2i + 1]) × frac`（对左右声道分别线性插值；`position ≥ frameCount` 的下一采样点失活）。
  - 振幅 = `velocity / 127 × 0.1`（与合成器相同的固定余量），`L`/`R` 各乘振幅；**无 ADSR 包络**（包络因子恒 1.0）、**不经过一阶低通**（`filterAlpha` 不适用）；`trackLeft_[trackIndex] += L × amplitude × trackMix.left × channelGain[channel]`、`trackRight_[trackIndex] += R × amplitude × trackMix.right × channelGain[channel]`（轨道当前 gain/pan 含 automation；CC7/CC11 对采样器同样生效）。
  - NoteOff：走与合成器相同的 `noteInstance` 匹配路径，但采样器 voice 的释放瞬间完成（`releaseSamples = 0` 的语义：直接失活，无释放尾音）；CC64 踏板按下时同样先标记 `sustained`，抬起时失活（与合成器一致的状态机，只是释放瞬间完成）；`totalFrames` 的 `hasRelease`/`lastRelease` 规则对采样器轨道同样生效（NoteOff 的 sample 即 `lastRelease`，释放采样数为 0）。
- 理由：`Track.instrument` 已经是「乐器引用」{id, preset} 的单一通道，采样器通过它接入不需要新字段或新命令（`set_track_instrument`/`add_track`/JSON 直接可用）；`preset` 存源 ID 让采样器与音频 clip 共享同一份 `audioSources`。重采样步长 `2^(d/12)` 是「音高→速率」的标准关系；线性插值在实时路径上固定两条读 + 一次乘加、无分配。无 ADSR/无滤波让采样器语义最小、易验证（输出可直接与手算的插值帧比对）。
- 被否方案：`Track` 新增独立 `Sampler { sourceId, rootPitch, ... }` 字段（`Instrument` 已是乐器引用，再建一套并行字段会让「轨道用什么发声」有两种表示）；多 zone/velocity 分层/根音可调/SoundFont/SFZ（超出阶段 6 最小能力，且需要新文件格式与解析依赖）；采样器走 ADSR（源音频自带包络，再叠加 ADSR 语义不明确，也不是本版本退出标准需要）。

## 决策 6：`io::WavReader` 只读 16-bit PCM 立体声（`WavWriter` 写出的同一子集），解码为浮点；错误与 `WavWriter` 对称

- 新文件 `io/include/daw/io/wav_reader.hpp`、`io/src/wav_reader.cpp`（加入 `io/CMakeLists.txt` 的 `daw_io` 源列表）：
  - `struct WavData { int sampleRate = 0; int channels = 2; std::size_t frameCount = 0; std::vector<float> interleaved; };`
  - `class WavReader { public: static WavData parse(std::span<const std::uint8_t> bytes); static WavData readFile(const std::filesystem::path& path); };`
  - `class WavParseError : public std::runtime_error`（消息前缀 `WAV: `）。
- 解析规则：文件以 `RIFF` + `size` + `WAVE` 开头；遍历子块（4 字节 ID、4 字节小端 size、数据、奇数 size 后补 1 字节填充）：`fmt `（音频格式必须为 1）、位深必须为 16、`channels` 必须为 2、`sampleRate > 0`；`data` 块的字节数必须是 `channels × 2 = 4` 的整数倍；其他块未知时跳过；`fmt ` 与 `data` 都必须存在；块长度超出文件长度报 `truncated`；`RIFF` 声明的 size 与实际文件长度不一致时以实际可读字节为准（`WavWriter::serialize` 写出的文件两者一致）。`data` 必须出现在 `fmt ` 之后（`WavWriter` 的顺序）。`data` 块长度为 0 时 `frameCount == 0`、`interleaved` 为空（合法）。
- 解码：小端有符号 16 位采样 `v` 解码为 `std::max(-1.0f, static_cast<float>(v) / 32767.0f)`（满幅对称：`32767 → 1.0`、`-32767 → -1.0`、`-32768 → -1.0`）。这正好是 `WavWriter` 编码 `llround(clamp(x) × 32767.0)` 的逆运算：对 `WavWriter` 写出的 PCM（取值 −32767..32767）`WavReader::parse → WavWriter::serialize` 逐字节相等；外部 WAV 的 −32768 解码为 −1.0（再次写出变为 −32767）。
- 错误消息（`WavParseError`，`WAV: ` 前缀）：`not a RIFF/WAVE file`、`missing fmt chunk`、`missing data chunk`、`unsupported audio format`、`bitsPerSample must be 16`、`channels must be 2`、`sampleRate must be positive`、`data chunk length is not a multiple of the frame size`、`truncated chunk`、`readFile` 打不开报 `WAV: cannot open file: <path>`。
- 往返性质：`serialize → parse → serialize` 的 PCM 字节逐字节相等（`WavWriter` 输出范围 −32767..32767）；浮点值可手算（`32767 → 1.0`、`16384 → 16384 / 32767`）。测试以「PCM 字节往返相等」与手算解码值断言。
- 理由：`WavWriter` 固定输出 16-bit PCM 立体声；`WavReader` 先读回同一子集，与 `WavWriter::serialize` 直接构成写→读→写闭环，不引入第三方音频库（红线 10）。24-bit/float/单声道/压缩格式遇到时显式报错，不静默转换。
- 被否方案：读任意 WAV 并自动转采样率/混缩声道（需要重采样与混缩，超出本版本）；引入第三方解码库（新依赖，且 v0.8.0 只需要读自家写出格式）。

## 决策 7：`daw.project` 升到 schema v4；v1/v2/v3 迁移到 v4；只写 v4；clip 的新字段总是写出

- `daw.project` `version` 从 3 升为 4（`kProjectVersion = 4`、`ProjectJson::kVersion = 4`）；`LoadResult::sourceVersion` 取值变为 1、2、3 或 4。
- v4 相对 v3 的变化：
  - 顶层 `markers` 与 `tracks` 之间增加 `audioSources` 数组；元素键序 `id`、`path`、`sampleRate`、`channels`、`frameCount`；空数组写作 `"audioSources": [\n  ],\n`（与 `markers` 相同的空数组写法）；
  - clip 对象键序改为：`id`、`startTick`、`lengthTicks`、`notes`、`controlEvents`、`kind`、`sourceId`、`sourceOffsetTicks`、`gain`、`fadeInTicks`、`fadeOutTicks`、`loopEnabled`、`loopTicks`；所有 8 个新字段**总是写出**（midi clip 写 `"kind": "midi"` 与默认值：`"sourceId": ""`、`"sourceOffsetTicks": 0`、`"gain": 1.0`、`"fadeInTicks": 0`、`"fadeOutTicks": 0`、`"loopEnabled": false`、`"loopTicks": 0`），`gain` 用 `formatNumber`（最短往返形式）写出；`kind` 写 `"midi"` 或 `"audio"`；`loopEnabled` 写 `true`/`false`；
  - 解析：`kind` 可省略（等价 `"midi"`），其余新字段可省略（取默认值）；出现时分别为字符串枚举（`"midi"`/`"audio"`，其他值或非字符串报 `tracks[<ti>].clips[<ci>].kind must be "midi" or "audio"`）、字符串、整数 tick、有限数、整数 tick、整数 tick、布尔、整数 tick；类型错报 `tracks[<ti>].clips[<ci>].<field> must be ...`（上下文与既有 clip 字段错误一致）；`notes`/`controlEvents` 仍为必填数组（与 v3 相同）；解析后 `validateProject` 校验全部规则（含 audio clip 对 `audioSources` 的引用、midi clip 字段默认值、循环字段组合）。
  - 加载器：`version == 4` 按 v4 解析；`version == 3` 按 v3 规则解析（`projSo` 得到 v3 工程：clip 无新字段）后补默认值（`kind=Midi`、音频字段默认、循环默认）、`audioSources` 为空、`sourceVersion = 3`；`version == 2`、`1` 按 v1→v2→v3 迁移链继续迁移到 v4；其他版本 `unsupported version N`。只写 v4。
  - CLI 迁移提示自动变为 `note: migrated project from version <sourceVersion> to version 4`（`loadProject` 已用 `ProjectJson::kVersion`）。
- 理由：音频字段改变 clip 的语义形状并新增顶层 `audioSources` 表，停在 v3 会把新字段塞进未知字段（旧加载器静默丢弃音频数据，不可接受）。沿用 v0.2.0（v1→v2）与 v0.7.0（v1/v2→v3）已确立的迁移方式：读旧版本自动迁移、只写当前版本、CLI 提示。新字段总是写出让写出文本唯一、可 grep、可逐字符断言（与 v0.7.0 总是写 `markers` 一致）；省略视为默认值让手写 v4 文档与迁移输出都简洁。
- 被否方案：停在 v3 让新字段成为未知字段（静默丢数据）；嵌套 `audio: { ... }` 子对象（字段少、扁平更直观，也与现有 clip 字段风格一致）；新字段只在非默认时写出（写出文本依赖「是否默认」，两种写法都合法但断言更绕）。
- 说明：v4 解析顺序为 `ppq` → `nextId` → `parseTimeline` → `tracks`（含 clips）→ `markers` → `audioSources`（与 v3 相同的前段，`audioSources` 追加在末尾）：`tracks` 内的错误先于 `markers`、`audioSources` 报出；**全部读入后才调用一次 `validateProject`**（现有 `parseV3` 在自身末尾调用 `validateProject`，`parseV4` 需把 v3 解析拆成不校验的部分，读入 `audioSources` 后再统一校验，否则 audio clip 的源引用会误报不存在）；`audioSources` 中 `id` 字符串、`path` 字符串、`sampleRate` 整数、`channels` 整数、`frameCount` 非负整数（报 `audioSources[i].<field> must be ...`）。

## 决策 8：快照与引擎语义——MIDI 循环在快照展开；音频 clip 无状态、按绝对样本位置求值；`endTick`/`totalFrames` 纳入音频 clip；混音顺序固定

- MIDI clip 循环在 `buildRenderSnapshot` 展开：`loopEnabled` 为 true 时 `loopTicks > 0`；clip 内相对 tick 满足 `0 <= rel < loopTicks` 的音符与控制事件按周期 `loopTicks` 重复：对 `k = 0, 1, ...`，重复位置 `rel + k × loopTicks`，只要该起点 `< clip.lengthTicks` 就产生一份副本；每个副本的终点截到 `min(原终点, rel + (k + 1) × loopTicks, clip.lengthTicks)`（相对 clip.startTick 的绝对 tick：`clip.startTick + min(note.startTick + durationTicks, (k + 1) × loopTicks)`，再截到窗口末端 `clip.startTick + clip.lengthTicks`，即与原窗口截断规则一致）；相对 tick `>= loopTicks` 的音符与控制事件不播放（被循环区域隐藏）。`noteInstance` 分配顺序：先 k 升序、每个 k 内按音符规范顺序（`noteLess`）为进入事件的副本分配；被截断为 0 长度的副本（起点 ≥ 窗口或循环区末端）不分配。非循环 clip 与 v0.7.0 完全一致。
- `RenderSnapshot` 新字段：`audioSources`（`RenderAudioSource { std::string id; int sampleRate; std::size_t frameCount; std::shared_ptr<const std::vector<float>> interleaved; }`，只含被引用的源，按 ID 字典序排好，供 `RenderAudioClip.sourceIndex`/`RenderTrack.samplerSourceIndex` 使用）、`audioClips`（`RenderAudioClip { core::Tick startTick; core::Tick lengthTicks; std::size_t trackIndex; std::size_t sourceIndex; core::Tick sourceOffsetTicks; double gain; core::Tick fadeInTicks; core::Tick fadeOutTicks; bool loopEnabled; core::Tick loopTicks; }`，按 `tracks` 顺序 → 每轨 `clips` 规范顺序；只含 audio clip）；`RenderTrack.samplerSourceIndex`（`int`，`-1` 表示非采样器轨道，否则为 `audioSources` 下标）。`RenderEvent`/`RenderEventKind` 不变（采样器音符走既有 `NoteOn`/`NoteOff` 事件）。
- `endTick` 修订：v0.6.0 定义为「进入 `events` 的事件最大绝对 tick」；v0.8.0 起为「进入 `events` 的事件与本快照 `audioClips` 中 `lengthTicks > 0` 的 clip 末端 `startTick + lengthTicks` 的最大值」（都没有时为 0）。零长度音频 clip 不延长 `endTick`；不影响 MIDI 工程（无 audio clip 时与 v0.7.0 相同）。
- `Renderer` 音频播放：`prepare` 把 `audioClips` 的 tick 换算为帧（按决策 4），并校验：`trackIndex < tracks.size()`、`sourceIndex < audioSources.size()`、源 `sampleRate == config.sampleRate`；`audioSources` 的 `interleaved` 非空且大小 `frameCount × 2`（否则 `std::invalid_argument`，失败保留旧的 prepared 状态）；`RenderTrack.samplerSourceIndex` 追加在 `RenderTrack` 末尾并带默认值 `-1`；手构快照里 `loopEnabled && loopTicks == 0` 合法并按非循环播放；`prepare` 失败保留旧的 prepared 状态。`renderBlock` 每采样点顺序：① 处理 `scheduled_` 事件（合成器与采样器用同一 `Voice` 池与同一 NoteOn/NoteOff/CC/PitchBend 路径）→ ② 通道增益平滑 → ③ 轨道当前左/右增益（静态或 automation）→ ④ 遍历 `voices_` 池（下标升序）：合成器 voice 同 v0.7.0；采样器 voice 按决策 5 输出左右声道，各乘 `trackLeft_`/`trackRight_` 与 `channelGain_[voice.channel]` 加入 `trackLeft_[trackIndex]`/`trackRight_[trackIndex]` → ⑤ 遍历 `audioClips_`（顺序固定为快照 `audioClips` 顺序）：若 `startFrame <= s < endFrame`，窗口偏移 `t = s − startFrame`、`L = endFrame − startFrame`，源帧位置 `srcPos = sourceOffsetFrame + (loopEnabled ? t % loopFrames : t)`（`loopFrames == 0` 时不回绕），若 `srcPos >= frameCount` 则输出 0，否则取整数帧 `buf[2 × srcPos]` 与 `buf[2 × srcPos + 1]`（**不做插值**），各乘 `gain × fadeIn(t) × fadeOut(t)`，左声道乘 `trackLeft_`、右声道乘 `trackRight_` 加入该轨累加器（**不乘通道增益**：音频 clip 没有 MIDI 通道，CC7/CC11/Pitch Bend 不影响它）；`audible == false` 轨道贡献 0 → ⑥ 轨道按 `trackIndex` 升序求和，写输出（超出 ±1 不 clamp，同 v0.3.0）。
- 总帧数：在既有 `hasRelease`/`lastRelease` 规则（12.4）的基础上，再取「所有 `lengthTicks > 0` 的 audio clip 的 `endFrame`」的最大值；两者都没有时 0（空工程仍 0 帧）。音频 clip 不计踏板/释放；被 mute/solo 排除的轨道上的音频 clip 同样参与总帧数（与音符一致）。
- `locate(frame)`：清空 voice 池与恢复通道状态同 v0.7.0；音频 clip 是无状态的绝对样本位置函数，不需要恢复状态；`locate` 后重放的音频片段与离线切片逐样本一致。
- 实时与离线一致：`PlaybackSession` 复用同一 `Renderer`（`RenderProgram` 的 `snapshot` 含音频数据），无循环/节拍器/定位时流式输出与 `renderOffline` 逐样本一致（含音频 clip 与采样器）。
- 理由：MIDI 循环在快照展开让 `Renderer` 不变地消费事件（不需要运行时循环状态机）；音频 clip 的每帧值只依赖绝对样本位置（源位置、淡入淡出、循环都是 `s` 的闭式函数），因此 `locate`/循环/块大小无关/流式=离线全部自动成立，符合 v0.3.0 以来「所有状态跟绝对 sample 位置走」的确定性原则。
- 被否方案：MIDI 循环在 `Renderer` 运行时回绕（需改事件游标、`locate`、`totalFrames` 语义）；音频 clip 用流式游标推进（`locate` 要恢复游标，块大小相关风险）；音频 clip 乘通道增益（无 MIDI 通道，语义不成立）。

## 影响

- 文档：`docs/requirements.md` 增加 v0.8.0 节；`docs/data-models.md` 增加第 14 节（14.0 对第 8/9/12/13 节的修订）；`docs/backlog.md` 增加 v0.8.0 表（O-1..O-7）；`docs/roadmap.md` 阶段 6 与当前状态；`CLAUDE.md` 当前状态；`README.md` 当前版本与 ADR-0007 链接。
- 代码：`core` 的 `document.hpp`/`document.cpp`（`ClipKind`、`AudioSource`、`IdKind::AudioSource`、`Clip` 新字段、`Project.audioSources`、校验）、`commands.hpp`/`commands.cpp`（`add_audio_source`/`remove_audio_source`/`add_audio_clip`/`set_audio_clip`/`set_clip_loop`，既有命令对 audio clip 的拒绝）、`query.hpp`/`query.cpp`（`listAudioSources`/`findAudioSource`）；`io` 的 `project_json.hpp`/`project_json.cpp`（v4、迁移、`kProjectVersion = 4`）、`command_json.cpp`（5 个新 op，共 42 个）、`query_json.hpp`/`query_json.cpp`（`clip` 新字段、`audioSources` 序列化、`list_audio_sources`，共 10 个查询 op）、新 `wav_reader.hpp`/`wav_reader.cpp`；`engine` 的 `render_snapshot.hpp`/`render_snapshot.cpp`（`AudioSourceBuffer`/`AudioSourceTable`、`RenderAudioSource`/`RenderAudioClip`、`RenderTrack.samplerSourceIndex`、`buildRenderSnapshot` 重载、MIDI 循环展开、`endTick`）、`renderer.hpp`/`renderer.cpp`（音频 clip 播放、淡入淡出、循环、采样器 voice、混音顺序、总帧数、`prepare` 校验）、`synth_preset.cpp`（`builtin.sampler` 的解析分流）；`cli` 的 `cli_app.cpp`（`render`/`play`/`session` 读取音频源并构造 `AudioSourceTable`）。
- 测试：新增 `tests/core/audio_clip_test.cpp`、`tests/io/project_json_v4_test.cpp`、`tests/io/wav_reader_test.cpp`、`tests/engine/render_snapshot_audio_test.cpp`、`tests/engine/renderer_audio_test.cpp`；更新 `project_json_test`/`project_json_v3_test`/`roundtrip_test`/`roundtrip_migration_test`/`command_json_test`/`query_json_test`/`cli_test`/`acceptance_test` 的 schema 版本、clip 文本与迁移提示断言（`command_json_test` 因 `queryJsonShowLineAndStructuredResults` 断言 `QueryJson` 输出而需要更新其中的 clip 文本）；验收套件更新到 v0.8.0。
