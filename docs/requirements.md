# 需求文档

本文档按版本分节：v0.1.0（已发布）；v0.2.0（模型地基，已实现，2026-12-24 发布）；v0.3.0（离线引擎，已实现，2026-12-25 发布）；v0.4.0（实时播放，已实现，2026-12-25 发布）；v0.5.0（命令/查询入口完善，已实现，2026-12-26 发布）；v0.6.0（MIDI 语义补全，已实现，2026-12-27 发布）；v0.7.0（编辑增强，已实现，2026-12-27 发布）；v0.8.0（音频能力，已实现，2026-12-28 发布）；v0.9.0（效果与插件，已实现，2026-12-29 发布）；v0.9.1（审计修复，已实现，2026-12-30 发布）；v0.9.2（测试反馈修复，已实现，2026-12-31 发布）；v0.10.0（Android 音频后端，已实现，2027-01-01 发布）。

# v0.1.0：MIDI ↔ JSON 双向转换

- 状态：已实现并发布（v0.1.0）
- 日期：2026-12-21
- 范围与路线见 `docs/roadmap.md`；v0.2.0（模型地基）需求见本文档后半部。

## 1. 背景与目标

目标：把标准 MIDI 文件（`.mid`，SMF）与自有的工程 JSON 格式（`daw.project` v1）互相转换，并保证音乐内容在转换中不丢失。

这是第一次完整走一遍开发流程的最小交付物：范围小到能在一个版本内做完、每条需求都能被自动化测试验证。

## 2. 用户与场景

- 用户：项目负责人本人，以及后续接入的编辑命令、渲染引擎。
- 场景：
  1. 拿一个 `.mid` 文件，转成可读、可版本化的 `project.json`。
  2. 改写 `project.json` 后，转回 `.mid` 给其他软件使用。
  3. 验证转换不改变音乐内容（往返一致）。

## 3. 范围

### 3.1 做（v0.1.0）

- 解析 SMF format 0 / 1 文件为内存模型，支持 PPQ 时间基准。
- 把解析结果转换成工程模型 `Project`，输出 `ImportReport`。
- 工程模型读写 `daw.project` v1 JSON。
- 把工程模型导出为 SMF format 1 文件。
- CLI 提供 `midi2json` 与 `json2midi` 两个命令。
- 对往返一致性做自动化测试。

### 3.2 不做（v0.1.0 非目标）

- 编辑命令、undo/redo、事务。
- 离线渲染、WAV、实时播放、节拍器、循环、automation、混音。
- 片段（Clip）、乐器（instrument）、采样率等渲染相关字段。
- 对象编号（ID）、`nextId`。
- SMF format 2、SMPTE time division、SysEx 内容、歌词/版权/标记等文本元事件。
- 字节级往返（running status、数据块顺序、VLQ 写法不要求相同）。
- UI、Android、插件、录音、音频片段。

## 4. 功能需求

每条需求的验收标准都可直接写成自动化测试。

### FR-1 SMF 字节解析

把 `.mid` 字节解析成 SMF 原始模型（`SmfFile`），不做音乐语义整理。

验收：

- 解析 `MThd` 头：format、轨道数、division；format 0/1 支持，format 2 报错；SMPTE division 报错；division 为 0 报错。
- 解析 `MTrk` 块：delta time 用 VLQ 解码并累加成绝对 tick；支持 running status；`data byte without running status` 报错。
- 解析 7 种通道事件：`NoteOff`、`NoteOn`、`PolyPressure`、`ControlChange`、`ProgramChange`、`ChannelPressure`、`PitchBend`；单字节事件 `data2 = 0`。
- 解析元事件 `0xFF type length data`，保留 type 与原始 data；`0x03` 轨道名写入 `SmfTrack.name`（多次出现取最后一次）；`0x2F` 结束该轨解析。
- SysEx（`0xF0` / `0xF7`）跳过并计数 `sysexCount`，不保留内容。
- 未知数据块跳过并写 warning；头部声明轨道数与实际不符写 warning；文件尾部不足 8 字节写 warning。
- 截断、头部缺失、长度越界、未知通道状态报错（`SmfParseError`）。
- 解析层不改写任何值：`NoteOn` 力度 0 仍是 `NoteOn`；`PitchBend` 仍是两个 7 位字节。

### FR-2 MIDI → Project 语义转换

把 `SmfFile` 整理成 `Project`，并产出 `ImportReport`。

验收：

- tick 换算：`projectTick = llround(sourceTick × 960 / sourcePpq)`；源 PPQ 不能整除 960 时写 warning。
- 音符配对：同一（channel，pitch）用 FIFO 队列；`NoteOn`（力度 > 0）入队，`NoteOff` 或 `NoteOn`（力度 = 0）出队；时长为 `offTick - onTick`。
- 未配对 `NoteOff` 丢弃并计入 `unmatchedNoteOffs` 且写 warning；未配对 `NoteOn` 在该轨 `lastTick` 处闭合（若 `lastTick` 早于音符起点则取音符起点），计入 `unmatchedNoteOns` 且写 warning。
- 控制事件映射：
  - `ControlChange` → `type = "control_change"`，`number`、`value` 原样；
  - `ProgramChange` → `"program_change"`，`program`；
  - `PitchBend` → `"pitch_bend"`，`value = (data2 << 7) | data1`（0..16383）；
  - `PolyPressure` → `"poly_pressure"`，`number`、`value`；
  - `ChannelPressure` → `"channel_pressure"`，`value`。
- 每条有音符或控制事件的 SMF 轨道生成一条 `Track`，保持源轨道顺序；一条轨道内多通道不拆轨，通道保留在每条 Note / ControlEvent 上。
- 没有音符也没有控制事件的轨道不生成 `Track`，计入 `skippedTracks`。
- 轨道名：源轨道有名字用原名，否则用 `"Track N"`（N 为源轨道序号，从 1 开始）。
- 时间线合并：所有轨道的 `0x51`、`0x58`、`0x59` 分别汇总，按 tick 升序，同 tick 后出现的覆盖先出现的。
  - 缺少 tick 0 的 tempo 时补 `{tick=0, microsecondsPerQuarter=500000}`；
  - 缺少 tick 0 的拍号时补 `{tick=0, numerator=4, denominator=4}`；
  - 调号不补默认值。
- 拍号分母 = `1 << exponent`；调号 `sharpsFlats` 按有符号 8 位解释，`minor` 非 0 即真。
- 未知元事件计入 `unknownMetaEvents` 并写 warning；SysEx 计入 `sysexEvents` 并写 warning。
- 输出数组按规范顺序排列（见 `docs/data-models.md` 2.9）：
  - `tempoMap`、`timeSignatures`、`keySignatures` 按 `tick` 升序；
  - `Track.notes` 按 `startTick`、`pitch`、`channel`、`durationTicks`、`velocity` 依次升序；
  - `Track.controlEvents` 按 `tick`、类型固定顺序、`channel`、`number`、`value`、`program` 依次升序。

### FR-3 工程 JSON 读写

`Project` 与 `daw.project` v1 文本双向转换。

验收：

- 序列化字段名、类型、嵌套结构与 `docs/data-models.md` 第 3 节一致（顶层 `format`/`version`/`ppq`/`tempoMap`/`timeSignatures`/`keySignatures`/`tracks`，Track 含 `name`/`notes`/`controlEvents`）；字段顺序固定。
- 反序列化后与原 `Project` 逐字段相等（含数值、字符串、数组顺序）。
- 必填字段缺失或类型错误抛 `ProjectJsonError`。
- `format` 不是 `"daw.project"`、`version` 不是 `1`、`ppq` 不是 `960` 报错。
- `tempoMap` / `timeSignatures` 不能为空且第一个元素 `tick` 必须为 0；数组必须严格按 `tick` 升序。
- 数值范围校验：pitch 0..127，velocity 1..127，channel 0..15，tick 0..0x0FFFFFFF，`microsecondsPerQuarter` 1..0xFFFFFF，拍号分子 1..255、分母为 2 的幂且 1..32768，`sharpsFlats` -7..7，CC `number` / `value` 0..127，`program` 0..127，`pitch_bend` `value` 0..16383，压力值 0..127。
- 每条 `Track` 的 `name` 非空，且至少包含一条 `Note` 或一条 `ControlEvent`。
- `keySignatures` 可以省略或为空数组；未知字段被忽略。
- 反序列化时对 `notes`、`controlEvents` 规范排序，对时间线数组不做重排但校验顺序。
- 写文件用临时文件加原子替换；读不存在的文件抛 `ProjectJsonError`。

### FR-4 Project → MIDI 导出

把 `Project` 转回 SMF format 1 字节。

验收：

- 写出的文件能被 `SmfReader` 重新解析；PPQ = 960。
- 每条 `Track` 对应一个 `MTrk`；轨道 tick 0 写轨道名（`0x03`）；每条 `MTrk` 末尾写 `0x2F`。
- 时间线事件写入第一条 `MTrk` 的对应 tick；`Project` 没有轨道时，单独写一条只含时间线和轨道结束的 `MTrk`。
- 音符写成一对通道事件：`NoteOn`（`startTick`，力度 = `velocity`）和 `NoteOff`（`startTick + durationTicks`，力度 0）。
- 控制事件按类型写回：`control_change` → `0xB0` 两字节；`program_change` → `0xC0` 一字节；`pitch_bend` → `0xE0` 且 `LSB = value & 0x7F`、`MSB = value >> 7`；`poly_pressure` → `0xA0`；`channel_pressure` → `0xD0`。
- 时间线 meta 写回：tempo 3 字节大端；拍号 `[numerator, log2(denominator), 24, 8]`；调号 `[sharpsFlats 的 8 位补码, minor ? 1 : 0]`。
- 同一 tick 的事件顺序固定：轨道名/时间线 meta → 控制事件 → `NoteOn` → `NoteOff`（保证零时长音符与同音高重叠音符配对正确）。
- delta time 用 VLQ 编码，相邻事件之间的差值正确；写出不依赖 running status。
- 导出返回 `ExportReport`，包含写出的轨道数、音符数、控制事件数。

### FR-5 CLI

- `daw_cli midi2json <in.mid> <out.json>`：读取 MIDI，转换，写出 JSON，打印轨道/音符/控制事件数量。
- `daw_cli json2midi <in.json> <out.mid>`：读取 JSON，转换，写出 MIDI，打印轨道/音符/控制事件数量。
- 成功返回 0；参数错误或解析/校验失败打印错误信息到 `stderr` 并返回非 0；不留下写到一半的输出文件。

### FR-6 往返一致性

- MIDI → JSON → MIDI → JSON：两次得到的 `Project` 逐字段相等；两次 JSON 文本相等。
- JSON → MIDI → JSON：对满足约束的 `Project`，得到的 `Project` 逐字段相等，JSON 文本相等。
- 往返不要求源文件字节相同（running status、chunk 顺序等可以变化），只要求 `Project` 语义相同。

## 5. 非功能需求

- NFR-1 确定性：同一输入的转换结果逐字节一致。
- NFR-2 跨平台：Windows MinGW 与 Linux CI 都能配置、构建并通过全部测试。
- NFR-3 自动化测试：每条 FR 的验收标准都有对应测试；CI 每次 push / PR 必须通过。
- NFR-4 依赖：除已确认的 `nlohmann/json` 3.11.2（MIT，仅 `daw_io` 私有使用）外不新增第三方依赖；测试使用项目内置轻量驱动 `tests/test_framework.hpp`。
- NFR-5 模块边界：遵循 `CLAUDE.md` 的依赖方向：`core` 不依赖 `io`，`io` 依赖 `core`，`cli` 依赖 `io`/`core`；音频相关模块本版本不涉及。
- NFR-6 错误处理：非法输入返回明确错误，不崩溃、不产生半成品文件。

## 6. 约束与假设

- 工程 PPQ 固定 960，所有 tick 为非负整数（上限 0x0FFFFFFF）。
- 工程模型不含 Clip、ID、`nextId`、渲染字段，详见 `docs/data-models.md`。
- 源 MIDI 的 format 2、SMPTE 不支持，遇到直接报错。
- 不保留事件（SysEx、歌词等元事件）在报告中计数并给 warning，不进入 `Project`。

---

# 需求文档：模型地基（v0.2.0）

- 状态：已实现并发布（v0.2.0，2026-12-24）；设计已确认（2026-12-23 冻结）
- 日期：2026-12-22
- 设计依据：`docs/decisions/0001-model-v2-decisions.md`、`docs/data-models.md` 第 8 节。

## 目标

把 `Project` 从“MIDI ↔ JSON 转换用模型”升级为**可编辑的权威文档**：Clip 模型、稳定 ID、Editor 命令与事务 undo、查询接口、tick 换算、v1→v2 迁移、命令 JSON 与 CLI 编辑入口。不涉及渲染、实时播放、平台层。

## 范围

### 做（v0.2.0）

- Project v2 数据结构：Clip、ID、混音字段、instrument、automation lane、`nextId`。
- 稳定 ID 生成与加载校验。
- `Editor`：事务、快照式 undo/redo、`baseVersion` 检查。
- 命令集：轨道、Clip、音符、控制事件、时间线、混音、instrument、automation。
- 查询接口与 CLI 查询命令。
- 命令 JSON（schema 1）与 CLI `edit`。
- `TempoMap` 换算（tick ↔ 秒 ↔ 样本）。
- `daw.project` v2 读写与 v1 自动迁移。
- 现有 v0.1.0 测试与 `testdata/midi/鸟之诗.mid` 往返适配 v2。

### 不做（v0.2.0 非目标）

- 引擎、渲染、WAV、实时播放、平台层。
- tempo 渐变（线性/指数速度变化）；时间线事件之外的编辑级联。
- 音频 Clip、采样器、插件。
- 量化/吸附等编辑算法（命令只做直接修改）。
- 交互式命令行 shell（连续读取命令的会话）、undo 历史持久化。
- SMF format 2、SMPTE 保留。

## 功能需求

### FR-1 Project v2 模型与 ID

- 数据结构与 `docs/data-models.md` 第 8 节一致：含 Clip、稳定 ID、混音字段（gain/pan/mute/solo/route）、instrument、automation lane；坐标约定为 Clip 内事件相对 tick，`Clip.startTick`、时间线事件与 automation 点用绝对 tick。
- ID 格式 `<前缀><序号>`；全局 `nextId`；加载校验唯一且 `nextId` 大于最大序号，不满足报错。
- `Track` 可为空 `clips`；`Clip` 可为空 `notes`/`controlEvents`。
- 排序规范：`notes` 按 `startTick`、`pitch`、`channel`、`durationTicks`、`velocity` 升序；`controlEvents` 按 `tick`、类型固定顺序、`channel`、`number`、`value`、`program` 升序；`clips` 按 `startTick` 升序、同 `startTick` 按 `id` 字典序；`automation` 按 `parameter` 升序，`points` 按 `tick` 升序。

验收：
- 构造含多轨、多 Clip、混音字段、instrument、automation lane 的 Project，克隆后逐字段相等。
- 非法字段（ID 重复、`nextId` 过小、pan 越界、route 非法、参数未知、排序违规等）在加载/校验时报错。

### FR-2 `Editor` 事务与 undo/redo

- `executeBatch(commands)`：一次 = 一个事务 = 一步 undo；任何命令校验失败则整批回滚，project 不变，不 push undo。
- `undo()` / `redo()`；`version` 在每次成功事务、undo、redo 后加一；`canUndo()` / `canRedo()`。
- `baseVersion` 是**事务级**参数：一个批次只能有一个 `baseVersion`，必须等于执行前的 `version`；不匹配则整批拒绝且无副作用。批内各条命令不再各带 `baseVersion`。
- 新事务成功后清空 redo 栈；undo 栈满 100（可配置）时丢弃最旧的快照。
- `nextId` 不回退：undo 恢复快照后，`nextId` 取恢复前后两者的较大值。
- 走带、播放状态和查询不进 undo。

验收：
- 成功事务后 `version` +1；失败事务后 `version` 不变、内容不变。
- undo 恢复上一状态；redo 恢复；undo 后 `nextId` 不小于原值。
- 批量命令中途失败完全回滚。
- `baseVersion` 不匹配被拒绝。

### FR-3 命令集

所有命令的参数在 C++ 结构体与命令 JSON 的 `args` 中使用同一组字段名（下方列出）；返回 `CommandResult`（受影响的 Track/Clip/Note/ControlEvent/Lane/Point 计数，以及本次新建的 ID 列表 `createdIds`）。命令 `op` 名称与参数：

| `op` | `args` | 新建 ID | 失败条件（除字段缺失/类型错外） |
|---|---|---|---|
| `add_track` | `{name, channel?, gain?, pan?, mute?, solo?, instrument?}`（省略的可选项取默认值：channel=0、gain=1.0、pan=0.0、mute=false、solo=false、instrument=`{id:"builtin.synth", preset:"default"}`，见 `docs/data-models.md` 8.3） | Track | name 为空；channel 不在 0..15；pan 不在 -1..1；gain 非有限数；instrument 的 id/preset 为空 |
| `remove_track` | `{trackId}` | — | trackId 不存在 |
| `set_track_name` | `{trackId, name}` | — | name 为空 |
| `set_track_channel` | `{trackId, channel}` | — | channel 不在 0..15 |
| `set_track_instrument` | `{trackId, instrument:{id, preset}}` | — | id/preset 为空 |
| `set_track_gain` / `set_track_pan` | `{trackId, value}` | — | gain 非有限；pan 不在 -1..1 |
| `set_track_mute` / `set_track_solo` | `{trackId, value}` | — | trackId 不存在 |
| `add_clip` | `{trackId, startTick, lengthTicks}` | Clip | startTick/length 为负或和超过 0x0FFFFFFF |
| `remove_clip` | `{clipId}` | — | clipId 不存在 |
| `move_clip` | `{clipId, startTick}` | — | startTick 为负或 `startTick+lengthTicks` 超过 0x0FFFFFFF |
| `resize_clip` | `{clipId, lengthTicks}` | — | lengthTicks 为负或 `startTick+lengthTicks` 超过 0x0FFFFFFF；可缩短/扩展，不删除事件 |
| `add_notes` | `{clipId, notes:[{pitch, velocity, channel?, startTick, durationTicks}]}`；`channel` 省略时取所属 Track 的 `channel` | 每个 Note | pitch 不在 0..127；velocity 不在 1..127；channel 不在 0..15；startTick/durationTicks 为负；`clip.startTick + startTick + durationTicks` 超过 `0x0FFFFFFF` |
| `remove_notes` | `{clipId, noteIds:[...]}` | — | 任一 noteId 不存在或不在该 clip |
| `move_notes` | `{clipId, noteIds:[...], deltaTicks}`；`deltaTicks` 加到每个音符的 `Note.startTick`（相对 tick） | — | 任一 noteId 不属于该 clip；移动后任一 `startTick < 0`，或 `clip.startTick + 新 startTick + durationTicks > 0x0FFFFFFF` |
| `set_note_velocity` | `{clipId, noteIds:[...], value}` | — | value 不在 1..127 |
| `set_note_duration` | `{clipId, noteIds:[...], durationTicks}` | — | 负值；绝对结束超上限 |
| `add_control_events` | `{clipId, events:[{tick, type, channel, number?, value?, program?}]}`；`channel` 必填 | 每个 ControlEvent | 未知 `type`；`channel` 不在 0..15；`tick < 0` 或绝对 tick 超上限；按 `type` 校验 `number`/`value`/`program` 范围（CC number/value 0..127、program 0..127、pitch_bend value 0..16383、压力 0..127） |
| `remove_control_events` | `{clipId, eventIds:[...]}` | — | 任一 eventId 不存在或不在该 clip |
| `set_control_event` | `{clipId, eventId, tick?, type?, channel?, number?, value?, program?}`（给出要改的字段，未给字段不变） | — | 未知 eventId 或不在该 clip；未知 `type`；`channel`/`tick`/`number`/`value`/`program` 按变更后的 `type` 校验（CC number/value 0..127、program 0..127、pitch_bend value 0..16383、压力 0..127，channel 0..15） |
| `set_tempo` | `{tick, microsecondsPerQuarter}` | — | tick < 0 或 > 0x0FFFFFFF；值不在 1..0xFFFFFF |
| `remove_tempo` | `{tick}` | — | tick == 0 或不存在 |
| `set_time_signature` | `{tick, numerator, denominator}` | — | tick < 0 或 > 0x0FFFFFFF；分子不在 1..255；分母不是 2 的幂或不在 1..32768 |
| `remove_time_signature` | `{tick}` | — | tick == 0 或不存在 |
| `set_key_signature` | `{tick, sharpsFlats, minor}` | — | tick < 0 或 > 0x0FFFFFFF；sharpsFlats 不在 -7..7 |
| `remove_key_signature` | `{tick}` | — | tick 不存在（调号无 tick 0 约束） |
| `add_automation_points` | `{trackId, parameter, points:[{tick, value}]}` | 不存在 lane 时新建 AutomationLane | parameter 不是 `gain`/`pan`；tick 不在 0..0x0FFFFFFF；value 非有限数 |
| `set_automation_point` | `{trackId, parameter, tick, value}` | 不存在 lane 时新建 | 同上 |
| `remove_automation_points` | `{trackId, parameter, ticks:[...]}` | — | 任一 tick 不存在 |
| `remove_automation_lane` | `{trackId, parameter}` | — | lane 不存在 |

所有命令的公共规则：

- ID 引用（`trackId`、`clipId`、`noteIds`、`eventIds`）必须存在且归属正确；否则整批失败。
- 时间线列表（tempoMap、timeSignatures、keySignatures）保持按 tick 严格升序；同 tick 写入是覆盖（upsert）。
- `add_automation_points`：lane 不存在时创建，ID 生成 `a` 前缀；点为 upsert，同 tick 后写入覆盖。
- `move_notes` 的 `deltaTicks` 可负；不跨 Clip（`noteIds` 必须都属于 `clipId`）。
- `set_control_event` 修改 `type` 时，旧类型专属字段中不属于新类型的字段被清除（新类型所需字段必须在本次 `args` 中给出，否则校验失败）。
- 每次成功命令后把 `notes`、`controlEvents`、`clips`、`automation`、`points` 重新按规范顺序排序；数组顺序在命令结果里始终是规范顺序。

验收：
- 上表每一行至少一个成功用例、一个失败用例（失败不改状态、`version` 不变）。
- 删除级联：`remove_track` 删除其 clips/notes/controlEvents/automation；`remove_clip` 删除其内容。
- 时间线命令：tick 0 约束（tempo、拍号必须保留 tick 0 的条目；不允许删除 tick 0）。
- `resize_clip` 可缩短/扩展；内容保留在模型内、不在窗口内擦除。
- 末尾数组顺序符合规范排序。
- undo/redo 覆盖每类命令。

### FR-4 查询接口

- C++ 只读函数族：查询 Project 概要、Track、Clip、音符、控制事件、automation、时间线，返回结构化内存类型（值拷贝或只读视图）。
- 查询不修改任何状态，不受 `baseVersion` 影响。
- 查询结果序列化为 JSON 输出时使用与命令 JSON 一致的字段命名；CLI 的查询命令（FR-5）就是这些序列化结果的文本形态。

验收：
- 查询结果与构造的 Project 一致；查询不改变 `version`。
- 未知 ID 返回空结果或明确错误（每个查询函数固定一种行为并在文档写明）。实现约定（`core/include/daw/core/query.hpp`）：`find*` 返回 `std::nullopt`；`notesOfClip`/`controlEventsOfClip`/`automationOfTrack`/`automationPoints` 在父 ID（或 lane 参数）不存在时返回 `std::nullopt`、父对象存在但为空时返回空 vector；`listClips` 对未知 `trackId` 返回空 vector；`listTracks`/`timelineOf` 不会失败；CLI `notes`/`controls` 对未知 `clipId` 输出 `error: clip '<id>' does not exist` 并以非 0 退出。

### FR-5 命令 JSON 与 CLI

- 命令文件：`{ "schema": 1, "baseVersion": 0, "commands": [ { "op": "add_track", "args": {...} }, ... ] }`；`baseVersion` 在顶层（事务级）；一个文件一次执行 = 一个事务。`schema` 不是 1，或 `baseVersion` 缺失、非整数或负数：报错，不执行。工程 JSON 不保存 version，CLI 每次 `edit` 从 `Editor` version 0 开始，因此命令文件的 `baseVersion` 必须为 0。
- CLI `edit <project.json> <commands.json> <output.json>`：加载（含 v1 迁移）→ 执行 → 保存 v2 → 在 stdout 打印一行摘要：`tracks=<执行后全工程轨道数> notes=<执行后全工程音符数> controlEvents=<执行后全工程控制事件数> created=<本次 createdIds 逗号分隔>`；失败则非 0 且不写输出。
- CLI 查询：
  - `show <project.json>`：stdout 输出单行概要（`ppq=960 tracks=... clips=... notes=... controlEvents=...`）；
  - `notes <project.json> <clipId>`：stdout 输出 JSON 数组，元素为 `{id, pitch, velocity, channel, startTick, durationTicks}`（按规范顺序）；
  - `controls <project.json> <clipId>`：stdout 输出 JSON 数组，元素为 ControlEvent 的 JSON 形态（同 `daw.project` 的 controlEvents 元素）。
- 错误：所有命令失败时 `stderr` 输出 `error: <message>`，退出码非 0（与 v0.1.0 CLI 现有写法一致）。
- 保留 `midi2json` / `json2midi`，输出升级为 v2 JSON（不提供写 v1 的开关）。

验收：
- 命令 JSON 往返：v2 Project → 命令文件 → 执行 → 与直接 C++ 执行结果一致。
- 非法 JSON / 未知 op / 非法参数：非 0、不写输出。
- `show` / `notes` / `controls` 输出稳定可断言（逐字比较）。

### FR-6 TempoMap 换算

- `TempoMap` 由 `Project.tempoMap` 构造；提供 `secondsForTick(Tick) -> double`、`tickForSeconds(double) -> Tick`、`framesForTick(Tick, int sampleRate) -> Frame`、`framesPerTick(Tick, int sampleRate) -> double`。
- 分段常量（每个 `TempoEvent` 到下一个 `TempoEvent` 之间速度不变）。
- 越界 tick 钳位：`tick < 0` 按 tick 0 计算；`tick > 最后一个 tempo 事件之后` 按最后一段 tempo 外推（不钳到最后一个事件的 tick）。
- `tickForSeconds` 对负秒返回 0；超过 `secondsForTick(最后一个 TempoEvent.tick)` 的时间按最后一段 tempo 外推。

验收：
- 120 BPM / PPQ 960：tick 1920 = 1 秒；48000 采样率下 1 秒 = 48000 帧。
- 多段 tempo：跨段换算精确（例如 500000 到 tick 960、之后 1000000：tick 1920 对应 0.5 s + 1.0 s = 1.5 s）。
- 负 tick 按 0 计算；超末端 tick 按最后一段外推。
- 往返 `tick → seconds → tick` 误差在 1 tick 内。

### FR-7 JSON v2 读写与 v1 迁移

- `daw.project` version 2 读写；v1 加载自动迁移为 v2 并标记。
- 迁移规则：`docs/data-models.md` 8.5 节（每条 Track 生成一个 Clip，事件改为相对 tick，按轨道顺序分配 ID，补默认混音/instrument/automation 字段，时间线原样保留）。
- 未知 version 报错；v2 校验规则见 `docs/data-models.md` 8.4 节（位置 tick 0..0x0FFFFFFF，`startTick+lengthTicks` 不超过上限，ID 为类型前缀+正整数且全工程序号唯一，数值范围与数组排序）。

验收：
- v1 文件迁移后：每轨一个 clip，事件相对 tick 正确，ID 连续，默认字段补齐；原时间线不变。
- v2 往返：serialize → deserialize 逐字段相等；文本稳定。
- v1 JSON 迁移后导出再导入，两次 v2 JSON 文本一致。
- 非法 v2：所有范围/排序/ID 校验有对应拒绝测试。

### FR-8 v0.1.0 适配

- 现有测试（`tests/` 下 53 个）更新到 v2 模型语义；`tests/acceptance/` 的 295 项黑盒验收由人工按 v2 更新并在 PR 里贴运行结果（该套件不在 CMake 中）；`midi2json`/`json2midi` 输出 v2 JSON。
- 真实文件 `testdata/midi/鸟之诗.mid` 往返仍通过（v2 文本稳定）。
- `ImportReport` / `ExportReport` 保持；导入器生成单 Clip（startTick = 最早事件绝对 tick，clip 内相对 tick；ID 分配顺序同 `docs/data-models.md` 8.5 节）。

## 非功能需求

- NFR-1 确定性：相同输入转换/迁移结果逐字节一致。
- NFR-2 跨平台：Windows MinGW 与 Linux CI 均通过；新增代码遵守 `CLAUDE.md` 红线。
- NFR-3 测试：每条 FR 验收有自动化测试；独立黑盒验收套件更新。
- NFR-4 依赖：不新增第三方依赖。
- NFR-5 性能：10000 音符工程的快照 undo 在合理时间内（目标 < 100ms/事务，测试可放宽）。
- NFR-6 错误处理：非法输入明确报错，不产生半成品文件。

---

# 需求文档：离线引擎（v0.3.0）

- 状态：已实现并发布（v0.3.0，2026-12-25）；设计已确认（2026-12-24 冻结）
- 日期：2026-12-24
- 设计依据：`docs/decisions/0002-offline-engine-decisions.md`、`docs/data-models.md` 第 9 节。

## 目标

把 `Project` 离线渲染为 WAV 文件：从工程生成只读的渲染快照，经采样级调度与内置合成器合成、混音，输出确定的立体声 PCM 数据并写成 WAV。不涉及实时播放、音频设备、音频 clip、控制事件消费。

本节术语：int16（16 位有符号整数，WAV 的采样格式）、sample（采样点，音频最小时间单位）、span（`std::span`，连续内存视图）、golden（与手算/预存参考结果逐样本比对）、NaN/Inf（非数字/无穷大浮点值）、RF64（超过 4GiB 的扩展 WAV 容器）；PCM、WAV、RIFF 见 `docs/data-models.md` 9.4 节。

## 范围

### 做（v0.3.0）

- 新建 `engine/` 模块：`RenderSnapshot`、`Renderer`、`SynthPreset`（仅内置 `default`）。
- 快照构建：速度表/拍号表归一化、轨道参数与 `audible`、`instrument` 解析、automation 只留 `gain`/`pan`、音符按 Clip 播放窗口展开为绝对 tick 的 `NoteOn`/`NoteOff`（带 `noteInstance`）、事件排序。
- 调度与渲染：`Renderer::prepare`（tick → sample、包络秒 → 采样数、总帧数）、`Renderer::renderBlock`（逐 sample 触发事件、`Voice` 合成、包络、混音、automation 逐 sample 插值）。
- 混音：轨道 gain、pan、mute/solo、voice 固定余量。
- 离线渲染 API：`renderOffline(snapshot, config) -> OfflineRenderResult`。
- `io`：`WavWriter`（16-bit PCM 立体声 RIFF）。
- `cli`：`render <project.json> <out.wav>`。
- 测试：确定性、block size 无关、事件时序、混音、automation、Clip 窗口、总帧数、空工程、WAV 头。

### 不做（v0.3.0 非目标）

- 实时播放、音频设备（WASAPI/Oboe）、循环、节拍器、播放中快照切换（阶段 2「实时播放」）。
- 控制事件消费（CC64 延音、Pitch Bend、CC7/CC11）、Program Change/Pressure 消费（阶段 4「MIDI 语义补全」）。
- 除 `default` 外的 preset；效果器、bus/发送、延迟补偿；采样器、时间拉伸、音频 clip（阶段 6「音频能力」/ 阶段 7「效果与插件」）。
- 修改 `core` 模型或 `Project` 字段；多声道输出（只支持立体声）；位深可配（固定 16-bit）；采样率由 `RenderConfig.sampleRate` 指定（默认 48000），写入 `WavFormat.sampleRate`。
- Android/NDK、UI。

## 功能需求

### FR-1 渲染快照

- `buildRenderSnapshot(const Project&) -> RenderSnapshot`（`engine` 模块），结构按 `docs/data-models.md` 9.2 节。
- 速度表/拍号表归一化：通过 `validateProject` 的工程已满足 `docs/data-models.md` 8.4 节时间线规则（非空、首项 tick 0、严格升序），原样使用；不满足时按 `docs/data-models.md` 9.5 节归一化规则兜底（① 空表补 `[{tick 0, 缺省值}]`（速度 500000、拍号 4/4）并结束；② 按 `tick` 稳定排序；③ 同 `tick` 只保留原数组中最靠后的一条；④ 去重后首项 `tick > 0` 则在 tick 0 补缺省值；去重后首项 `tick < 0` 不改动，交 `prepare` 构造 `TempoMap` 时抛 `std::invalid_argument`）。
- 轨道：`gain`/`pan` 校验（`gain` 有限、`pan` 在 `-1..1`，非法抛错）并拷贝；`audible` 由 mute/solo 算好（任意轨道 solo 时只留 `solo && !mute`，否则留 `!mute`）；`(instrument.id, instrument.preset)` 查内置预设表，未知抛错；automation 只保留 `gain`/`pan`。
- 音符展开：绝对起点 = `Clip.startTick + Note.startTick`，绝对终点 = 起点 + `durationTicks`；播放窗口 `[Clip.startTick, Clip.startTick + Clip.lengthTicks)`：起点在窗口之外（`< Clip.startTick` 或 `>= Clip.startTick + Clip.lengthTicks`）丢弃，终点越过窗口末尾则截到窗口末尾；`durationTicks == 0` 跳过；`velocity == 0` 也跳过（v2 校验要求 `Note.velocity` 1..127，该条仅防御未经校验的 `Project`）；每个实际进入 `events` 的音符产生共享 `noteInstance` 的 `NoteOn`/`NoteOff`，`noteInstance` 从 1 开始按 `docs/data-models.md` 9.2 的分配顺序（`tracks` 数组顺序 → 每轨 `clips` 规范顺序（8.2 节：按 `startTick` 升序、同 `startTick` 按 `id` 字典序）→ Clip 内 `notes` 规范顺序（8.2 节：按 `startTick`、`pitch`、`channel`、`durationTicks`、`velocity` 升序））依次分配；被窗口丢弃、零时长、零力度的音符不占号。
- 事件排序：`tick` 升序 → `kind` 数值升序（`NoteOff` 在前，`NoteOn` 在后）→ `noteInstance` 升序。
- 快照不含对 `Project` 的引用；控制事件不进入 `events`。

验收：
- 单音符工程：`events` 两条，`tick` 为绝对 tick，`noteInstance` 相同，顺序正确。
- Clip 窗口：起点在窗口外丢弃；跨窗口末尾截断；零时长/零力度跳过。
- `audible`：单轨 mute 不发声；两轨一个 solo 只留 solo；solo+mute 不发声；无 solo 时留未被 mute 的。
- 未知 `instrument.id`/`preset` 抛错；`gain`/`pan` 非法抛错（`gain` NaN/Inf、`pan` 超出 -1..1）。
- 归一化兜底：空 `tempoMap` → 默认 `{0, 500000}`；首项 `tick > 0` 补 tick 0；同 tick 多条保留原数组最靠后一条。
- 多 Clip 同轨、多轨事件的 `trackIndex` 与绝对 tick 正确；automation 只保留 `gain`/`pan`。

### FR-2 调度与离线渲染

- `Renderer`（`engine`）构造时接收 `const RenderSnapshot&`；`prepare(RenderConfig)` 允许分配/抛异常；`renderBlock(std::span<float> interleaved, std::size_t frames)` 不分配/不加锁/不做 IO/不抛异常，一次调用处理 `min(frames, blockSize, totalFrames − 当前绝对采样点)` 帧并返回实际处理帧数（`totalFrames` 已到达时返回 0；要求 `interleaved.size() >= 2 × min(frames, blockSize, totalFrames − 当前绝对采样点)`）；`Renderer` 暴露被忽略的 `NoteOn` 计数 `ignoredNoteOns()` 供测试断言。
- `RenderConfig { sampleRate=48000, blockSize=512 }`；`prepare` 用 `core::TempoMap::framesForTick(tick, sampleRate)` 把事件 tick 换成 sample（与单元测试同一换算口，避免 `double` 秒数再乘采样率在边界 tick 差 1），包络秒换采样数用 `llround(seconds × sampleRate)`；事件按 sample 升序稳定排序，同 sample 保持快照 `events` 的 `tick`→`kind`→`noteInstance` 顺序。
- 总帧数：对每条轨道取该轨最后一个 `NoteOff` 的 sample + 该轨 `releaseSamples`，`totalFrames` 为各轨结果的最大值；没有任何 `NoteOff` 的工程（含空工程）为 0。
- `renderOffline(snapshot, config) -> OfflineRenderResult { sampleRate, channels=2, frameCount, interleaved }`：prepare 一次后循环 `renderBlock`（每块请求 `config.blockSize` 帧；最后一块实际处理 `min(blockSize, totalFrames − 当前)` 帧）直到 `totalFrames`；`frameCount == totalFrames`，`interleaved` 长度 = `frameCount × 2`。
- 确定性：同一 snapshot + config 两次渲染逐字节一致。
- block size 无关：同一 snapshot，`blockSize` 32 / 64 / 512 渲染结果逐样本相等。

验收：
- 示例工程（`docs/data-models.md` 9.6 节）：NoteOn@0 → sample 0，NoteOff@480 → sample 12000，totalFrames 14400（120 BPM、PPQ 960、48000 采样率）。
- 多段 tempo：事件 sample 位置与 `TempoMap` 一致。
- `renderBlock` 返回实际写入帧数，调用到 `totalFrames` 为止；输出长度 = frameCount × 2。
- block size 32/64/512 三份 `interleaved` 相等（逐样本 `==`）。
- 同输入两次 `renderOffline` 结果逐字节相等。

### FR-3 合成器与 Voice

- 内置预设表：仅 `builtin.synth` / `default`（`SynthPreset{Sine, 0.005, 0.080, 0.70, 0.050, 0.0}`）。`SynthPreset` 字段范围：`attackSeconds`/`decaySeconds`/`releaseSeconds` 不小于 0，`sustainLevel` 在 0..1，`cutoffHz` 不小于 0 且有限（`cutoffHz` 为 0 或 ≥ `0.45 × sampleRate` 时不滤波）。
- 固定容量 `Voice` 池 64 个；`NoteOn` 找空闲 voice，没有空闲则忽略新音符并计数（`Renderer` 暴露被忽略数量，测试可断言）；`NoteOff` 按 `noteInstance` 匹配进入释放。
- 频率：`440 × 2^((pitch − 69) / 12)`；`phaseIncrement = 2π × 频率 / sampleRate`。
- 振幅：`velocity / 127 × 0.1`。
- 包络：attack 按 `age / attackSamples` 从 0 升到 `(attackSamples − 1) / attackSamples`，`age = attackSamples` 进入 decay 时取 1 → decay 线性降到 `sustainLevel` → 保持 → release 从进入释放时按当前 `age` 求出的包络值（`releaseStart`）线性下降，最后一个释放采样为 `releaseStart / releaseSamples`，释放完 `releaseSamples` 个采样后 voice 归还（置空闲）；`durationTicks` 很小/很大的音符都正确（含起音中途 NoteOff：`releaseStart` 按 NoteOff 当时 `age` 的分段公式取值）。
- 一阶低通：`cutoffHz == 0` 时不滤波；`0 < cutoffHz < 0.45 × sampleRate` 时 `filterAlpha = 1 − exp(−2π × cutoffHz / sampleRate)`，状态递推 `filterState += filterAlpha × (x − filterState)`（初值 0，输出取 `filterState`，见 `docs/data-models.md` 9.3 与 9.5）；`cutoffHz ≥ 0.45 × sampleRate` 时旁通（`filterAlpha = 1.0`）。
- 同类音符重叠：同一音高两个重叠音符各占一个 voice，`NoteOff` 只结束匹配 `noteInstance` 的那个。

验收：
- 单正弦音符：输出波形与手算/参考一致（起音 0→1 共 241 个采样：采样点 0 为 `envelope=0`、239 为 `239/240`、`age=240` 进入衰减且 `envelope=1`；240..4079 衰减到 `1 − 0.3 × 3839/3840`；4080..11999 保持 0.7；12000..14399 线性释放：12000 为 0.7、14399 为最后一个释放采样 `0.7/2400`，14400 起 voice 归还；释放期间相位与频率不变）。
- 零时长/零力度音符不发声：只有这类音符的工程（无任何 `NoteOff`）`totalFrames = 0`，输出 0 帧（WAV 仅 44 字节头）。
- 同一音高重叠两音符分别启停，互不影响。
- 64 voice 池满时新音符被忽略并计数，已发声的不受影响。
- 频率：A4（pitch 69）= 440 Hz；C4（pitch 60）= 261.63 Hz（以过零计数（数采样点符号变化次数）或 FFT（快速傅里叶变换，把信号分解成频率成分）断言，容差 ±0.5%）。

### FR-4 混音与 Automation

- 轨道静态 `gain` 直接乘；`pan` 用 balance law（声像平衡律）：pan<0 左 1、右 1+pan；pan>0 左 1−pan、右 1；pan=0 两边 1。
- `audible == false` 的轨道贡献 0。
- automation：`gain`/`pan` lane 存在且至少 1 个点时，按 sample 线性插值覆盖静态值；首点之前取首点值、末点之后取末点值；gain 结果 clamp（夹取，超出范围时取边界值）到 ≥0（不设上限，`interleaved` 允许超出 ±1，WAV 写出时夹取），pan clamp 到 -1..1；未知参数忽略。
- automation 不影响事件时序与总帧数。

验收：
- 多轨相加：两轨增益 1.0 与 0.5 的同一音符，`interleaved` 浮点值为两者之和（`renderBlock` 内不限幅，超过 ±1 的部分到 WAV 写出时夹取）。
- pan：左偏、右偏、居中输出左右声道比值正确。
- mute/solo 与 `audible` 生效。
- gain automation 随时间变化（例如 0→1 与 1→0 两点线性插值）；`pan` automation 同；首点前/末点后保持端点。
- automation 与实际静态值同时存在时覆盖静态值。

### FR-5 WAV 写出

- `io::WavWriter`：`WavFormat { sampleRate, channels, bitsPerSample=16 }`；`serialize(const float* interleaved, std::size_t frameCount, const WavFormat&) -> std::vector<std::uint8_t>`、`save(const std::filesystem::path&, const float* interleaved, std::size_t frameCount, const WavFormat&)`；只接受基础类型输入、不依赖 `engine`（`io` 只依赖 `core`，`cli` 拆包传入 `OfflineRenderResult` 的字段）。
- 校验顺序：先校验格式——`bitsPerSample != 16`、`channels != 2`、`sampleRate <= 0` 抛 `std::invalid_argument`；再做溢出检查——`frameCount > (0xFFFFFFFF − 36) / (channels × 2)`（等价于 RIFF chunk size 超过 32 位，用不溢出的比较）抛 `std::invalid_argument`；最后才读 `interleaved` 缓冲（`frameCount == 0` 时不解引用，可为空指针）。
- 44 字节 RIFF 头：`RIFF` + RIFF chunk size（= 36 + `frameCount × channels × 2` = 文件总字节数 − 8）、`WAVE`、`fmt `(PCM=1, channels, sampleRate, byteRate = sampleRate × channels × 2, blockAlign = channels × 2, bits=16)、`data` + 数据长度（= `frameCount × channels × 2`）；小端 16-bit 交错 PCM。`36 + frameCount × channels × 2 > 0xFFFFFFFF`（RIFF chunk size 超过 32 位）时 `serialize`/`save` 抛 `std::invalid_argument`（v0.3 不切分 RF64）。
- 浮点 → int16：先把输入夹到 `[-1, 1]`（`x >= 1` 记 1、`x <= -1` 记 -1；NaN 记 0），再 `llround(xClamped × 32767.0)`（四舍五入到最近整数，`std::llround`），结果在 `[-32767, 32767]`：`-1 → -32767`、`0 → 0`、`1 → 32767`、`-2 → -32767`、`2 → 32767`、`NaN → 0`。
- 空工程（0 帧）输出只有 44 字节头。

验收：
- WAV 头字段逐字节正确（`RIFF`、`WAVE`、`fmt `、`data`、长度、byteRate、blockAlign）。
- 已知浮点样本转 16-bit 的边界（`-1 → -32767`、`0 → 0`、`1 → 32767`、`-2 → -32767`、`2 → 32767`、`NaN → 0`）。
- 空结果 44 字节（`interleaved == nullptr` 且 `frameCount == 0` 不解引用）；有数据时文件长度 = 44 + frameCount × channels × 2。
- `bitsPerSample != 16`、`channels != 2`、`sampleRate <= 0`、RIFF chunk size 超过 32 位时抛 `std::invalid_argument`。
- `save` 写出的文件长度正确，测试解析其 44 字节头逐字段核对（v0.3.0 不做 WAV 读取，读取留在路线图阶段 6）。

### FR-6 CLI `render`

- `daw_cli render <project.json> <out.wav>`：加载工程（含 v1 迁移提示）→ `buildRenderSnapshot` → `renderOffline(snapshot, {48000, 512})` → `WavWriter::save`；stdout 输出一行摘要 `rendered: sampleRate=<n> channels=<n> frames=<n> duration=<秒>s`（`duration` = `frames / sampleRate`，按 `std::fixed` + `std::setprecision(3)` 格式化，如 0 帧为 `0.000`）；失败 stderr `error: <message>`、退出码非 0、不写输出文件。
- 沿用现有 CLI 约定：参数个数错误或未知命令退出码 2；运行失败（未知 version / 非法工程 / 未知 instrument / 写文件失败）stderr 输出 `error: <message>`、退出码 1。

验收：
- 合法工程 → 生成 WAV，头/长度正确；摘要行可断言。
- 非法工程（未知 instrument、非法 JSON）→ 非 0、不写输出。
- v1 JSON 输入 → stderr 迁移提示、正常渲染。
- 空工程 → 44 字节 WAV。

## 非功能需求

- NFR-1 确定性：同输入同配置输出逐字节一致。
- NFR-2 跨平台：Linux 由 CI（`ubuntu-latest`）构建、测试全过；Windows MinGW 由开发机 `cmake --preset dev` 构建、测试全过；遵守 `CLAUDE.md` 红线（实时路径无分配/锁/IO/异常；engine 不碰文件系统；依赖方向 `engine`/`io` → `core`，`cli` → `core`/`engine`/`io`/`platform`）。
- NFR-3 测试：每条 FR 的验收有自动化测试；独立黑盒验收套件（`tests/acceptance/acceptance_test.cpp`）保留现有检查并新增 `render` 相关检查，在 PR 贴检查数与失败数。
- NFR-4 依赖：不新增第三方依赖。
- NFR-5 性能：渲染不要求实时，但 60 秒、8 轨、1000 音符的工程离线渲染应在 5 秒内完成（在开发机上以测试或人工计时记录实际耗时）。
- NFR-6 错误处理：未知 instrument、非法工程明确报错；`RenderConfig.sampleRate <= 0` 或 `blockSize <= 0` 时 `prepare` 抛 `std::invalid_argument`；未校验 `Project` 的 `microsecondsPerQuarter` 非法时由 `prepare` 构造 `TempoMap` 抛 `std::invalid_argument`；写文件失败不留半成品。
- 术语：PCM（脉码调制，未压缩音频采样格式）、WAV（标准音频文件格式）、RIFF（WAV 使用的容器格式）见 `docs/data-models.md` 9.4 节；混音结果不限制在 ±1 内，超出部分由 `WavWriter` 转 int16 时夹取。

## 约束与假设

- 工程 PPQ 固定 960；采样率可通过 `RenderConfig.sampleRate` 指定（默认 48000），WAV 的 `sampleRate` 用渲染结果的采样率。
- 控制事件在 v0.3.0 被忽略（不进入事件流）；`RenderEventKind` 与 `controller`/`value` 预留。
- 只做 `builtin.synth`/`default` 一个预设；其他 preset 名在快照构建时报错。
- 只输出立体声、16-bit PCM；不做软削波/限幅器。

---

# 需求文档：实时播放（v0.4.0）

- 状态：已实现并发布（v0.4.0，2026-12-25）；设计已确认（2026-12-25 冻结）
- 日期：2026-12-25
- 设计依据：`docs/decisions/0003-realtime-playback-decisions.md`、`docs/data-models.md` 第 10 节。

本节术语：WASAPI（Windows Audio Session API，Windows 音频会话接口）、共享模式（shared mode，不独占音频设备）、事件驱动（event-driven，等待设备事件再填充缓冲）、float32（32 位浮点数采样）、callback（回调，设备线程调用渲染函数）、click（节拍器提示音）、fade（淡入淡出）、note chase（定位后补触发正在进行的音符）、NDK（Android Native Development Kit，Android 原生开发工具包）、Oboe（Android 低延迟音频库）、AAudio（Android 原生音频 C API）、CI（持续集成，本项目在 `ubuntu-latest` 上运行）、CAS（compare-and-swap，比较并交换）、join（等待线程退出）。

## 目标

把 v0.3.0 的离线渲染路径变成可实时驱动、可定位、可循环、可换快照的播放会话，并在 Windows 上通过 WASAPI 把音频送到默认输出设备。不涉及 Android 后端、CC 语义消费、录音、音频 clip、UI。

## 范围

### 做（v0.4.0）

- 新建 `platform/` 模块：`AudioDevice` 抽象接口（`AudioDeviceInfo`、`AudioRenderCallback`、`AudioDevice`、`createDefaultAudioDevice()`）+ Windows WASAPI 共享模式事件驱动后端（仅 Windows 编译）+ 其他平台抛错实现。
- `engine`：`Renderer` 新增 `locate(frame)`、`frameForTick(tick)`、`positionFrames()`；`prepare` 额外保存 `TempoMap` 成员。
- `engine`：`PlaybackSession`（`play`/`stop`/`locateFrame`/`setLoop`/`clearLoop`/`setMetronomeEnabled`/`updateSnapshot`/`collectRetired`/`render`/查询状态）与 `ClickTrack`（拍点生成、`reset`、`mix`）；`RenderProgram` 内含 `RenderSnapshot`、`ClickTrack`、`Renderer`。
- `cli`：`play <project.json> [--seconds N]`：加载工程 → 快照 → `createDefaultAudioDevice` → 读 `info()` → 会话 → `start`；`--seconds` 到时停止；设备不可用时 `error: ...` 非 0。
- 测试：流式与离线逐样本一致、块边界/任意块大小、停止/继续/定位、循环回绕、节拍器、播放中快照切换与退休回收、空工程；不依赖真实音频设备（用假设备/直接调用 `render`）。

### 不做（v0.4.0 非目标）

- Android/Oboe/AAudio 后端与 NDK 交叉编译（挪到阶段 8「Android 音频后端」）；CI 保持 `ubuntu-latest`。
- 快照切换与定位的交叉淡化/淡入淡出、note chase（补触发正在响的音符）。
- 控制事件消费（CC64、Pitch Bend、CC7/CC11）、Program Change/Pressure 消费（阶段 4「MIDI 语义补全」）。
- count-in（预备拍）、设备选择、多声道、采样率转换、录音、音频 clip、效果/插件、UI。
- 修改 `core` 模型或 `Project` 字段；`daw_cli session` 交互式命令（阶段 3「命令/查询入口完善」）。

## 功能需求

### FR-1 `AudioDevice` 抽象与 WASAPI 后端

- `platform` 模块（只依赖标准库与 OS API，不依赖 core/engine/io）：`AudioDeviceInfo { sampleRate, channels=2, bufferFrames }`、`AudioRenderCallback`、`AudioDevice`（纯虚 `info`/`running`/`start`/`stop`、虚析构、不可拷贝/移动）、`createDefaultAudioDevice()`。
- Windows：WASAPI 共享模式、事件驱动、float32 双声道交错；`start` 用 20 毫秒缓冲时长 `Initialize` 并以 `GetBufferSize()` 更新 `info().bufferFrames`；启动时按 `bufferFrames` 先填一个缓冲再 `Start`；混音格式非 float32／非双声道／非 32 位时 `start` 抛 `std::runtime_error`；每次回调的 `frames` 满足 `1 <= frames <= start` 后的 `info().bufferFrames`（不保证相等，按当前可用帧数调用）；`stop` 置停止标志、发事件、join 音频线程（返回后不再回调）；`stop` 幂等；析构时仍在运行则自动 `stop`；`stop` 后再 `start` 抛 `std::runtime_error`。
- 非 Windows：`platform` 的 Windows 源文件不编译，`createDefaultAudioDevice()` 抛 `std::runtime_error`（Linux CI 可编译、可链接、可用假设备测会话）。

验收：
- `platform` 在 Windows 与 Linux 都能编译；Linux 上 `createDefaultAudioDevice()` 抛 `std::runtime_error`。
- 测试用 `FakeDevice`（继承 `AudioDevice`，按 `bufferFrames` 手动泵回调）驱动 `PlaybackSession`，不打开真实设备。
- `start` 失败的设备（混音格式不满足/设备不可用）抛 `std::runtime_error`、`running()` 为 false。
- WASAPI 由 `daw_cli play` 手工听音验证（开发机）。

### FR-2 `Renderer` 实时扩展

- `prepare(config)` 保存构造出的 `core::TempoMap` 为 `Impl` 成员（供 `frameForTick` 只读，渲染路径不构造）。
- `void locate(std::uint64_t frame)`：位置 `f = min(frame, totalFrames)`；清空 voice 池（含 `filterState`）；事件游标移到第一个 `sample >= f`；`currentSample = f`；每条轨道 `gain`/`pan` `AutomationCurve` 游标复位（`nextIndex` = 第一个 `frame > f` 的点，`previousFrame`/`previousValue` = 最后一个 `frame <= f` 的点，无则 `0`/首点值），下一次求值等于 9.3 节闭式规则在 `f` 处的值；不追音；不分配、不抛异常。
- `std::uint64_t frameForTick(core::Tick tick) const`：用 `prepare` 保存的 `TempoMap::framesForTick`；`prepare` 前调用抛 `std::logic_error`。
- `std::uint64_t positionFrames() const`：下一次 `renderBlock` 的起始帧；`prepare` 前为 0。
- 其余行为（`renderBlock` 返回值、`totalFrames`、`ignoredNoteOns`、确定性、block size 无关）不变；`locate` 后 `renderBlock`（无前序尾音时）与从该点离线渲染逐样本一致。

验收：
- `locate(0)` 后重新渲染与从头播放逐样本一致。
- `locate(24000)` 后渲染的样本等于离线结果从第 24000 帧起的切片（无前序尾音时；有前序尾音时 voice 已清空，按“不追音”语义）。
- `locate(totalFrames)` 或更大的帧后 `renderBlock` 返回 0；`positionFrames()` 返回 `totalFrames`（截断后）。
- `frameForTick` 与 `TempoMap::framesForTick` 一致（含多段 tempo）；`prepare` 前调用 `frameForTick` 抛 `std::logic_error`。
- 定位后的 automation 求值等于 9.3 节闭式规则在定位位置的值（含 `f` 在首点前、两点之间、控制点、末点后）。

### FR-3 `PlaybackSession` 走带与流式渲染

- `PlaybackSession(RenderSnapshot, const RenderConfig&)`；`play`/`stop`/`locateFrame`/`render`/`playing`/`finished`/`positionFrames`/`totalFrames`/`sampleRate`。构造失败抛 `std::invalid_argument`（非法 `RenderConfig`/非法快照）或 `std::bad_alloc`。
- `render(float* interleaved, std::size_t frames)` 写满 `frames × 2` 个 float；停止/结束/无数据时补零；每段长度 `min(剩余帧, config.blockSize, endFrame − 当前位置, totalFrames − 当前位置)`（循环无效时忽略 `endFrame` 项）；内部可多次调用 `renderBlock` 填满任意 `frames`。
- `play()`/`stop()`/`locateFrame()` 只写原子请求，效果在下一次 `render` 块边界生效；`stop()` 不调用 `locate`，保留位置与 voice；`playing_`/`finished_` 只由音频线程写，`play()` 不改 `finished_`；音频线程在块边界按当时的 `finished_` 决定：为 true 时重新开始（有效循环回循环起点，否则定位 0），否则从当前位置继续。
- 到达 `totalFrames` 后 `finished() == true`、`playing() == false`，后续 `render` 输出静音；`play()` 后的下一次 `render` 重新开始。
- 走带状态不进 `Document`、undo、工程 JSON。

验收：
- 无循环/无节拍器/无定位：流式输出前 `totalFrames` 帧与 `renderOffline` 逐样本一致；之后补零。
- 回调块大小 64/256/1056 与 `RenderConfig.blockSize` 512 组合，流式输出逐样本一致。
- `stop` 后 `render` 全零且位置不前进；再 `play` 从停止位置继续（voice 保留停止时的状态；无前序尾音时与离线结果对应切片一致）。
- 空工程：`play()` 后下一次 `render` 的块边界立即 `finished()` 为 true、`playing()` 为 false，输出静音。
- 播完后重复 `render` 仍静音。

### FR-4 定位

- `locateFrame(frame)` 只存原样帧号（不截断；`frame == kNoLocate`（`std::numeric_limits<std::uint64_t>::max()`）时存为 `kNoLocate − 1`，该值是保留哨兵；`locateRequest_.store(frame, release)`），音频线程在下一个 `render` 块边界截到 `totalFrames` 并执行；不追音；多次调用后者覆盖前者；块边界处理途中到达的请求由下一次 `render` 取走。
- 块边界定位后：`positionFrames = 截断后帧`，节拍器 `reset(帧)`；`帧 >= totalFrames` 时按 FR-5 的循环换算判定循环（循环有效时先定位 `frame`/`reset(frame)`，再按循环换算定位 `startFrame`/`reset(startFrame)`）——循环有效则 `positionFrames = startFrame`、`finished = false`（`playing` 不变），循环无效才 `finished = true`、`playing = false`；`帧 < totalFrames` 时 `finished = false`（若在循环区间外，按 FR-5 在块边界跳到 `startFrame`）。

验收：
- 播放中途 `locateFrame(24000)`：下一次 `render` 起从 24000 渲染，前后不混入旧 voice。
- 无有效循环时，`locateFrame(totalFrames)` 后下一次 `render` 后 `finished() == true`；再 `locateFrame(0)` 后下一次 `render` 后 `finished() == false`，`play()` 可重新播放。
- 连续两次 `locateFrame(1000)`、`locateFrame(2000)`：只生效 2000。
- `locateFrame(帧号)` 大于当前 `totalFrames`：下一次 `render` 后 `finished()` 为 true（若循环有效则跳到循环起点、`finished()` 为 false，与快照切换规则一致）。

### FR-5 循环区间

- `setLoop(startTick, endTick)` / `clearLoop()` / `loopEnabled()` / `loopStartTick()` / `loopEndTick()`；区间 `[start, end)`，先把 `endTick` 夹到 `kMaxTick`（`0x0FFFFFFF`），再校验 `start < 0` 或 `start > kMaxTick` 或夹取后 `end <= start`，不满足则返回 false 且不改原循环；下一个块边界生效。`clearLoop()` 把 `enabled` 置 false 且起止 tick 清零。
- 循环帧由当前程序 `frameForTick` 换算，`endFrame` 截到 `totalFrames`；循环有效指 `startFrame < endFrame`。
- 循环有效且播放中时：位置在 `[startFrame, endFrame)` 外则在块边界跳到 `startFrame`；到达 `endFrame` 回绕：`locate(startFrame)` + 节拍器 `reset(startFrame)`；一个 `render` 内可多次回绕；`finished` 保持 false、`playing` 保持 true；循环无效时按正常结束处理；停止态下切循环不改 `playing`。
- 回绕优先于结束：先判断循环有效且到达 `endFrame` → 回绕；否则 `totalFrames` 到达 → 结束。

验收：
- 循环 `[0, 1920)`：播放到 48000 回绕到 0，回绕后样本等于从 0 重新开始的流式输出（voice 已清空）。
- 循环区间比一次回调短（例如 `setLoop(0, 10)`：250 帧 < `bufferFrames = 1056`）：一次 `render` 内多次回绕且不无限循环；`setLoop(0, 40)`（1000 帧 < 1056）回绕一次。
- 位置在循环区间外时（如播放中 `locateFrame(50000)` 后循环 `[0, 1920)`，50000 < `totalFrames = 50400`）：块边界跳到循环起点。
- `clearLoop()` 后正常结束；`loopStartTick()`/`loopEndTick()` 返回 0。
- 快照切换后循环按新 tempo 换算。
- 循环点 tick 换算与 `Renderer::frameForTick` 一致。

### FR-6 节拍器 `ClickTrack`

- 拍点：`beatTicks = max(1, 960 × 4 / denominator)`（`kProjectPpq`，整数除法，分母大于 3840 时退化为 1 tick）、`barTicks = numerator × beatTicks`；估算拍点数为各拍号段拍点数之和（段内 `floor((段长 − 1) / beatTicks) + 1`，`段长 <= 0` 的拍号段跳过），超过 `kMaxClicks = 1'000'000` 时 `prepare` 抛 `std::invalid_argument`；每个拍号段右边界为下一个 `TimeSignatureEvent` 的 tick（最后一段到 `snapshot.endTick`），从段起点重新起拍；段起点与距段起点 `barTicks` 整倍数的拍点为强拍，其余弱拍；拍点 tick 从 0 到 `< snapshot.endTick`（`endTick == 0` 时没有拍点）；click 帧 = `renderer.frameForTick(tick)`。
- 波形：`kClickAmplitude × sin(2π f i / sampleRate) × (1 − i / clickFrames)`，强拍 1500 Hz、弱拍 1000 Hz，`kClickAmplitude = 0.25`，`clickFrames = llround(0.02 × sampleRate)`；同时响上限 `kMaxActiveClicks = 8`（满时丢弃新 click）。
- `mix(interleaved, frames, startFrame)`：按绝对帧 `a` 求 `i = a − clickFrame` 取波形（跨段继续）；`reset(frame)` 清空全部正在响的 click，`nextClick` 指向第一个 `clickFrame >= frame` 的拍点（`frame` 及之后的拍点重新触发，`frame` 之前开始的丢弃）。
- `setMetronomeEnabled(bool)` 默认 false；开启/停止/定位/回绕/重新开始/切换时对齐游标；关闭后不再混音；不改变 voice、`totalFrames`、音乐事件，不进离线输出；click 叠加直接相加、不做限幅。

验收：
- 默认关闭时流式输出与离线一致（无 click）。
- 开启后在第 0 帧（强拍）与第 24000 帧（弱拍，4/4 拍号）出现 click，频率与包络符合公式；`clickFrames == 960`。
- 6/8 拍号（`beatTicks = 480`、`barTicks = 2880`）拍点间隔正确，小节起点强拍。
- 多段拍号：第二段从段起点重新起拍；`endTick == 0` 时没有 click。
- 循环回绕后从循环起点重新对齐；播放中开关正确；关闭后正在响的 click 停止。
- 节拍器不影响 `totalFrames` 与离线输出。
- `reset(frame)` 后 `frame` 之前开始的 click 被丢弃，`frame` 处及之后的拍点会触发；跨 `mix` 段的 click 波形连续。

### FR-7 播放中快照切换

- `updateSnapshot(RenderSnapshot)`：控制线程创建新 `RenderProgram`（`Renderer::prepare` + `ClickTrack::prepare`，可分配、可抛异常；失败抛错且 `pending` 与旧程序不变）；发布到 `pending`（`exchange` 返回的旧 pending 由控制线程释放）；多次更新合并为最后一个 pending。
- 音频线程在下一个 `render` 块边界取走 `pending`（`exchange(nullptr)`）：新程序 `locate(positionFrames)`（`positionFrames` 不截断）；旧程序入无锁退休栈（CAS）；`totalFrames` 更新；`active->click.reset(positionFrames)`（节拍器随 `RenderProgram` 预准备，音频线程不调用 `prepare`）；位置保留。
- `collectRetired()` 由控制线程调用、`exchange(nullptr)` 取走退休栈全部程序并释放；音频线程从不 delete；`RenderProgram` 只在控制线程 new/delete。
- `RenderProgram` 成员顺序：`snapshot` → `click` → `renderer`（`renderer` 持有 `snapshot` 引用，必须先声明 `snapshot`）。

验收：
- 切换后新快照生效（新音符/新 tempo/新总帧数），位置保留。
- 切换为更短快照且当前位置已超其 `totalFrames`：无有效循环时 → `finished`，`positionFrames()` 保留原值（不截断）；新快照下循环有效时 → 跳到循环起点（`positionFrames()` 变为 `startFrame`，`finished` 为 false）。
- 连续两次 `updateSnapshot` 在音频线程取走前合并（只有最后一个生效；被替换的 pending 释放——测试用析构计数/测试钩子断言）。
- 准备失败（如非法快照）抛错，旧快照继续播放、原 pending 保留。
- 切换后 `collectRetired()` 调用后旧程序析构（测试用析构计数/测试钩子断言），音频线程无 delete。
- 切换后流式输出与在新快照上从当前位置离线渲染一致（无前序尾音时）。

### FR-8 CLI `play`

- `daw_cli play <project.json> [--seconds N]`：加载工程（含 v1 迁移提示）→ 快照 → `createDefaultAudioDevice` → 读 `info()` → 构造 `RenderConfig{sampleRate, bufferFrames}` 与 `PlaybackSession`（`sampleRate` 取设备值；`blockSize` 用启动前的请求值 `info().bufferFrames`，仅影响分段、不影响结果）→ `device.start(&PlaybackSession::renderCallback, &session)` → `session.play()`（开始播放的请求在下一次块边界被消费）→ `start` 成功后读更新后的 `info()`，stdout 固定输出两行：`device: sampleRate=<n> channels=2 bufferFrames=<n>` 与 `playback: frames=<n> duration=<seconds>s`（`duration = totalFrames / sampleRate`，`std::fixed` + `std::setprecision(3)`）；`--seconds N`（正浮点数，秒；`N <= 0` 或非数字视为参数错误退出码 2）到时停止，若在此之前播完则按播完结束；未提供 `--seconds` 时等待播完或 Ctrl+C；三条结束路径（`--seconds` 到时、播完、Ctrl+C）都先 `device.stop()` 再销毁会话与设备，退出码 0。
- 失败（非法工程、未知 instrument、无设备/设备格式不满足、`start` 失败）→ stderr `error: <message>`、退出码 1；参数个数错误/未知命令/`--seconds` 值非法 → 退出码 2。

验收：
- Linux CI 上运行 `play <project.json>`：`createDefaultAudioDevice` 抛错 → 退出码 1、stderr `error:`。
- 参数错误（缺参数、多余参数、未知命令、`--seconds abc`、`--seconds -1`）→ 退出码 2。
- Windows 开发机手工运行 `play` 可听到声音（不在自动化测试中验证）。

## 非功能需求

- NFR-1 实时线程纪律：`PlaybackSession::render`、`Renderer::renderBlock`/`locate`、`ClickTrack::mix`/`reset`、`AudioDevice` 回调路径不分配、不加锁、不做 I/O、不抛异常、不阻塞；会话原子量均为 `is_always_lock_free` 的基本类型（`static_assert` 固定），不得用大结构体原子；`playing_`/`finished_`/`positionFrames_`/`totalFrames_` 只由音频线程写（单写者），控制线程只读；对象回收只在控制线程（`collectRetired`、被替换的 `pending`、`~PlaybackSession()` 释放 `active_`/`pending_`/退休链）。
- NFR-2 跨平台：Linux CI（`ubuntu-latest`）构建、测试全过；`platform` 的 Windows 后端在开发机 `cmake --build --preset dev` 编译验证；Windows 未进 CI。
- NFR-3 测试：每条 FR 的验收有自动化测试；不打开真实音频设备的测试使用假设备或直接调用 `PlaybackSession::render`；独立黑盒验收套件不更新（阶段 2 不扩展验收套件）。
- NFR-4 依赖：不新增第三方依赖；`platform` 的 Windows 后端只用 Windows SDK（`Audioclient.h`、`Mmdeviceapi.h`、`Avrt.h` 等，Windows 系统自带）。
- NFR-5 性能：`render(frames)` 在 48000 采样率、8 轨、1000 音符的工程上，`bufferFrames = 1056` 的单次回调耗时应明显小于 22 毫秒（实时预算）；测试打印典型耗时，不做失败断言。
- NFR-6 错误处理：设备不可用、格式不满足、快照准备失败、非法参数明确报错；`start` 失败后资源释放干净；`stop` 幂等；`stop` 后再 `start` 抛错；析构时仍在运行则自动 `stop`。

## 约束与假设

- 采样率与缓冲帧数由设备决定；调用方（CLI）用设备 `info()` 构造 `RenderConfig`（`sampleRate` 取设备值，`blockSize` 取启动前 `info().bufferFrames` 请求值）；`PlaybackSession` 不校验采样率（不知道设备）。
- 只输出立体声、float32 交错；不做采样率转换、多声道。
- `AudioDevice` 每次回调的 `frames` 为当前可用帧数，满足 `1 <= frames <= info().bufferFrames`，不保证等于 `bufferFrames`；`PlaybackSession::render` 接受任意 `frames`。
- 定位与快照切换不追音、不淡入淡出；定位立即截断；`stop` 只停推进、保留 voice（保留的是停止时的 voice 状态）。
- 循环与节拍器是会话状态，不写入 `Project`/JSON。
- `platform/` 目录已在 `docs/roadmap.md` 范围中预留（v0.4.0 创建；同时更新 `CLAUDE.md` 目录约定）。


---

# 需求文档：命令/查询入口完善（v0.5.0）

- 状态：已实现并发布（v0.5.0，2026-12-26）；设计已确认（2026-12-26 冻结）
- 日期：2026-12-26
- 设计依据：`docs/decisions/0004-command-query-surface-decisions.md`、`docs/data-models.md` 第 11 节。

本节术语：query（查询，只读请求，不修改工程状态）、query file（查询请求文件，`daw.query` 格式的 JSON，格式见 `docs/data-models.md` 11.1 节）、schema（模式，JSON 顶层版本字段，值为整数）、op（操作名，查询的类型字符串）、gateway（网关，把外部命令/查询适配到 core 的边界层，本版本只做文档预留、不建目录）、session（会话，`daw_cli session` 启动的交互式编辑进程，内存中持有一个 `Editor`）、prompt（提示符，如 `daw> `）、EOF（end of file，标准输入结束）、canonical（规范，按固定排序规则排列）、`QueryJson`（`io::QueryJson`，把查询结果序列化成 JSON 文本的类，见 `io/include/daw/io/query_json.hpp`）、`QueryJson::run`（`QueryJson` 的静态方法，输入查询文件文本与工程，返回结果数组 JSON）、`QueryJsonError`（查询文件解析/执行失败时抛出的异常类，`std::runtime_error` 派生）、`baseVersion`（事务版本：命令文件顶层字段，必须等于执行前 `Editor::version()`）、`undoDepth`/`redoDepth`（撤销栈/重做栈深度计数，`Editor` 的两个只读方法）、`FakeDevice`（测试用假音频设备，`tests/platform/fake_audio_device.hpp`）。

## 目标

把 `core::query` 的只读查询以 JSON 查询请求文件的形式暴露出来，补齐 `QueryJson` 序列化与 CLI 查询命令，并补上 v0.4 决策 6 留到本阶段的 `daw_cli session` 交互式会话（含 v0.4 会话播放命令 `play`/`stop`/`loop`/`metronome`）；在 ADR 中记录 gateway 的预留边界。不涉及命令 JSON 格式变更、渲染/实时语义、MIDI 控制事件消费、编辑能力扩展、UI。

## 范围

### 做（v0.5.0）

- `io::QueryJson` 补齐（改现有 `io/include/daw/io/query_json.hpp` 与 `io/src/query_json.cpp`）：`summary`（结构化 JSON）、`tracks`、`automation`、`run` 与 `QueryJsonError`；保留现有 `showLine`/`notes`/`controlEvents`/`track`/`clip`/`timeline`。
- `io` 查询请求文件：`daw.query` schema 1（顶层 `schema: 1` + `queries` 数组，每项 `{op, args?}`）；解析与执行入口 `QueryJson::run(const core::Project&, std::string_view)` → 结果数组 JSON；错误类型 `QueryJsonError`。
- `cli`：新增 `query <project.json> <query.json>`、`automation <project.json> <trackId>`、`session <project.json>`（交互式：编辑、查询、播放、循环、节拍器、保存、退出）；`session` 的 `play`/`stop`/`loop`/`metronome` 复用 `PlaybackSession` 与 `AudioDevice`。`session` 的实现拆出可测试入口 `daw::cli::runSession(core::Editor&, std::istream& in, std::ostream& out, std::ostream& err, AudioDeviceFactory deviceFactory)`（`cli/cli_app.hpp` 声明；`AudioDeviceFactory = std::function<std::unique_ptr<daw::platform::AudioDevice>()>`），`daw::cli::run` 的 `session` 分支只做“加载工程 + 构造 Editor + 传 `std::cin`/`std::cout`/`std::cerr` + `createDefaultAudioDevice`”的装配；测试用 `std::istringstream`/`std::ostringstream` 与 `FakeDevice` 工厂直接驱动 `runSession`（见 11.5）。
- `core`：`Editor` 增加只读 `undoDepth()`、`redoDepth()`（供 `session status` 输出）。
- 文档：`docs/decisions/0004-command-query-surface-decisions.md`、`docs/data-models.md` 第 11 节（`daw.query` 请求/响应模型、查询 op 表、错误表、`session` 行协议）、`docs/backlog.md` v0.5.0 表、`docs/roadmap.md` 阶段 3 与当前状态、`CLAUDE.md` 当前状态、`README.md` 文档列表与用法（`query`/`automation`/`session`）。
- 测试：查询请求解析/执行/错误、`QueryJson` 新函数、`Editor` 深度 getter、CLI `query`/`automation`/`session` 脚本驱动测试（不打开真实设备）。

### 不做（v0.5.0 非目标）

- 不改命令 JSON（仍是 `schema 1`、`baseVersion` + `commands` 数组、31 个 op）；不改 `daw.project` v2 格式与 `Project` 数据结构。既有 CLI 命令的输出/退出码不变（唯一例外：`printUsage` 增加 `query`/`automation`/`session` 三行，因此既有命令在参数错误时 stderr 的 usage 文本会多这三行）。
- 不建 `gateway/` 目录、不写 gateway 代码（只在 ADR 0004 与路线图定义边界）；不做 MCP/网络/IPC 接口。
- 不做 `presets`、`--version`、`inspect`、`import` 等其他旧仓库命令；不改既有 CLI 命令（`midi2json`/`json2midi`/`edit`/`show`/`notes`/`controls`/`render`/`play`）的格式与退出码。
- 不做控制事件消费（CC7/CC11/CC64/Pitch Bend，阶段 4）、编辑增强（阶段 5）、插件宿主、Android 后端。
- 不做持久化 undo 历史、不做 session 命令行历史/补全、不做提示符（prompt）。

## 功能需求

### FR-1 查询请求文件 `daw.query`（schema 1）

- 文件顶层：`{ "schema": 1, "queries": [ { "op": "<操作名>", "args": { ... } }, ... ] }`；`schema` 必须是整数 1（浮点 `1.0`、字符串、其他整数报错）；`queries` 必须是数组（可为空）。
- 每个查询对象：`op` 必须是字符串；`args` 必须是对象，可省略（省略或 `{}` 等价；`args: null` 不是对象，报错）；对象内未知字段忽略（沿用命令 JSON 的“未知字段忽略”规则，方便扩展）；顶层多余字段（如误加 `baseVersion`）忽略。
- 解析与执行入口：`daw::io::QueryJson::run(const core::Project&, std::string_view queryJson)` 返回结果数组的 JSON 文本（单行）；解析/执行失败抛 `daw::io::QueryJsonError`（`std::runtime_error` 派生）。
- 结果：JSON 数组，长度等于 `queries` 长度，顺序一致；每个元素是该查询的数据本身（不再包一层 `data`）。
- 支持 8 个查询 op（`args` 未注明则省略或 `{}`）：

| `op` | `args` | 结果（JSON） |
|---|---|---|
| `get_project_summary` | 无 | `{"ppq":<ppq>,"tracks":N,"clips":N,"notes":N,"controlEvents":N}`（同 `core::summarizeProject`，`ppq` 取 `summary.ppq`） |
| `list_tracks` | 无 | Track 对象数组（每个同 `get_track`） |
| `get_track` | `{trackId}` | Track 对象（字段同 `QueryJson::track`：id/name/channel/gain/pan/mute/solo/route/instrument/clips/automation） |
| `get_clip` | `{clipId}` | Clip 对象（同 `QueryJson::clip`：id/startTick/lengthTicks/notes/controlEvents） |
| `get_clip_notes` | `{clipId}` | Note 对象数组（规范顺序，同 `QueryJson::notes`） |
| `get_clip_control_events` | `{clipId}` | ControlEvent 对象数组（规范顺序，同 `QueryJson::controlEvents`） |
| `get_track_automation` | `{trackId}` | AutomationLane 对象数组（按 parameter 升序；lane 字段 id/parameter/points，point 字段 tick/value；同 `QueryJson::automation`） |
| `get_timeline` | 无 | `{tempoMap:[...], timeSignatures:[...], keySignatures:[...]}`（同 `QueryJson::timeline`） |

- 错误（`QueryJsonError`，消息前缀 `Query JSON: `）：非法 JSON；顶层不是对象；`schema` 缺失（`schema is required`）/不是整数（`schema must be the integer 1`，覆盖 `1.0`、`"1"`、`null`、`true`）/整数但不是 1（`unsupported schema N`）；`queries` 缺失/不是数组；查询项不是对象或不是 JSON 对象；`op` 缺失/不是字符串/未知（消息含 `unknown query op: <op>`）；`args` 存在但不是对象；必填 `args` 字段缺失或不是字符串（消息含字段名）。
- 未知 ID 的错误消息按 op 归属：`get_track`、`get_track_automation` → `track '<id>' does not exist`；`get_clip`、`get_clip_notes`、`get_clip_control_events` → `clip '<id>' does not exist`（与 CLI `notes`/`controls` 现有消息一致）。
- 未知 ID 在 `core::query` 的 C++ 函数里仍按 `core/include/daw/core/query.hpp` 注释返回 `std::nullopt`/空（不变）；查询请求层把它当错误（FR-3 CLI 退出码 1）。

验收：
- 8 个 op 各至少一个成功用例，结果与直接调用 `core::query` + `QueryJson` 一致（逐字符比较）。
- 空 `queries` → `[]`。
- 未知 op、`schema` 不是 1（0/2/1.0/"1"/null/true）、缺 `schema`、缺 `queries`、`queries` 非数组、查询项非对象、`op` 缺失/非字符串、`args` 非对象（含 `null`）、`get_track` 缺 `trackId`、`get_clip_notes` 的 `clipId` 非字符串、未知 `clipId`/`trackId` → 抛 `QueryJsonError`，消息含对应关键字。
- 查询不修改工程；对同一工程两次 `run` 结果逐字节一致。

### FR-2 `QueryJson` 补齐

- `io::QueryJson` 新增：`static std::string summary(const core::ProjectSummary&)` → `{"ppq":<summary.ppq>,"tracks":N,"clips":N,"notes":N,"controlEvents":N}`（`ppq` 取 `summary.ppq`，当前工程模型固定 960，即 `core::document.hpp` 的 `kProjectPpq`）；`static std::string tracks(const std::vector<core::Track>&)` → Track 对象数组；`static std::string automation(const std::vector<core::AutomationLane>&)` → lane 对象数组；`static std::string run(const core::Project&, std::string_view)`（FR-1）。
- 保留现有 `showLine`、`notes`、`controlEvents`、`track`、`clip`、`timeline` 不变（键序与 `daw.project` v2 一致）；`QueryJsonError` 类在 `io/include/daw/io/query_json.hpp` 声明。
- 字段形状：Track/Clip/Note/ControlEvent/AutomationLane/Timeline 与 `QueryJson` 现有输出、`daw.project` v2 一致；`summary` 的键序固定为 `ppq`、`tracks`、`clips`、`notes`、`controlEvents`。

验收：
- `summary`/`tracks`/`automation` 输出逐字断言（含空数组 `[]`）；`tracks` 多轨、lane 多 parameter 时按规范顺序。
- 既有 `query_json_test.cpp` 用例不变且通过。

### FR-3 CLI `query` 与 `automation`

- `daw_cli query <project.json> <query.json>`：加载工程（v1 输入 stderr 迁移提示）→ 读查询文件（`cli` 自己打开；读取失败 stderr `error: cannot open file: <path>`，新约定，不带 `Project JSON:`/`Command JSON:` 前缀）→ `QueryJson::run` → stdout 输出结果数组（单行，以换行结尾）→ 不写工程文件；退出码 0。
- `daw_cli automation <project.json> <trackId>`：stdout 输出该轨道 lane 数组（同 `get_track_automation` 结果）；退出码 0。
- 失败：非法查询文件/未知 op/未知 ID/读文件失败 → stderr `error: <message>`、stdout 为空、退出码 1；`argv` 个数不是 4（程序名 + 命令名 + 2 个实参）或未知命令 → 退出码 2、stderr 输出 usage（沿用现有 CLI 约定）。
- `printUsage` 增加 `query`、`automation`、`session` 三行；`run` 的命令识别与参数个数校验同步。

验收：
- `query` 用含 8 个 op 的查询文件 → 输出数组逐字符断言；空 `queries` → `[]`。
- `query` 未知 op / 未知 clipId / schema 错 → 退出码 1、stderr `error:`、stdout 空。
- `automation` 正常（含多 lane 多 point）；未知 trackId → `error: track '<id>' does not exist`、退出码 1。
- 参数个数错 → 退出码 2；v1 输入 stderr 迁移提示。

### FR-4 CLI `session <project.json>`（编辑与查询命令）

- 启动：`daw_cli session <project.json>`（`argv` 个数不是 3 则退出码 2、stderr usage）；加载工程（v1 迁移提示）→ 构造 `core::Editor`（内存 undo 历史）→ 逐行读 stdin 直到 EOF 或 `quit`/`exit`；退出码 0。
- 可测试入口：`daw::cli::runSession(core::Editor& editor, std::istream& in, std::ostream& out, std::ostream& err, AudioDeviceFactory deviceFactory)`（声明在 `cli/cli_app.hpp`；`AudioDeviceFactory = std::function<std::unique_ptr<daw::platform::AudioDevice>()>`）。`daw::cli::run` 的 `session` 分支加载工程后调用它，传 `std::cin`/`std::cout`/`std::cerr` 与 `&daw::platform::createDefaultAudioDevice`。测试用 `std::istringstream`（脚本）、`std::ostringstream`（捕获 out/err）与返回 `FakeDevice` 的工厂直接调用 `runSession`，不打开真实设备（见 NFR-3）。
- 行协议：每行去掉首尾空白（空白指空格 `' '` 与制表符 `'\t'`，行尾的 `\r` 也去掉）；空行忽略；按第一个空白切成命令名 `name` 与参数部分 `argument`（`argument` 再去首尾空白）；若 `argument` 以成对的双引号 `"` 或单引号 `'` 包住（长度 ≥ 2 且首尾同种引号）则去掉最外层的两个引号，否则按原文本处理（`argument` 是首个空白后的整段原文，路径可含空格，引号只是可选包裹）。无参数命令（`status`、`show`、`undo`、`redo`、`play`、`stop`、`help`、`quit`、`exit`）带多余参数时忽略多余参数照常执行；需要参数的命令把整个 `argument` 当作参数。**不打印提示符**（便于脚本与测试）。输出行一般单行、以换行符结尾（`help` 是唯一多行输出）；**错误**（`error: <message>`）写 `err`，**正常状态**（如 `undo: nothing to undo`、`redo: nothing to redo`、`not playing`）写 `out`；会话继续；EOF、`quit`/`exit` 时停止播放并以退出码 0 结束。
- 版本与 `baseVersion` 语义（与 `core::Editor` 一致）：会话从 `version=0` 开始；每次成功的 `batch`、`undo`、`redo` 都使 `version` 加 1（`undo`/`redo` 不回退版本）；`undoDepth` 是 undo 栈长度（上限 100），`redoDepth` 是 redo 栈长度（`undo` 后 +1、新的 `batch` 成功后清空）；后续 `batch` 的命令文件顶层 `baseVersion` 必须等于当时 `status` 输出的 `version`，否则整批被拒（`CommandError` 原文：`baseVersion N does not match current version M`）。会话只接受既有 schema 1 命令文件（`CommandJson::loadFile` + `Editor::executeBatch`），不引入其他批处理 API。
- 命令（编辑与查询）：

| 命令 | 动作 | 成功输出 | 失败/边界 |
|---|---|---|---|
| `batch <commands.json>` | `CommandJson::loadFile` → `editor.executeBatch(batch.commands, batch.baseVersion)` | `applied: tracks=<n> notes=<n> controlEvents=<n> created=<ids>`（`<n>` 为执行后全工程计数，同 `summarizeProject`；`<ids>` 为本次 `createdIds` 逗号分隔，可为空） | 读文件/解析/`baseVersion` 不匹配/执行失败：stderr `error: <message>`（`CommandError` 或 `CommandJsonError` 原文），状态与版本不变；无参数：`error: batch requires a commands file` |
| `undo` | `editor.undo()` | `undo: ok`（`version` +1） | 无可撤销：`undo: nothing to undo`（输出到 out，不是 err） |
| `redo` | `editor.redo()` | `redo: ok`（`version` +1） | 无可重做：`redo: nothing to redo`（输出到 out） |
| `status` | 打印状态 | 两行，字面模板见 `docs/data-models.md` 11.5 节：`version=<v> undoDepth=<u> redoDepth=<r> tracks=<t> clips=<c> notes=<n> controlEvents=<e>` 与 `playback: inactive loop=<off 或 on <start>..<end>> metronome=<on 或 off>`（播放中第二行为 `playback: active position=<pos>/<total> frames`，已播完为 `playback: active position=<pos>/<total> frames finished`，之后同样接 ` loop=... metronome=...`）；计数同 `show`/`summarizeProject` | — |
| `show` | 同顶层 `show` | `ppq=960 tracks=... clips=... notes=... controlEvents=...`（同 `QueryJson::showLine`） | — |
| `notes <clipId>` | 同顶层 `notes` | JSON 数组行；未知 clipId：stderr `error: clip '<id>' does not exist` | 无参数：`error: notes requires a clip id` |
| `controls <clipId>` | 同顶层 `controls` | JSON 数组行；未知 clipId：`error: clip '<id>' does not exist` | 无参数：`error: controls requires a clip id` |
| `automation <trackId>` | 同顶层 `automation` | JSON 数组行（`QueryJson::automation`）；未知 trackId：`error: track '<id>' does not exist` | 无参数：`error: automation requires a track id` |
| `save <project.json>` | 写工程 JSON（v2） | `saved: <path>`（`<path>` 为去掉外层引号后的参数原文） | 写失败：`error: <message>`；无参数：`error: save requires a path` |
| `help` | 打印命令列表 | 文本见 `docs/data-models.md` 11.5 节（固定文本） | — |
| `quit` / `exit` | 停止播放并退出 | 无输出 | — |
| 其他 | — | — | stderr `error: unknown command: <name>`，继续 |

- 播放中快照更新：播放中（会话持有 `PlaybackSession`）成功的 `batch`/`undo`/`redo` 在本次命令输出之后执行 `updateSnapshot(buildRenderSnapshot(editor.project()))` 并 `collectRetired()`：成功时**额外输出一行** `snapshot: updated`；失败时 stderr `error: snapshot: <message>`，会话继续、旧快照继续。未播放时不输出 `snapshot:` 行。
- 编辑只改内存中的 `Editor`，不自动写盘；undo/redo 不自动写盘；`save` 显式写盘。测试断言见 `docs/data-models.md` 11.5 的“脚本 → 期望输出”对照。

验收（`runSession` + `std::istringstream` 脚本驱动，不打开真实设备）：
- 脚本 `status` → `batch valid.json`（`baseVersion: 0`）→ `status` → `undo` → `status` → `redo` → `status` → `save out.json` → `quit`：按 `docs/data-models.md` 11.5 的“脚本 → 期望输出对照”（9 条命令、12 行 stdout）逐行断言（四次 `status` 的 `version` 依次 0、1、2、3；`undoDepth`/`redoDepth` 依次 0/0、1/0、0/1、1/0）；`out.json` 内容与 `edit` 等价、退出码 0。
- `baseVersion` 不匹配的 `batch` 被拒（stderr `error:` 含 `does not match current version`），状态与版本不变。
- 未知命令/缺参数/非法命令文件：stderr `error:`、会话继续、后续命令仍执行、退出码 0。
- `notes`/`controls`/`automation`/`show` 与顶层命令输出一致；未知 ID 报错。
- 引号包裹的路径（含空格的临时目录）可用；空行被忽略。
- `help` 输出与 11.5 的固定文本一致。
- 播放中（用返回 `FakeDevice` 的工厂）`batch` 成功后输出 `snapshot: updated`；未播放时不输出。

### FR-5 CLI `session` 播放命令（`play`/`stop`/`loop`/`metronome`）

- 会话用 `AudioDeviceFactory` 创建设备（`run` 传 `createDefaultAudioDevice`；测试传返回 `FakeDevice` 的工厂）。`play` 时：
  - 若会话已持有 `PlaybackSession` 且设备已 `start`（会话层标记 `active`，不用 `PlaybackSession::playing()`——它要等下一次 `render` 才为 true）：且**未** `finished()` → stderr `error: already playing`，状态不变；已经 `finished()` → 先停掉旧会话（不输出 `stopped`），不走 `already playing`，只输出 `playing:` 行。
  - 否则：`device = factory()` → `info = device->info()` → `snapshot = buildRenderSnapshot(editor.project())` → `RenderConfig{info.sampleRate, info.bufferFrames}`（`blockSize` 取启动前请求值 `info.bufferFrames`，同 v0.4 FR-8）→ 构造 `PlaybackSession(std::move(snapshot), config)` → 应用会话当前 `loop`（若有，`setLoop`）与 `metronome` 状态（`setMetronomeEnabled`）→ `device->start(&PlaybackSession::renderCallback, &session)` → `session.play()`（顺序同 v0.4 FR-8：先 `start` 后 `play`）；成功输出 `playing: frames=<totalFrames> sampleRate=<info.sampleRate>` 并置 `active`。
  - 设备不可用/格式不满足/快照失败/工厂返回空指针 → stderr `error: <message>`，会话保持 `active == false`（不进入播放状态）；失败路径若设备已创建，先 `device->stop()` 再销毁。
  - 已播完（`active` 且 `PlaybackSession::finished()`）时再次 `play`：同样先 `stop` 掉旧的（`device->stop()`、销毁会话与设备，不输出 `stopped`）再按上面的流程从头 `play`，不报 `already playing`（只输出 `playing:` 行）。
- `stop`：`active` 时 → `device->stop()` 后销毁 `PlaybackSession` 与设备 → 输出 `stopped`、`active = false`；否则输出 `not playing`（输出到 out）。`loop`/`metronome` 配置保留到下次 `play`。
- `loop <startTick> <endTick>`：`argument` 必须恰好由两个整数片段组成（按空格/制表符切分且片段数为 2；每段只允许十进制数字，可带一个前导 `+`；不允许负号、十六进制、小数点、多余字符）；会话层先校验 `startTick >= 0`、`endTick > startTick`、`endTick <= 0x0FFFFFFF`（`core::kMaxTick`；`endTick` 超上限直接拒绝，不依赖 `PlaybackSession::setLoop` 的夹取）；校验通过后作为会话的循环配置保存；播放中同时调用 `playback.setLoop(start, end)`（返回 false → stderr `error: invalid loop region`，保持原配置）；成功输出 `loop: on <start>..<end>`。`loop off`：清除配置（播放中调用 `clearLoop`）并输出 `loop: off`。`loop`（无参数）：输出 `loop: on <start>..<end>` 或 `loop: off`。参数非法/解析失败：stderr `error: invalid loop region`。
- `metronome on` / `metronome off`：设置会话的节拍器开关；播放中同时调用 `playback.setMetronomeEnabled`；输出 `metronome: on` / `metronome: off`。`metronome`（无参数）：输出 `metronome: on` 或 `metronome: off`。其他参数：stderr `error: metronome requires on or off`。
- `quit`/`exit`/EOF：先 `stop` 音频设备再销毁会话并以退出码 0 结束（不输出 `stopped`）。
- 播放中 `batch`/`undo`/`redo` 的快照更新见 FR-4。
- 循环/节拍器是会话状态，不写入 `Project`、不进入 undo。

验收：
- `runSession` + `FakeDevice` 工厂（`tests/platform/fake_audio_device.hpp`）：工厂每次返回新 `FakeDevice(AudioDeviceInfo{48000, 2, 1056})` 并保留裸指针供测试 `pump()`（默认构造 `bufferFrames == 0` 会让 `blockSize == 0` 抛错，必须显式配置）。`play` 成功 → `playing: frames=<n> sampleRate=<sr>`、`status` 第二行由 `playback: inactive` 变 `playback: active position=0/<total> frames`、`stop` → `stopped`、再 `stop` → `not playing`；`play` 两次（未 pump）→ 第二次 `error: already playing`。
- `FakeDevice` 的 `pump()` 驱动到 `finished`（loop off；14400 帧工程、`bufferFrames=1056` 时第 14 次 `pump()` 后 `finished()` 为 true；`pump()` 要求设备 `running()` 且 `1 <= frames <= info.bufferFrames`）：`status` 第二行含 `finished`，再 `play` 成功（先停旧会话、新工厂实例，不报 `already playing`）。
- 不依赖设备：`loop 0 1920` → `loop: on 0..1920`；`status` 第二行 `playback: inactive loop=on 0..1920 metronome=off`；`loop off` → `loop: off`；`loop` → `loop: off`；`loop x y`、`loop 10 10`、`loop 0 9999999999`、`loop -1 10`、`loop 0 10 20` → `error: invalid loop region`；`metronome on` / `metronome` / `metronome off` 输出与 `status` 一致。`status` 的 `loop=`/`metronome=` 在 `active` 时取自 `PlaybackSession` 的 getter（`loopEnabled()`/`loopStartTick()`/`loopEndTick()`/`metronomeEnabled()`），`inactive` 时取自会话层配置；因此 `stop` 后 `status` 仍显示保留的配置，再 `play` 后 `status` 显示 `PlaybackSession` 上重新应用后的值（`loop=on 0..1920`、`metronome=on`）；并可用 `FakeDevice` `pump` 验证：开启 loop 后 `pump` 超过 `totalFrames` 仍不出现 `finished`。
- 播放中 `batch` 成功输出 `snapshot: updated`。
- 设备工厂抛错（模拟 Linux 无后端）：`play` → stderr `error: <message>`、`status` 仍为 `playback: inactive`、会话继续。
- 真实音频设备上的听感（播放中快照切换、循环、节拍器）：Windows 开发机手工运行 `session` 验证（不写自动化测试）。

### FR-6 gateway 预留（文档）

- `docs/decisions/0004-command-query-surface-decisions.md` 决策 6：gateway 是未来模块（不建目录、不写代码），职责是外部请求（CLI、后续 MCP/IPC/UI 适配）→ 校验 → `Editor::executeBatch` / `core::query` 的统一入口；协议层（JSON schema 1 命令文件、`daw.query` 查询文件）与 core 解耦；后续实现时只新增适配器，不改 core 命令/查询语义。
- `docs/roadmap.md` 阶段 3 行的“gateway 预留”据此解释。

验收：
- ADR-0004 存在并记录决策 1..6 与被否方案；`docs/roadmap.md` 阶段 3 更新；`docs/backlog.md` v0.5.0 表列出 Q-1..Q-4；`CLAUDE.md` 当前状态追加 v0.5.0 设计条目；`README.md` 文档列表加 ADR-0004 链接。

## 非功能需求

- NFR-1 确定性：同一查询文件、同一工程，`QueryJson::run` 输出文本逐字节一致；CLI 输出行稳定可断言。
- NFR-2 跨平台：Linux CI 与 Windows 开发机均通过；`session` 的 `play` 在 Linux 走设备不可用分支。
- NFR-3 测试：每条 FR 验收有自动化测试；`session` 用 `runSession(Editor&, istream&, ostream&, ostream&, AudioDeviceFactory)` + `std::istringstream` 脚本与 `FakeDevice` 工厂测试，不打开真实设备；新测试追加到 `tests/cli_test.cpp` 或新建测试文件并在 `tests/CMakeLists.txt` 显式登记的源列表里加入；独立黑盒验收套件不更新（阶段 3 不扩展验收套件，v0.3.0 的 2288 检查仍通过）。
- NFR-4 依赖：不新增第三方依赖。
- NFR-5 兼容性：命令 JSON schema 1、`daw.project` v2、既有 CLI 命令的输出格式与退出码不变（唯一例外：`printUsage` 增加 `query`/`automation`/`session` 三行）；既有测试断言不变。
- NFR-6 错误处理：非法查询文件、未知 op、未知 ID、设备不可用明确报错；失败不产生半成品文件；`session` 内命令错误不终止会话。

## 约束与假设

- 查询请求文件是独立格式（`daw.query` schema 1），不并入命令文件；命令文件仍是 `schema 1` + `baseVersion` + `commands` 的既有格式。
- `session` 的播放语义与 v0.4 的 `PlaybackSession` 一致：块边界生效、不追音、无交叉淡化；`loop`/`metronome` 保留在会话层并随 `play` 重新应用。
- `session` 的 undo 历史只在内存，进程结束即丢失。
- `gateway/` 目录与代码留到后续版本；本版本只在 ADR 与路线图定义边界。
- 本节需求不修改 v0.2.0/v0.3.0/v0.4.0 已冻结的内容。


---

# 需求文档：MIDI 语义补全（v0.6.0）

- 状态：已实现并发布（v0.6.0，2026-12-27）；设计已确认（2026-12-26 冻结）
- 日期：2026-12-26
- 设计依据：`docs/decisions/0005-midi-semantics-decisions.md`、`docs/data-models.md` 第 12 节。

本节术语：CC（Control Change，控制器变化，通道级 7 位编号 + 7 位值的 MIDI 消息）、CC7（channel volume，通道音量）、CC11（expression，表情）、CC64（sustain pedal，延音踏板）、Pitch Bend（弯音，14 位值 0..16383，中心 8192）、sustain（延音，踏板按下时 NoteOff 不立即释放声音）、channel gain（通道增益，CC7 与 CC11 的乘数）、bend ratio（弯音比率，由 Pitch Bend 值换算出的频率乘数）、channel gain smoothing（通道增益平滑，一阶低通向目标收敛，时间常数 5 毫秒）、panic（CC120 All Sound Off / CC123 All Notes Off，紧急停音）、locate（定位，把渲染位置跳到指定帧）、快照切换（snapshot switch，播放中换 RenderSnapshot）、通道隔离（同一个通道的控制事件不影响其他通道）、稳定排序（stable sort，相等元素保持原相对顺序的排序）。

## 目标

让引擎在离线渲染与实时播放中按 MIDI 语义消费四类有公认含义的通道级控制事件：CC7/CC11（通道增益）、CC64（延音踏板）、Pitch Bend（弯音），并补齐 `buildRenderSnapshot` 对它们的展开、`Renderer` 的通道状态机与总帧数规则、`locate`/快照切换的状态恢复、以及各通道状态互不干扰的测试。Program Change / Pressure / SysEx 不在本版本的声音语义范围内（见非目标）。

## 范围

### 做（v0.6.0）

- `engine`：`buildRenderSnapshot` 展开满足 12.1 条件（进入播放窗口的 CC7/CC11/CC64 与 Pitch Bend）为 `RenderEvent`（`RenderEventKind::ControlChange`/`PitchBend`，`controller`/`value` 按 9.2 表的字段填写）；事件排序改为**稳定排序**；`endTick` 口径改为含展开的控制事件；控制事件的 `tick`/`channel`/`value` 校验（`std::invalid_argument`）；其余控制事件仍不进入 `events`。
- `engine`：`Renderer` 增加每通道状态（`pedalDown`、`bendRatio`、`volume`、`expression`、`channelGainTarget`、`channelGain`）与消费逻辑：
  - CC7 与 CC11：`volume`/`expression` 目标 = `value / 127.0`（浮点），通道增益 = `volume × expression`，5 毫秒一阶平滑（`gainSmoothing = 1 − exp(−1 / (0.005 × sampleRate))`，每采样点 `channelGain += gainSmoothing × (target − channelGain)`）；voice 混音时乘通道增益。
  - CC64：`value >= 64` 为按下；NoteOff 时踏板按下则 voice 标记 `sustained` 不进入释放；踏板抬起时释放该通道所有 `sustained` voice；踏板一直未抬起时由 `prepare` 在 `scheduled_` 末尾追加合成的 CC64=0（`sample = 工程最后一个 NoteOff 的 sample`，不入快照）兜底。
  - Pitch Bend：`bendRatio = 2^(((value − 8192) / 8192) × 2 / 12)`（中心 8192 → 1.0，范围约 ±2 半音；分母 8192），立即生效；每采样点 `phase += phaseIncrement × bendRatio[voice.channel]`。
  - 同一 sample 内的事件顺序：按 `scheduled_` 顺序（= 快照 `events` 顺序）= `tick` 升序，同 `tick` 按 `kind` 数值顺序 `ControlChange` → `PitchBend` → `NoteOff` → `NoteOn`；同 `tick` 同 `kind` 保持插入顺序；不同 `tick` 的事件被取整折叠到同一 sample 时按 `tick` 先后处理（不按 `kind` 重排）。同一 sample 的多条 `ControlChange` 按 `scheduled_` 顺序逐条处理（不合并）。
  - 总帧数：按 `docs/data-models.md` 12.4 的 `hasRelease[t]`/`lastRelease[t]` 规则（显式布尔量，不用 0 哨兵）；无 CC64 时与 v0.3.0 相同。
  - `Renderer::Impl::ScheduledEvent` 新增 `controller`/`value` 字段；`prepare` 把 `ControlChange`/`PitchBend` 也放入 `scheduled_`，并对进入 `scheduled_` 的所有事件校验 `trackIndex`、`channel`、`controller`、`value`（非法抛 `std::invalid_argument`，防止手工构造的 `RenderSnapshot` 越界）。
  - `locate(frame)` 与快照切换：按定位点之前（**严格小于** `frame`）的控制事件恢复每通道状态（`channelGain` 直接置为目标值，不做平滑历史重建）；仍清空 voice、不追音。
  - 离线渲染、实时播放（`PlaybackSession`/`ClickTrack`）自动获得上述语义；`renderBlock` 仍不分配/不加锁/不 IO/不抛异常。
- 测试：`tests/engine/render_snapshot_control_test.cpp` 与 `tests/engine/renderer_control_test.cpp`（加入 `tests/CMakeLists.txt` 的 `daw_tests` 源列表）：覆盖 FR-1..FR-6 全部验收条目。
- 文档：`docs/data-models.md` 9.2/9.3/9.5/9.7 的 v0.6.0 修订与第 12 节（本节实现时按 12.0 的清单同步改写 9.x 原文）。

### 不做（v0.6.0 非目标）

- **Program Change 不改变声音**（不换 preset）；**Channel Pressure / Poly Pressure 不消费**；**SysEx 不进入模型**（仍按 v0.1.0 规则跳过并计数；需要无损 SysEx 往返时再做模型升级）。
- CC1、CC10、CC66/CC67、CC71/CC74、CC0/CC32 等其他控制器不消费（模型仍存储；`buildRenderSnapshot` 只展开本版本四类）。
- **panic 控制器（CC120、CC123、CC121）不消费**（走带 `locate`/`stop` 已清 voice，本版本不追加）。
- 不改 `Project`/`ControlEvent` 模型、工程 JSON v2、命令 JSON、命令集与 CLI；不改合成器参数（不加 LFO/滤波包络/亮度）；不做 MPE / MIDI 2.0；不做持久化 undo、音频 clip、效果/插件、Android 后端。

## 功能需求

### FR-1 快照展开控制事件

- `buildRenderSnapshot` 在现有音符展开之外，展开每个 clip 内 `controlEvents` 中的下列事件（仅这些）：
  - `ControlEventType::ControlChange` 且 `number ∈ {7, 11, 64}`；
  - `ControlEventType::PitchBend`。
- 其余控制事件（其他 CC、ProgramChange、PolyPressure、ChannelPressure）仍不进入 `events`（v0.3.0 的规则不变），也不校验它们。
- 校验（对上述四类事件，在窗口判断之前执行；与 `core::validateProject` 的控制事件规则一致；非法抛 `std::invalid_argument`，消息形如 `render snapshot: control event ...`）：`ControlEvent.tick < 0` 或 `clip.startTick + tick > core::kMaxTick`（`0x0FFFFFFF`）；`channel` 不在 0..15；CC `value` 不在 0..127；`pitch_bend` `value` 不在 0..16383。
- 绝对 tick = `Clip.startTick + ControlEvent.tick`；只展开绝对 tick 在播放窗口 `[Clip.startTick, Clip.startTick + Clip.lengthTicks)` 内的事件（`absoluteTick >= windowEnd` 跳过）。
- 每个展开的事件写一个 `RenderEvent`（按 9.2 表）：`tick` = 绝对 tick；`kind` = `ControlChange` 或 `PitchBend`；`trackIndex` = 所属轨道下标；`channel` = `ControlEvent.channel`；CC 事件 `controller` = `number`、`value` = `value`；PitchBend 事件 `controller` = 0、`value` = `value`；`pitch`/`velocity`/`noteInstance` 为 0。
- 排序：`tick` 升序 → `kind` 数值升序（`ControlChange` 0 → `PitchBend` 1 → `NoteOff` 2 → `NoteOn` 3）→ `noteInstance` 升序；**`buildRenderSnapshot` 的事件排序从 `std::sort` 改为 `std::stable_sort`**，同 tick 同 kind 同 `noteInstance`（控制事件都是 0）保持插入顺序：插入顺序 = `tracks` 数组顺序 → 每轨 `clips` 规范顺序（8.2）→ clip 内先音符（8.2 规范顺序）后控制事件（8.2 规范顺序 `tick` → 类型顺序 → `channel` → `number` → `value` → `program`）。因此同 tick 同 kind 的跨 clip 顺序由 `tracks` → `clips` 的遍历顺序决定，同一 clip 内同 tick 同 kind 的控制事件保持其规范顺序。
- `endTick` = 所有进入 `events` 的事件（含展开的控制事件）的最大绝对 tick；`events` 为空时为 0。`endTick` 的唯一消费点是 `ClickTrack::prepare`（10.5：拍点范围与数量上限 `kMaxClicks`）；它不影响 `totalFrames`（由 FR-5/12.4 的 NoteOff/释放规则决定）与循环终点（由用户 `loopEndTick` 经 `frameForTick` 得到、只按 `totalFrames` 截断）。因此 `endTick` 扩大（含控制事件）只可能使节拍器拍点变多（极端情况拍点数超过 `kMaxClicks` 时 `ClickTrack::prepare` 抛错）；不含控制事件的工程 `endTick` 不变。

验收：
- 只含 CC7/CC11/CC64/PitchBend 的工程：`events` 数量与 tick/kind/controller/value/channel 精确断言。
- 其他控制事件（CC1、ProgramChange、PolyPressure、ChannelPressure）被忽略（不产生事件）。
- 控制事件在 clip 窗口外（绝对 tick 在 `startTick + lengthTicks` 及之后）被丢弃；窗口内保留。
- 非法值（`channel` 越界、CC `value > 127`、PitchBend `value > 16383`、`tick < 0`、绝对 tick 超 `kMaxTick`）在 `buildRenderSnapshot` 抛 `std::invalid_argument`。
- 同 tick 顺序：`ControlChange` 在 `PitchBend` 前、`PitchBend` 在 `NoteOff` 前、`NoteOff` 在 `NoteOn` 前；同 tick 两条 `ControlChange`（如 CC7=64 后 CC7=0）保持插入顺序（`events[0]` 为 64、`events[1]` 为 0）。
- `endTick` 含展开的控制事件；不含控制事件的工程 `endTick` 与 v0.5.0 相同；含控制事件工程的 `ClickTrack` 拍点范围随 `endTick` 变化（如工程有 tick 1920 的控制事件而音符最晚到 960，则 `endTick` 变为 1920）；无控制事件工程渲染输出与 v0.5.0 逐字节一致。
- 既有快照测试 `render_snapshot_test.cpp` 的两条用例按新语义更新：`renderSnapshotControlEventsAreExcluded`（clip 内有窗口内控制事件）改为断言 CC7/CC11/CC64/PitchBend 展开、其余控制事件仍排除；`renderSnapshotOnlyControlEventsYieldsNoEvents` 的唯一 CC7 在窗口外（clip `lengthTicks 960`、事件相对 tick 1060）→ 改为断言窗口外控制事件仍被丢弃（仍是 0 个 events）。其余既有测试全部保持通过。

### FR-2 `Renderer` 消费 CC7/CC11（通道增益）

- 每通道 `volume`（CC7）与 `expression`（CC11）初值 1.0；事件到来时目标 = `static_cast<double>(value) / 127.0`（浮点除法，不要整数除法）；`channelGainTarget[ch] = volume[ch] × expression[ch]`。
- 通道增益 `channelGain[ch]` 初值 1.0，每采样点（事件处理之后、计算 voice 输出之前）`channelGain[ch] += gainSmoothing × (channelGainTarget[ch] − channelGain[ch])`，其中 `gainSmoothing = 1.0 − exp(−1.0 / (0.005 × sampleRate))`；事件所在 sample 的平滑步使用新目标。
- 混音：`voiceSample × trackLeft × channelGain[voice.channel]`（右声道同）；`audible == false` 轨道仍归零。
- CC7/CC11 不改变 `totalFrames`、不改变事件时序、不改变其他通道状态。
- `locate(frame)`：从定位点之前（**严格小于** `frame`）的该通道最后 CC7/CC11 目标恢复 `volume`/`expression`/`channelGainTarget`，并把 `channelGain` 直接置为 `channelGainTarget`（不重建平滑历史）；`sample == frame` 的事件留给下一次 `renderBlock` 处理。

验收：
- 无 CC7/CC11 时输出与 v0.5.0 现有渲染逐样本一致（回归；`channelGain` 恒 1.0，乘 1.0 精确不变）。
- CC7=64 使该通道 voice 的振幅平滑收敛到 `64/127`；CC7=0 收敛到 0；CC7=127 回到原值。
- CC11 与 CC7 相乘：CC7=127、CC11=64 → `64/127`；两者都 0 → 0。
- 通道隔离：通道 0 的 CC7 不影响通道 1 的 voice。
- 平滑：一次 CC7 跳变后逐样本按 `gainSmoothing` 一阶收敛（可断言事件 sample 处的第一步变化量 `= gainSmoothing × (target − 1.0)` 与若干步后的值，容差按公式）。
- `locate` 到某 sample 之后：通道增益直接是该点之前最后目标，不出现从 1.0 平滑的过渡；`locate` 到恰好是 CC7 事件所在的 sample：该事件尚未恢复进状态（状态是它之前的最后一个值）。
- 快照切换后 `locate` 恢复新快照的通道增益。

### FR-3 `Renderer` 消费 CC64（延音踏板）

- 每通道踏板状态 `pedalDown[ch]`（初值 false）；CC64 `value >= 64` → 按下，否则抬起。
- `NoteOff` 处理时：若该 voice 的通道踏板按下 → voice 标记 `sustained = true`，不进入释放（保持发声、包络按 age 继续）；否则按 9.5 现有规则进入释放。
- CC64 抬起（`value < 64` 且此前 `pedalDown[ch] == true`）时：该通道所有 `active && !releasing && sustained` 的 voice 进入释放（`releaseStart = envelopeForAge(voice)`、`releaseAge = 0`、`releasing = true`、`sustained = false`）；其他通道不受影响；非 sustained voice 不受影响。
- 踏板一直未抬起：`prepare` 在 `scheduled_` 末尾为每个「结束时 `pedalDown[ch]` 仍为 true 且存在 `held[t][ch]`」的通道追加一条合成 `ControlChange(controller 64, value 0, channel ch, trackIndex 0)`，`sample = 工程最后一个 NoteOff 的 sample`（无 NoteOff 时为 0），再 `stable_sort`；合成事件不进快照。因此渲染时从该 sample 起按「CC64 抬起 → 释放 sustained voice」走正常释放，与总帧数规则一致。
- 延音只影响被延音的 voice 的释放时刻，不改变其 `pitch`/`velocity`/包络形状。
- `locate(frame)`：从定位点之前（**严格小于** `frame`）的 CC64 事件恢复 `pedalDown`（点表包含兜底合成事件）；仍清空 voice、不追音。

验收：
- 踏板按下后 NoteOff 不释放（voice 继续发声；输出非零）；踏板抬起后按 release 规则释放。
- 通道隔离：通道 0 的踏板按下延音通道 0 的 NoteOff，通道 1 的 NoteOff 照常释放。
- 踏板一直未抬起：在工程最后一个 NoteOff 的 sample 起按 release 样本数收尾（总帧数 = 该 sample + `releaseSamples`），且从该 sample 起进入释放（不是被硬截断）。
- 同一通道多个音：踏板按下时多个 NoteOff 都被延音，抬起时全部释放。
- `locate` 到踏板按下之后、抬起之前的某帧：踏板状态恢复为按下（后续 NoteOff 仍被延音）；`locate` 到恰好是 CC64 事件的 sample：该事件尚未恢复进状态。
- 非延音的 NoteOff（踏板未按下）行为与 v0.3.0 一致（回归）。
- 同一 tick 的 CC64 抬起 + NoteOff：先处理 CC64（`pedalDown` 变 false）再处理 NoteOff → NoteOff 不被延音。

### FR-4 `Renderer` 消费 Pitch Bend

- 每通道弯音比率 `bendRatio[ch]`（初值 1.0）；Pitch Bend 事件：`ratio = std::exp2(((static_cast<double>(value) − 8192.0) / 8192.0) × 2.0 / 12.0)`（中心 8192 → 1.0；`value = 16383` → `2^(((16383 − 8192) / 8192) × 2 / 12) ≈ 1.1224462`，`value = 0` → `2^(−2/12) = 0.8908987…`；分母是 8192）；立即生效（不平滑）。
- 所有正在发声与后续新起的该通道 voice 每采样点 `phase += phaseIncrement × bendRatio[voice.channel]`；其他通道不受影响。
- Pitch Bend 不改变 `totalFrames`、不改变包络/释放、不改变振幅。
- `locate(frame)`：从定位点之前（**严格小于** `frame`）的该通道最后 Pitch Bend 恢复 `bendRatio`；快照切换复用同一恢复逻辑。

验收：
- 中心值 8192 → 比率 1.0（输出与无 Pitch Bend 一致）。
- 上下弯按公式：`value 16383` → `std::exp2(((16383.0 − 8192.0) / 8192.0) × 2.0 / 12.0)`；`value 0` → `std::exp2(−2.0 / 12.0)`；容差 1e-12（用 `std::exp2` 计算期望值，不要写成 `2^(2/12)`）。
- 正在发声的 voice 立即使用新比率（事件所在 sample 之后逐样本相位变化）；新起 voice 也使用当前比率。
- 通道隔离：通道 0 的弯音不影响通道 1。
- `locate` 到弯音事件之后：比率恢复为该值；快照切换后恢复。

### FR-5 总帧数与事件顺序

- 总帧数规则（按 `docs/data-models.md` 12.4，规则一致，细节以 12.4 为准）：`prepare` 在 `scheduled_`（含 12.3 兜底合成事件）构建完后遍历：每轨 `hasRelease[t]` 初值 false、`lastRelease[t]` 初值 0；每通道 `pedalDown[ch]` 初值 false；每轨每通道 `held[t][ch]` 初值 false。按 `scheduled_` 顺序（`sample` 升序；同 `sample` 保持快照 `events` 顺序 = `tick` 升序，同 `tick` 按 `kind` 数值顺序、同 `tick` 同 `kind` 按插入顺序）：
  - CC64：`down = value >= 64`；若 `!down && pedalDown[ch]`：对所有轨道 `t`，若 `held[t][ch]` → `lastRelease[t] = max(lastRelease[t], sample)`、`hasRelease[t] = true`、`held[t][ch] = false`；然后 `pedalDown[ch] = down`。
  - `NoteOff`（轨道 `t`、通道 `ch`）：若 `pedalDown[ch]` → `held[t][ch] = true`（保守上界，不要求匹配到 voice）；否则 `lastRelease[t] = max(lastRelease[t], sample)`、`hasRelease[t] = true`。
  - `totalFrames = max over t with hasRelease[t] of (lastRelease[t] + trackParams[t].releaseSamples)`；无任何 NoteOff 且无 held → 0。**`hasRelease[t]` 是显式布尔量，不用 `lastRelease[t] == 0` 做哨兵**（避免 NoteOff 恰在 sample 0 时被误判）。
- 事件处理顺序（同一 sample）：按 `scheduled_` 顺序（= 快照 `events` 顺序）= `tick` 升序，同 `tick` 按 `RenderEventKind` 数值顺序 `ControlChange`（0）→ `PitchBend`（1）→ `NoteOff`（2）→ `NoteOn`（3）；同一 sample 的多条 `ControlChange` 逐条处理（不合并）；`scheduled_` 的稳定排序以 `sample` 为唯一键（不同 `tick` 折叠到同一 sample 时按 `tick` 先后，不按 `kind` 重排）。
- CC64 抬起与**同 tick** 的 NoteOff：先处理 CC64（抬起）再处理 NoteOff → 该 NoteOff 不被这次抬起之前的按下所延音。不同 tick 但被取整到同一 sample 时按 `tick` 先后：CC64 的 tick 较晚则 NoteOff 先处理（此时 `pedalDown` 仍是按下，NoteOff 被延音）。

验收：
- 同 tick 的 CC64 抬起 + NoteOff：NoteOff 不被延音；同 tick 的 CC64 按下 + NoteOff：NoteOff 被延音；不同 tick 折叠到同一 sample（`NoteOff` tick 早于 `NoteOff` 之后的 CC64 抬起 tick）时 NoteOff 被延音。
- 不同 tick 折叠到同一 sample（例如 `tempoMap = [{tick 0, microsecondsPerQuarter 4000}]`、48000 采样率：1 tick = 0.2 sample，tick 960 与 961 经 `framesForTick` 取整都落到 sample 192）：按 tick 先后处理（不按 kind 重排）；a) CC64 抬起 tick 晚于 NoteOff tick → NoteOff 先处理（此时踏板仍按下）被延音，`totalFrames` 按该 NoteOff 的延音结算；b) CC64 按下 tick 晚于 NoteOff tick → NoteOff 先处理（此时踏板尚未按下）立即释放，随后才按下踏板。
- 总帧数：延音使 `totalFrames` 变大（= CC64 抬起 sample + `releaseSamples`，或工程最后 NoteOff sample + `releaseSamples`，取大者）；无 CC64 时与 v0.3.0 相同（回归）。
- `NoteOff` 恰在 sample 0 的轨道（手写 `RenderSnapshot`）：`totalFrames = releaseSamples`（`hasRelease` 规则，不被 0 哨兵吞掉）。
- block size 32/64/512 下带四类控制事件的工程输出逐样本一致；同一输入两次渲染逐字节一致。
- 同 sample 多条 CC64 逐条处理（用同 tick 三条 CC64=127 → 0 → 127 的手工构造 `RenderSnapshot`——按 8.2 规范顺序同 tick 同 kind 的控制事件按 `value` 升序是 0 在前，故需要手写快照或直接改 `events` 顺序来构造此序列）：第一条 127 置 `pedalDown=true`；第二条 0 此时 `pedalDown==true` → 把所有 `held[t][ch]` 结算为 `lastRelease[t] = sample`、`hasRelease[t] = true` 并清 `held`（合法结算）；第三条 127 再置 `pedalDown=true`；最终 `pedalDown=true`，若之后无 NoteOff 则 `totalFrames` 含该 sample 的结算值。断言这一顺序结果（不合并同 sample 事件）。

### FR-6 兼容性与回归

- 无控制事件工程：`buildRenderSnapshot`、`renderOffline` 结果与 v0.5.0 逐字节一致（现有 v0.3.0/v0.4.0/v0.5.0 全部测试通过）。
- `RenderSnapshot` 的公开结构与 `RenderEventKind` 数值顺序不变；`Renderer::Impl::ScheduledEvent`（内部）新增 `controller`/`value`；`Renderer::prepare` 把 `ControlChange`/`PitchBend` 放入 `scheduled_`，并对所有进入 `scheduled_` 的事件校验 `trackIndex < tracks.size()`、`channel` 0..15、`ControlChange` 的 `controller ∈ {7,11,64}` 与 `value` 0..127、`PitchBend` 的 `value` 0..16383；非法抛 `std::invalid_argument`。
- `PlaybackSession` 不需要新 API；其 `render`/`locate`/`updateSnapshot` 语义自动继承（`PlaybackSession` 既有测试保持通过）。
- `io`/`core`/`cli`/`platform` 不改（除文档）；`daw_cli render`/`play` 对**含控制事件的工程**输出按新语义变化（预期）；不含控制事件的工程输出不变（回归）。
- 确定性、block size 无关、实时路径无分配/加锁/IO/异常（CLAUDE.md 红线 3）全部继续满足。
- 既有测试中只有 `tests/engine/render_snapshot_test.cpp` 的两条用例随新语义更新：`renderSnapshotControlEventsAreExcluded`（窗口内控制事件）改为「四类展开、其余仍排除」；`renderSnapshotOnlyControlEventsYieldsNoEvents`（CC7 在 clip 窗口外）改为「窗口外控制事件仍被丢弃」；其余既有测试断言不改。

验收：
- `ctest --preset dev` 全绿；除上述两条外，既有全部测试断言未修改并通过。
- 新增 2 个测试文件全部通过（FR-1..FR-5 的验收条目逐条对应）。
- 独立黑盒验收套件（`tests/acceptance/acceptance_test.cpp`，2288 检查）不更新、仍全通过（阶段 4 不扩展验收套件，沿用 NFR-3）。套件中唯一带可展开控制事件且被 `render` 的夹具是 `kMigrationV1`：其 CC7（channel 2；v1 原始 tick 1200，迁移后相对 tick 240，Piano clip `startTick` 960 + 240 = 绝对 tick 1200 → sample 28800）展开后晚于同通道 Bass 音符的释放结束（NoteOff tick 960 → sample 24000 + 2400 = 26400），也晚于 Piano 的释放结束（45600），对 WAV 与 `totalFrames`（45600）无影响；其余渲染夹具的 `controlEvents` 为空。`tests/cli_test.cpp` 的 `cliRenderIsByteDeterministic` 用 `makeProject()`（含 CC7 number 7 value 100 于 tick 0，clip `[0, 480)`、音符到 tick 360）：v0.6.0 下该 CC7 被展开、只影响通道增益（帧数仍 11400、WAV 头不变），`render` 的确定性/摘要断言不变；`cliRenderWritesWavAndPrintsSummary` 用 `makeRenderExampleProject()`（无控制事件）不变。

## 非功能需求

- NFR-1 确定性：同输入同 `RenderConfig` 输出逐字节一致（通道状态按固定通道下标 0..15、voice 按池下标、轨道按 `trackIndex` 顺序处理）。
- NFR-2 跨平台：Windows MinGW 与 Linux CI 都通过；不新增依赖、不使用平台 API。
- NFR-3 测试：每条 FR 验收有自动化测试；独立黑盒验收套件不更新（阶段 4 不扩展，2288 检查保持通过）。
- NFR-4 依赖：不新增第三方依赖。
- NFR-5 性能：每通道状态为定长 16 项数组；`renderBlock` 每采样点额外开销与 `kMidiChannelCount` 成线性（16 次平滑步）；60 秒 8 轨 1000 音符工程离线渲染仍在 5 秒内（沿用 v0.3.0 预算）。
- NFR-6 错误处理：非法控制事件值在 `buildRenderSnapshot` 抛 `std::invalid_argument`；`Renderer::prepare` 对非法 `RenderSnapshot`（含手工构造）抛 `std::invalid_argument`。

## 约束与假设

- 控制事件是通道级（0..15），跨轨道共享状态：同一通道的轨道都受该通道的 CC7/CC11/CC64/Pitch Bend 影响；`muted` 轨道的控制事件仍影响同通道的 audible 轨道（与决策 2 一致）；轨道级 gain/pan 与通道增益相乘。
- 音符 channel 取 `Note.channel`（v2 模型中每条音符都带 channel，默认 0；`add_notes` 省略时取所属 Track 的 `channel`）。
- Pitch Bend 范围固定 ±2 半音（无 per-track/全局范围配置），分母 8192。
- 踏板不做半踏板（`value >= 64` 即按下）。
- 总帧数规则见 FR-5 / 12.4；无 CC64 时与 v0.3.0 相同。
- `locate` 的通道状态恢复用严格小于 `frame` 的点（与 10.3 事件游标口径一致）。
- 不改 `Project`/JSON/命令/CLI/合成器参数；Program Change/Pressure/SysEx 按非目标处理；panic 控制器不在本版本。
- CC7/CC11 平滑过渡期间的 `locate` 后重放与离线切片不逐样本一致（`locate` 直接置目标值）；这是有意的选择（12.8 设计点 3）。


---

# 需求文档：编辑增强（v0.7.0）

- 状态：已实现并发布（v0.7.0，2026-12-27）；设计已确认（2026-12-27 冻结）
- 日期：2026-12-27
- 设计依据：`docs/decisions/0006-editing-enhancement-decisions.md`、`docs/data-models.md` 第 13 节。

本节术语：量化（quantize，把音符起点取整到网格倍数的编辑操作）、网格（grid，量化取整的步长，单位为 tick，从工程 tick 0 对齐）、marker（时间线标记：带稳定 ID 与名称的单个绝对 tick 位置）、切分（split，在 clip 内的一个绝对 tick 把 clip 与其中的音符、控制事件分成两个 clip）、合并（merge，把同一条轨道上相邻的两个 clip 接成一个）、撤销栈上限（undo limit，`Editor` 最多保留多少步可撤销事务）、schema 版本（`daw.project` 顶层的 `version` 字段，v0.7.0 从 2 升为 3）。

## 目标

完成路线图阶段 5「编辑增强」的 v0.7.0 范围：把常用编辑操作补进统一命令接口（音符量化、clip 切分与合并）、补上时间线 marker 模型与命令/查询、让撤销栈上限可在运行时调整，并为此把 `daw.project` 升到 schema v3 与 v1/v2 自动迁移。clip 循环、轨道分组/总线推迟到后续阶段（见非目标与 ADR-0006 决策 1）。

## 范围

### 做（v0.7.0）

- `core`：`Marker { id, tick, name }` 模型与 `Project.markers`（规范顺序 `tick` 升序 → `id` 字典序）；`IdKind::Marker`（前缀 `m`）；`validateProject` 校验；`sortProject` 与 `markerLess`/`sortMarkers`。
- `core`：新命令 `quantize_notes`、`split_clip`、`merge_clips`、`add_marker`、`remove_marker`、`set_marker`（命令结构体、`apply` 重载、`EditCommand` 变体）；`CommandResult` 增加 `affectedMarkers` 字段。
- `core`：`query::listMarkers(project)`；`Editor::setUndoLimit(limit)`。
- `io`：`daw.project` version 3（顶层增加 `markers` 数组）；v1 → v3 与 v2 → v3 自动迁移；只写 v3；`LoadResult::migratedFromV1` 改为 `int sourceVersion`。
- `io`：命令 JSON 解析 6 个新 op（共 37 个）；`QueryJson::markers` 与 `daw.query` 新查询 op `list_markers`（共 9 个查询 op）。
- `cli`：迁移提示改为 `note: migrated project from version <源版本> to version 3`（v1 输入输出 `version 1 to version 3`，v2 输入输出 `version 2 to version 3`）；其余 CLI 输出与退出码不变——新命令经 `edit` 与 `session` 的 `batch` 自动可用，markers 经 `query` 的 `list_markers` 可查。
- 测试：新增/更新的测试见 FR-1..FR-6；独立黑盒验收套件更新到 v0.7.0（FR-6）。

### 不做（v0.7.0 非目标）

- **clip 循环**与 **clip 源引用/偏移**：与阶段 6 音频 clip 模型一起设计（ADR-0006 决策 1）。
- **轨道分组/总线**：与阶段 7 效果/插件（发送/返回、插入链）一起设计（ADR-0006 决策 1）。
- 吸附（snap）交互与编辑器 UI：本仓库没有 UI；量化的网格取整即编辑网格语义，不单独提供「吸附」命令。
- 音符时值量化、力度/音高/控制事件量化、按拍号或三连音的预设网格：网格只由 `gridTicks` 给出。
- marker region（起止范围）、marker 颜色/注释、SMF marker meta 导入导出、marker 进入 `RenderSnapshot` 或影响渲染/总帧数。
- `show` / `session status` / `get_project_summary` 输出加入 markers 计数（保持 v0.5 冻结的输出形状不变）；`session` 行协议与 `help` 文本不改（`undo limit` 会话命令本版本不提供，ADR-0006 决策 6 列为被否方案）。
- 不改 `engine`/`platform`；不改 `AutomationLane`/automation 模型；不改 v0.1.0–v0.6.0 的渲染、播放、MIDI 语义；不改既有 31 个命令的字段、校验与输出；不改 `Project` 中除 `markers` 外的字段。

## 功能需求

### FR-1 Marker 模型与 `daw.project` v3

- `Marker`（`core/include/daw/core/document.hpp`）：
  - `std::string id`：`m` 前缀 + 正整数（`IdKind::Marker = 'm'`），由 `Project.nextId` 全局分配，全工程唯一、不复用。
  - `core::Tick tick = 0`：绝对工程 tick，0..`kMaxTick`（`0x0FFFFFFF`）。
  - `std::string name`：非空字符串。
- `Project` 增加 `std::vector<Marker> markers`（放在 `keySignatures` 与 `tracks` 之间，与 JSON 顶层字段顺序一致；默认空）。
- 规范顺序：`markers` 按 `tick` 升序，同一 `tick` 按 `id` 字符串字典序升序（与 `clips` 的规则一致：`m10` 在 `m9` 之前）；同一 `tick` 允许多个 marker。提供 `markerLess(left, right)`、`sortMarkers(markers)`，`sortProject` 同时排序 `markers`。
- `validateProject` 校验（消息沿用 `Validator` 风格并带 ` at /markers/<i>/<field>`）：ID 格式为合法的 `m` 前缀 ID 且序号全局唯一（与其它对象共享序号空间，`nextId` 大于最大序号）、`tick` 在 0..`kMaxTick`、`name` 非空、数组规范顺序。对应消息：`invalid ID '<id>'`、`duplicate ID sequence in '<id>'`、`marker tick out of range`、`marker name must not be empty`、`markers must be sorted by tick then id`。
- `daw.project` version 3：
  - 顶层字段顺序固定：`format`、`version`、`ppq`、`nextId`、`tempoMap`、`timeSignatures`、`keySignatures`、`markers`、`tracks`。
  - marker 对象键序固定：`id`、`tick`、`name`，单行写作 `{ "id": "m5", "tick": 0, "name": "Intro" }`；空数组写作 `"markers": [\n  ],`（与 `keySignatures` 空数组的写法一致）。
  - 加载时 `markers` 可省略（等价空数组；与 `docs/data-models.md` 8.4 节 v2 的 `keySignatures` 规则相同：可省略或为空数组，存在时必须是数组）；存在时必须是数组、元素必须是对象，字段类型：`id` 字符串、`tick` 整数 tick（0..`kMaxTick`）、`name` 字符串；未知字段忽略（与 v2 一致）。
- 迁移与读写：
  - `version == 1`：按 `docs/data-models.md` 8.5 的 v1→v2 三条规则迁移（每条 Track 生成一个 Clip；ID 分配顺序 `t` → `c` → 规范序 `n` → 规范序 `e`；补默认混音/instrument/automation 字段）后 `markers` 为空；
  - `version == 2`：按 8.4 的 v2 规则严格解析（`nextId` 必填、`keySignatures` 可省略或为空数组、未知字段忽略；v2 文档中若带 `markers` 字段按未知字段规则丢弃），`markers` 为空；
  - `version == 3`：按 8.4 规则加 `markers` 解析并 `validateProject`；
  - 其他版本（0、4 等）报错 `unsupported version N`；
  - 只写 v3（`ProjectJson::kVersion = 3`）。
- `LoadResult`：`bool migratedFromV1` 改为 `int sourceVersion`，取值是读入文档的 `version`（1、2 或 3）；未迁移时为当前版本 `3`（默认值：`LoadResult` 定义在 `ProjectJson` 之前，不能直接写 `= ProjectJson::kVersion`；实现可把 `ProjectJson` 声明前置，或在命名空间作用域加 `inline constexpr int kProjectVersion = 3` 并让 `ProjectJson::kVersion = kProjectVersion`，`sourceVersion` 默认取该常量）。`sourceVersion` 不进入 JSON。
- CLI：`loadProject`（所有读工程的命令共用）在 `sourceVersion < ProjectJson::kVersion` 时向 stderr 输出一行 `note: migrated project from version <sourceVersion> to version 3`（v1 输入：`note: migrated project from version 1 to version 3`；v2 输入：`note: migrated project from version 2 to version 3`）；不迁移时不输出。

验收：
- 含 0 条、2 条（不同 tick）、2 条（同 tick，ID 字典序）marker 的 Project 往返：`serialize` → `read` 逐字段相等，再次 `serialize` 文本相同；文本含 `"version": 3,`、顶层字段顺序为 `keySignatures` → `markers` → `tracks`、marker 键序为 `id` → `tick` → `name`。
- v3 拒绝：`markers` 非数组、元素非对象、`tick` 为负或超过 `kMaxTick`、`tick` 非整数、`name` 非字符串或为空、`id` 为空字符串（`ID must not be empty`）或格式非法（`invalid ID '<id>'`）、ID 序号重复、数组未按规范顺序；`markers` 省略、未知字段、未知 marker 字段被接受。
- v2 输入（含 `nextId`、`tracks`、无 `markers`）加载成功：`sourceVersion == 2`、`markers` 为空，`serialize` 输出 `"version": 3` 与空的 `markers` 数组；v2 文档带 `markers` 数组（含合法 marker）时加载成功、`markers` 被丢弃为空、`sourceVersion == 2`。
- v1 输入加载成功：`sourceVersion == 1`，`serialize` 输出 v3 文本；ID 分配顺序与 8.5 相同（迁移不分配 marker ID，`nextId` 不变）。
- `version` 为 0、4、非整数、缺失报错（`unsupported version 0`、`unsupported version 4` 等）。
- CLI：v1 工程经 `show`/`edit`/`query` 等输出 `note: migrated project from version 1 to version 3`；v2 工程输出 `note: migrated project from version 2 to version 3`；保存后的 v3 文件再读不再输出提示。

### FR-2 Marker 命令与查询

- 新命令（C++ 结构体与命令 JSON `args` 字段同名）：

| `op` | `args` | 新建 ID | 失败条件（除字段缺失/类型错外，抛 `CommandError`） |
|---|---|---|---|
| `add_marker` | `{tick, name}` | Marker（`m`） | tick 不在 0..0x0FFFFFFF（`tick out of range 0..0x0FFFFFFF`）；name 为空（`name must not be empty`） |
| `remove_marker` | `{markerId}` | — | markerId 不存在（`marker '<id>' does not exist`） |
| `set_marker` | `{markerId, tick?, name?}`（给出要改的字段，未给字段不变；两个都省略时成功且内容不变） | — | markerId 不存在（`marker '<id>' does not exist`）；tick 越界（`tick out of range 0..0x0FFFFFFF`）；name 为空（`name must not be empty`） |

- 三个命令各使 `CommandResult.affectedMarkers` 加 1（批量内累加；`set_marker` 两个字段都省略时也计 1）；`add_marker` 的新 ID 追加到 `createdIds`（按命令顺序）；每次成功后 `markers` 按规范顺序排序（`set_marker` 无字段时为幂等排序）；失败不改变状态（沿用 `Editor` 事务回滚）。
- 命令 JSON：`isKnownOp` 增加 6 个 op（本版本共 37 个）；`quantize_notes`/`split_clip`/`merge_clips` 见 FR-3、FR-4。`add_marker` 需 `tick` 整数、`name` 字符串；`remove_marker` 需 `markerId` 字符串；`set_marker` 需 `markerId` 字符串，`tick`/`name` 可选；未知 args 字段忽略（与现有 op 一致）。
- 查询：
  - `core::query::listMarkers(const Project&) -> std::vector<Marker>`：返回按 `markerLess` 规范顺序排列的拷贝；空工程返回空 vector；不失败。
  - `io::QueryJson::markers(const std::vector<core::Marker>&) -> std::string`：紧凑 JSON 数组，元素键序 `id`、`tick`、`name`；空数组为 `[]`。
  - `daw.query` 新 op `list_markers`（`args` 省略或 `{}`；`args` 存在但不是对象——数组、字符串、数字、`null`——报 `queries[i].args must be an object`，与 `docs/data-models.md` 11.1 节一致）：结果为 markers 数组，与 `QueryJson::markers(listMarkers(project))` 逐字符一致；未知 args 字段忽略；未知 `op` 仍报 `unknown query op: <op>`。既有 8 个 op 的结果形状不变；`get_project_summary` 不含 markers 计数。

验收：
- `add_marker` 分配 `m` 前缀 ID 并计入 `createdIds`；同 tick 两个 marker 按 ID 字典序排列；`set_marker` 只改给出的字段（只改 tick、只改 name、两个都改、无字段成功且计 1）；`remove_marker` 删除并计 1；不存在的 markerId 报错。
- 每个命令 undo/redo 往返；批量中加 2 个删 1 个后 `affectedMarkers` 累计、`createdIds` 顺序正确；失败批次不改状态。
- 命令 JSON 与直接 C++ 执行结果一致；缺 `markerId`/`tick`/`name` 或类型错误报 `CommandJsonError`。
- `listMarkers` 对无 marker 工程返回空、对多 marker 工程返回规范顺序；`QueryJson::markers` 逐字符断言；`QueryJson::run` 的 `list_markers` 结果与 `QueryJson::markers(listMarkers(project))` 一致；其余 8 个 op 输出与 v0.6.0 相同。
- CLI：`edit` 执行含 `add_marker` 的命令文件后，`query` 的 `list_markers` 输出新 marker；`session` 的 `batch` 同。

### FR-3 量化命令 `quantize_notes`

- 命令：`quantize_notes { clipId, gridTicks, noteIds? }`。
  - `noteIds` 省略：作用于该 clip 的全部音符（空 clip 成功、受影响 0）；给出：只作用于列出的音符（空数组成功、受影响 0），每个 ID 必须属于该 clip，重复 ID 计一次（错误 `note '<id>' does not belong to clip '<clipId>'`，与既有 `noteIds` 命令一致）。
  - `gridTicks` 为整数，范围 1..`kMaxTick`（错误 `gridTicks out of range 1..0x0FFFFFFF`）。
- 取整规则（对每个选中音符，先校验后统一应用；范围保证见 `docs/data-models.md` 13.4 节：`int64` 内不会溢出，不需要饱和检查）：
  - 绝对起点 `abs = clip.startTick + note.startTick`；余数 `r = abs % gridTicks`；
  - 若 `2 × r >= gridTicks` 则 `snappedAbs = abs − r + gridTicks`，否则 `snappedAbs = abs − r`（半格进位到较大的倍数，只对偶数 `gridTicks` 出现相等）；
  - 新相对起点 `newRel = snappedAbs − clip.startTick`；
  - 结果必须满足 `fitsInClip(clip.startTick, newRel, note.durationTicks)`（即 `newRel >= 0` 且 `clip.startTick + newRel + durationTicks <= kMaxTick`），否则整条命令失败（`note '<id>' would fall outside clip tick range after quantize`）。
- 只改 `Note.startTick`；`pitch`/`velocity`/`channel`/`durationTicks` 不变。只检查工程 tick 范围，不检查 clip 播放窗口（量化结果落在窗口外时音符保留但不参与播放，与 `move_notes` 的规则一致）。
- `CommandResult.affectedNotes` 加上选中音符数（即使该音符 tick 未变化，与 `set_note_velocity` 的计数口径一致）；不分配 ID；成功后 `sortNotes`。
- 命令 JSON：`quantize_notes` 需 `clipId` 字符串、`gridTicks` 整数；`noteIds` 可选，存在时必须是字符串数组。

验收：
- `gridTicks = 240`（`clip.startTick = 0`）：0 → 0、119 → 0、120 → 240、240 → 240、360 → 480、480 → 480（120 与 360 为半格，进位到较大倍数）。
- 非零 `clip.startTick`（如 100）：相对起点 20（绝对 120）→ 相对 140；相对起点 0（绝对 100 → 取整到 0 → 相对 −100）→ 命令失败、整批回滚、`version` 不变。
- 奇数网格 `gridTicks = 3`：绝对 1 → 0（2×1 < 3）、绝对 2 → 3（2×2 >= 3）；`gridTicks = 1` 时所有音符不变且计受影响；`gridTicks = kMaxTick`（`0x0FFFFFFF`，奇数）：绝对 0 → 0，绝对 `0x07FFFFFF`（`floor(kMaxTick/2)`，2×r = `0x0FFFFFFE` < `kMaxTick`）→ 0，绝对 `0x08000000`（2×r = `0x10000000` > `kMaxTick`）→ `kMaxTick`（不存在相等即半格的情况）。
- `noteIds` 子集只改选中音符、其余不变；空数组成功；未知 ID 报错；重复 ID 计一次（受影响 1）。
- 取整后 `snappedAbs + durationTicks > kMaxTick` 的音符使整条命令失败且无副作用。
- 量化保留时值与其它字段；结果音符按 `noteLess` 规范排序；undo/redo 往返；命令 JSON 与直接 C++ 执行一致；失败的错误消息与类型符合约定。

### FR-4 clip 切分与合并命令

- `split_clip { clipId, tick }`：
  - `tick` 为绝对 tick（0..`kMaxTick`，越界报 `tick out of range 0..0x0FFFFFFF`）；必须严格位于 clip 窗口内部：`clip.startTick < tick < clip.startTick + clip.lengthTicks`，否则报 `split tick must be strictly inside clip '<id>'`。
  - 生成：原 clip 保留 ID，`lengthTicks = tick − clip.startTick`；同一轨道新增一个 clip（分配新的 `c` 前缀 ID），`startTick = tick`，`lengthTicks = 原 clip 结束 tick − tick`。
  - 音符（按绝对区间划分，`absStart = clip.startTick + note.startTick`，`absEnd = absStart + durationTicks`）：
    - `absEnd <= tick`（含 `absStart < tick`、`absEnd == tick`）：留在左 clip，相对 `startTick` 与 `durationTicks` 不变，ID 不变；
    - `absStart < tick < absEnd`（跨切点）：左 clip 原音符保留 ID、`durationTicks = tick − absStart`（> 0）；右 clip 新建一个音符（分配新的 `n` 前缀 ID），`pitch`/`velocity`/`channel` 相同、`startTick = 0`、`durationTicks = absEnd − tick`（> 0）；
    - `absStart >= tick`：移入右 clip，ID 不变，`startTick = absStart − tick`，`durationTicks` 不变。
  - 控制事件：`abs = clip.startTick + event.tick`；`abs < tick` 留在左 clip（相对 tick 不变）；`abs >= tick` 移入右 clip（`tick = abs − tick`）；ID 均不变。
  - 新 ID 分配顺序：先新 clip 的 `c` ID，再按原 clip `notes` 的规范顺序（切分前）为每个跨切点音符分配右半的新 `n` ID；`createdIds` 按该顺序。
  - 计数：`affectedClips += 2`（原 clip 与新 clip）；`affectedNotes += 留在左 clip 被截短的跨切点音符数 + 右 clip 最终音符数`（右 clip 最终音符数含移入的与新建右半的；跨切点音符计 2 次——左半截短 + 右半新建各算一次，移入右 clip 的音符计 1 次）；`affectedControlEvents += 移入右 clip 的控制事件数`。
  - 两个 clip 的音符/控制事件各自重新规范排序；`sortClips`；空的一半（没有音符与控制事件）合法。
- `merge_clips { firstClipId, secondClipId }`：
  - 两个 ID 都必须存在且不同；必须属于同一条轨道（否则 `clip '<second>' is not on the same track as '<first>'`）；必须相邻且 first 在前：`first.startTick + first.lengthTicks == second.startTick`（否则 `clip '<second>' must start at the end of clip '<first>'`）。
  - 结果：first 保留 ID 与 `startTick`，`lengthTicks = first.lengthTicks + second.lengthTicks`；second 的每个音符移入 first，`startTick += second.startTick − first.startTick`，ID 不变；second 的每个控制事件移入 first，`tick += second.startTick − first.startTick`，ID 不变；删除 second clip。
  - 计数：`affectedClips += 2`；`affectedNotes += second 的音符数`；`affectedControlEvents += second 的控制事件数`；不分配 ID（`createdIds` 为空）。
  - 合并后 `sortNotes`、`sortControlEvents`（first 的 `startTick` 不变，无需 `sortClips`）。
- 命令 JSON：`split_clip` 需 `clipId` 字符串、`tick` 整数；`merge_clips` 需 `firstClipId`、`secondClipId` 字符串。

验收：
- 切分：clip c2（`startTick 0`、`lengthTicks 1920`）音符 n1（0..240）、n2（480..960）、n3（900..1380），控制事件 e4@120、e5@960；`split_clip(c2, 960)` → 左 c2（0..960）含 n1（0..240，不变）、n2（480..960，不变）、n3（900..960，截短为 60）、e4@120；右新 clip（960..1920）含新音符（`startTick 0`、`durationTicks 420`，pitch/velocity/channel 同 n3，新 ID）、e5（相对 tick 0）；`createdIds` 顺序为先新 clip ID 再新音符 ID；`affectedClips 2`、`affectedNotes 2`（右 clip 音符 1 + 跨切点音符 1）、`affectedControlEvents 1`。
- 切分：只在切点之后的事件（`abs >= tick`）移入右 clip；恰在切点开始的音符归右（ID 不变，相对 0）；恰在切点结束的音符留左（不拆）；零时长音符按 `absStart` 归属、不拆；有长度但没有音符与控制事件的 clip 切分后两侧均为空合法；`clip.lengthTicks == 0` 时不存在合法切点（任何 `tick` 都报 `split tick must be strictly inside clip '<id>'`）；切点等于 `clip.startTick` 或 `clip.startTick + lengthTicks` 报错；`tick` 越界报错。
- 合并：接上例 `merge_clips(c2, newClip)`（新 clip 为上一步切分出的 `c5`）后 `c2` `lengthTicks` 还原为 1920，`c5` 删除；`c5` 的音符移到 `c2` 的相对位置（新音符相对 960、`durationTicks 420`），`n3` 保持截短后的 900..960（跨切点音符不重新合并）；`affectedClips 2`、`affectedNotes 1`、`affectedControlEvents 1`（`e5` 回到相对 tick 960）。
- 不含跨切点音符的 clip（如音符 n1 0..240、n2 480..960，无控制事件）切分后再与原右 clip 合并：音符 ID、相对 tick、时长、clip 的 `lengthTicks` 与切分前完全一致，`serialize` 文本相同（仅 `nextId` 不回退）；切分与合并各自 undo/redo 往返；命令 JSON 与直接 C++ 执行一致；失败无副作用、`version` 不变。

### FR-5 撤销栈上限 `Editor::setUndoLimit`

- `core/include/daw/core/editor.hpp` 与 `core/src/editor.cpp`：新增 `void setUndoLimit(std::size_t limit)`。
  - 把 `undoLimit_` 设为 `limit`；若 `undo_.size() > limit`，从最旧一端（`undo_.front()`）逐个丢弃直到 `undo_.size() == limit`（`limit == 0` 时清空 `undo_`）；
  - `redo_` 不变；`project_` 与 `version_` 不变；`undoLimit()` 返回新值；`canUndo()`/`undoDepth()` 反映裁剪后的栈；
  - 之后的事务与 redo 引起的 `pushUndo` 按新上限保留（满了丢弃最旧快照）。
- 不提供 CLI 与会话命令入口（`session` 行协议与 `help` 文本不改）；`Editor` 构造参数 `undoLimit`（默认 100）语义不变。

验收：
- 上限 3、执行 3 个事务后 `setUndoLimit(1)` → `undoDepth() == 1`、`undoLimit() == 1`，`undo()` 成功一次后 `canUndo()` 为 false；`undo()` 恢复的是最近一个快照（不是最旧的）。
- `setUndoLimit(0)` 清空 `undo_`（`undo()` 返回 false）；之后的 `executeBatch` 成功且 `undoDepth()` 保持 0；`version` 不变。
- `undo()` 后 `setUndoLimit(0)`：`redo_` 不变，`redo()` 仍成功；`undo()` 返回 false。
- 已有 5 步历史时 `setUndoLimit(10)` → `undoDepth()` 仍为 5；之后可累积到 10 步，第 11 步丢弃最旧快照。
- 构造时 `undoLimit = 0` 的 `Editor` 执行事务后 `undoDepth() == 0`、`undo()` 返回 false；随后 `setUndoLimit(5)` 并再执行 `executeBatch` → `undoDepth() == 1`、`undo()` 成功（`pushUndo` 按新上限工作）。
- `project()`、`version()`、`undoLimit()` 在调用前后符合上述约定；不抛异常。

### FR-6 兼容性与既有测试更新

- `engine`/`platform` 零改动：markers 不进入 `RenderSnapshot`，不参与渲染与总帧数；v0.3.0–v0.6.0 的渲染、播放、MIDI 语义测试与断言全部保持不变并通过。
- 既有测试中只允许以下因 schema v3、`LoadResult::sourceVersion` 与迁移提示文本必须更新的改动（除上列条目外，既有断言不改并通过）：
  1. `tests/io/project_json_test.cpp`：
     - 构造当前格式输入的 helper（`v2Header` 等，可改名）与所有作为「当前格式」的夹具：`version: 2` 改 `version: 3`（`v2JsonAcceptsOmittedKeySignaturesAndUnknownFields` 的夹具含 `"version": 2,` 改 3）；
     - `v2JsonFieldOrderIsFixed`：`rfind(prefix, 0) == 0` 的整段前缀里 `"version": 2,` 改 `"version": 3,`，并在 `keySignatures` 数组后的 `\n  ],\n` 之后插入 `  "markers": [\n  ],\n` 三行（与 `formatProject` 写空 `markers` 的输出逐字一致）；`pos("keySignatures") < pos("tracks")` 改为 `pos("keySignatures") < pos("markers") < pos("tracks")`；
     - `v2JsonRejectsEnvelopeErrors`：仅 `{"format":"daw.project","version":3,...}` 作为未知版本那一行改为 `version: 4`；`version: 0` 那一行保持不变；其余内联 `version: 2` 夹具（`format: "other"`、`ppq: 480`、`nextId` 非法/缺失等）在更早的校验点被拒，保持 `version: 2` 不变（不批量改 3，避免失去原用例意图）；
     - `v2JsonRoundTrips*` 的 `CHECK(!loaded.migratedFromV1)`（以及所有 `migratedFromV1` 断言）改为 `sourceVersion`：当前格式输入 `sourceVersion == ProjectJson::kVersion`（3），v1 输入 `sourceVersion == 1`；
     - `v1MigrationMarksOnlyV1AndRoundTripsAsV2`：`"version": 2,` 改 `"version": 3,`，`migratedFromV1` 改 `sourceVersion`，测试名与局部变量名 `v2Text` 可改为 v3 语义（断言数值不变）。
  2. `tests/io/roundtrip_test.cpp`：`"version": 2,` 断言改 `"version": 3,`。
  3. `tests/io/roundtrip_migration_test.cpp`：`CHECK(loaded.migratedFromV1)` 改 `CHECK(loaded.sourceVersion == 1)`；文本比较不变。
  4. `tests/cli_test.cpp`：
     - `kMigrationNotice` 改为 `"note: migrated project from version 1 to version 3\n"`；`cliJsonToMidiMigratesV1Input` 里硬编码的 `"note: migrated project from version 1 to version 2"`（`find` 断言）改为 `from version 1 to version 3`；
     - 所有 `errText == kMigrationNotice` / `errText == kMigrationNotice + ...` 的精确比较随常量自动更新；`migratedFromV1` 断言改为 `sourceVersion == 1`；
     - 所有作为当前格式的 `"version": 2,` 文本断言（`midi2json`、`v2Text`、`saved`、`firstText` 等处）改 `"version": 3,`；
     - 以 `version: 2` 构造的无效工程夹具（缺 `tracks` 的 `show`/`render` 错误用例）保持 `version: 2`（在缺字段处被拒，错误语义不变）；以 `version: 2` 构造的有效工程夹具若是为了让 CLI 无提示地读取，改为 `version: 3` 并补空 `markers`；
     - `cliV1MigrationExportReimportKeepsV2Text` / `cliBirdMidiRoundTripIsTextuallyStable` 的局部变量名（`v2Path` 等）可改为 v3 语义，断言值随之改。
  5. `tests/acceptance/acceptance_test.cpp`：
     - 三个规范文本夹具 `kCanonicalV2`/`kEmptyV2`/`kBaseV2`、`kMigrationV2`、以及 `v2Project` helper（`project["version"] = 2`；`dataModelExampleProject()` 依赖它，随之生效）改为 `version: 3`，并在 `keySignatures` 数组后加空的 `"markers": [\n  ],\n` 三行（`v2Project` 加 `project["markers"] = json::array();`）；否则加载 v3 后会走迁移分支输出提示，`show`/`notes`/`edit` 的 `err == ""` 与文本相等断言会失败；
     - `FR-3 shape` 的 `topKeys` 列表加入 `"markers"`（位置在 `"keySignatures"` 与 `"tracks"` 之间，共 9 项）；
     - `parsed.value("version", -1), 2` 的 6 处（FR-3 shape、FR-6 roundtrip、FR-7 migration、FR-5 edit、FR-8 real file、FR-8 stability）改 3，并同步用例名里的 `version 2` 文案；另有 3 处 `version: 3` 当未知版本的用例（见下）改 4；
     - 迁移提示文本 `"migrated project from version 1 to version 2"` 的所有 `find` 断言（含 render 的 `note:` 前缀那处）改 `to version 3`；
     - `version: 3` 当未知版本的用例（v1 校验表内、`unknown version`、render 的 `project["version"] = 3`）改 `version: 4`；`version: 9`/`version: 0` 保持不变；
     - `migratedFromV1` 不进 JSON 的检查（`parsed.contains("migratedFromV1") == false`、`unk.contains("migratedFromV1") == false`）保持不变（断言的是字段名不泄漏进 JSON 输出，与 `LoadResult` 结构无关）；v0.7.0 新用例另断言 `sourceVersion` 不出现在 JSON 输出；
     - `all31` 批次（31 个 op）保持 31 个 op 不变并通过（不破坏既有断言）；6 个新 op 用独立的 v0.7.0 用例覆盖。
- 新增测试：`tests/core/marker_test.cpp`（Marker 模型、ID、规范顺序、`validateProject`）、`tests/io/project_json_v3_test.cpp`（v3 读写、v2→v3 与 v1→v3 迁移、v2 带 `markers` 丢弃、`sourceVersion`）、`tests/core/editing_commands_test.cpp`（marker 命令、`quantize_notes`、`split_clip`、`merge_clips`），三者加入 `tests/CMakeLists.txt` 的 `daw_tests` 源列表；`tests/io/command_json_test.cpp` 追加 6 个新 op 的解析与执行一致性用例（新增 37 个 op 用例，原 31 个 op 用例保持）；`tests/io/query_json_test.cpp` 追加 `markers` 与 `list_markers` 用例（原 8 个 op 用例保持）；`tests/core/query_test.cpp` 追加 `listMarkers` 用例；`tests/core/editor_test.cpp` 追加 `setUndoLimit` 用例；`tests/cli_test.cpp` 追加 v2 迁移提示与新命令经 `edit`/`session batch` 的用例。
- 独立黑盒验收套件（`tests/acceptance/acceptance_test.cpp`）：本版本更新到 v0.7.0（上述版本号/迁移文案/夹具更新，并新增 v0.7.0 用例：`markers` 往返、`list_markers`、marker 命令、`quantize_notes`、`split_clip`、`merge_clips`）；检查数在验收 issue 的 PR 中记录，最终以 release PR 的运行结果为准。

验收：
- `ctest --preset dev` 全绿；除上列条目外，既有全部测试断言未修改并通过。
- 新测试文件与追加用例全部通过。
- 验收套件更新后编译运行 0 失败（检查数在 PR 中记录）。
- 对不含 marker、只用既有 31 个命令编辑的同一对照工程（v2 输入与等价 v3 输入）：`midi2json`/`json2midi`/`edit`/`show`/`notes`/`controls`/`render`/`play` 的输出与 v0.6.0 相同（除 JSON 版本号 3 与迁移提示文本）；`query`/`automation`/`session` 的既有 op 输出相同（新增 `list_markers` 除外）。

## 非功能需求

- NFR-1 确定性：量化、切分、合并的结果只由输入 `Project` 与参数决定；切分的新 ID 分配顺序固定（新 clip ID 先，跨切点右半音符按原 clip 音符规范顺序）；`markers` 规范排序稳定。
- NFR-2 跨平台：Windows MinGW 与 Linux CI 都通过；不新增依赖、不使用平台 API。
- NFR-3 测试：每条 FR 验收有自动化测试；独立黑盒验收套件更新到 v0.7.0 并全过（检查数在验收 PR 中记录）。
- NFR-4 依赖：不新增第三方依赖。
- NFR-5 性能：1000 音符 clip 的 `quantize_notes`/`split_clip`/`merge_clips` 单条命令在 100ms 内完成；1000 条 marker 的 `validateProject` 与序列化在 100ms 内完成（测试或人工计时记录）。
- NFR-6 错误处理：命令参数非法抛 `CommandError` 且整批无副作用；JSON 层错误分别抛 `ProjectJsonError`/`CommandJsonError`/`QueryJsonError`；保存失败不留半成品（沿用 `ProjectJson::save` 的临时文件替换）。

## 约束与假设

- 量化网格从工程 tick 0 对齐（绝对 tick），不按拍号/速度变化，不随 clip 起点移动。
- 量化只改 `Note.startTick`；结果允许落到 clip 播放窗口之外（窗口外音符保留但不出声）；只拒绝超过工程 tick 范围（`fitsInClip`）的结果。
- 切分的跨切点音符拆成两个音符（左截断保留原 ID，右半新 ID）；控制事件与音符都按绝对 tick 归属；合并只接受同轨相邻（`first.startTick + first.lengthTicks == second.startTick`）的两个 clip。
- marker 是工程级单点标记（无 region、无颜色、无排序权重之外的属性），不进入 `RenderSnapshot`，不影响渲染与总帧数，不参与 SMF 导入导出。
- `daw.project` v3 只在 v2 基础上增加 `markers`；旧版本加载器读到 `version: 3` 报 `unsupported version 3`，不会静默丢弃 markers。
- 不改 `session` 行协议与 `help` 固定文本；不改 `show` 行与 `get_project_summary` 的字段（不含 markers 计数）。
- 既有 31 个命令与既有 8 个查询 op 的行为输出不变；新增内容只做增量。


---

# 需求文档：音频能力（v0.8.0）

- 状态：已实现并发布（v0.8.0，2026-12-28）；设计已确认（2026-12-28 冻结）
- 日期：2026-12-28
- 设计依据：`docs/decisions/0007-audio-capability-decisions.md`、`docs/data-models.md` 第 14 节。

本节术语：音频 clip（audio clip，`Clip.kind == Audio`，引用一段源音频并放在时间线上播放的片段）、MIDI clip（`Clip.kind == Midi`，含音符与控制事件的片段，v0.7.0 及之前的全部 clip 都是这种）、音频源（audio source，`Project.audioSources[]` 中一条带 ID、路径与元数据的源音频记录）、源偏移（source offset，`sourceOffsetTicks`，从源音频开头跳过的 tick 时长）、淡入/淡出（fade in / fade out，`fadeInTicks`/`fadeOutTicks`，clip 窗口两端的线性增益坡）、循环（loop，`loopEnabled`/`loopTicks`，clip 内容按周期重复）、采样器（sampler，`instrument.id == "builtin.sampler"`，按音高以重采样方式回放源音频的发声器）、重采样（resampling，以非 1:1 的速率读取源采样帧，用于采样器音高变调）、WAV 读取（`io::WavReader`，把 16-bit PCM 立体声 WAV 解码为浮点帧）、schema 版本（`daw.project` 顶层的 `version` 字段，v0.8.0 从 3 升为 4）。

## 目标

完成路线图阶段 6「音频能力」的 v0.8.0 范围：在权威文档模型里第一次引入音频——`Clip` 增加 `kind` 与音频字段（源引用、源偏移、增益、淡入淡出、循环）并补上 v0.7.0 推迟的 MIDI clip 循环；新增工程级音频源表 `Project.audioSources`；`io` 增加 `WavReader` 读回 `WavWriter` 写出的 16-bit PCM 立体声 WAV；`engine` 让音频 clip 与采样器（`builtin.sampler`）与 MIDI 在同一时间线上混合渲染，离线与实时一致；为此把 `daw.project` 升到 schema v4 与 v1/v2/v3→v4 自动迁移。流式磁盘读取、时间拉伸/变调推迟到后续版本（见非目标与 ADR-0007 决策 1）。

## 范围

### 做（v0.8.0）

- `core`：`ClipKind`（`midi`/`audio`）与 `Clip` 的 8 个新字段（`kind`、`sourceId`、`sourceOffsetTicks`、`gain`、`fadeInTicks`、`fadeOutTicks`、`loopEnabled`、`loopTicks`）；`AudioSource { id, path, sampleRate, channels, frameCount }`、`IdKind::AudioSource = 's'`、`Project.audioSources`；`validateProject` 校验（midi/audio 字段约束、源引用、循环组合、采样器源引用）；`sortProject` 不变（`audioSources` 保持数组顺序）。
- `core`：新命令 `add_audio_source`、`remove_audio_source`、`add_audio_clip`、`set_audio_clip`、`set_clip_loop`（命令结构体、`apply` 重载、`EditCommand` 变体）；`CommandResult` 增加 `affectedAudioSources` 字段；既有命令对 audio clip 的拒绝规则（只允许移动/改名类操作，见 FR-2）。
- `core`：`query::listAudioSources(project)`、`query::findAudioSource(project, sourceId)`；`ProjectSummary` 在 `controlEvents` 之后增加 `std::size_t audioSources = 0;`（带默认值，既有位置式聚合初始化 `ProjectSummary{960, 0, 0, 0, 0}` 继续合法；不进 `QueryJson::summary`/`showLine`）。
- `io`：`daw.project` version 4（顶层 `audioSources`、clip 新字段总是写出；`kind`/新字段可省略取默认）；v1/v2/v3 → v4 自动迁移；只写 v4；`kProjectVersion = 4`、`ProjectJson::kVersion = 4`；CLI 迁移提示 `note: migrated project from version <源版本> to version 4`。
- `io`：新 `WavReader`（`WavData`、`WavParseError`、`parse`/`readFile`）读取 16-bit PCM 立体声 RIFF/WAVE。
- `io`：命令 JSON 解析 5 个新 op（共 42 个）；`QueryJson::clip`/`track` 输出 clip 新字段，`QueryJson::audioSources` 与 `daw.query` 新查询 op `list_audio_sources`（共 10 个查询 op）；`QueryJson::summary` 不含 `audioSources` 计数（形状不变），`QueryJson::showLine` 不变。
- `engine`：`AudioSourceBuffer`/`AudioSourceTable`；`RenderAudioSource`/`RenderAudioClip`；`RenderTrack.samplerSourceIndex`；`buildRenderSnapshot(const Project&, const AudioSourceTable&)` 重载；`buildRenderSnapshot(const Project&)` 保持兼容（无音频的工程行为不变，含音频的工程抛错）；MIDI clip 循环展开；`endTick` 纳入音频 clip；`Renderer` 消费音频 clip（源偏移、增益、淡入淡出、循环）与采样器 voice；总帧数纳入音频 clip；`prepare` 校验（源采样率、缓冲一致性）；`locate` 对音频无需恢复状态。
- `cli`：`render`/`play`/`session` 通过 `WavReader` 读取工程引用的音频源（相对路径相对工程文件目录）并传给 `buildRenderSnapshot`；`audioSources` 加 `add_audio_source` 的 `path`/元数据由命令参数给出（CLI 不自动读 WAV 头）。
- 测试：新增 `tests/core/audio_clip_test.cpp`、`tests/io/project_json_v4_test.cpp`、`tests/io/wav_reader_test.cpp`、`tests/engine/render_snapshot_audio_test.cpp`、`tests/engine/renderer_audio_test.cpp`；更新既有 schema/迁移/clip 文本断言（清单见 FR-6）；独立黑盒验收套件更新到 v0.8.0（见 FR-6 验收套件条目）。

### 不做（v0.8.0 非目标）

- **流式磁盘读取**（按需分块读音频源、缓存淘汰、预读线程）：v0.10.0 之后候选；本版本所有被引用源在构建快照时整段解码进内存。
- **时间拉伸/变调算法**（`timeStretch`/`pitchShift` 字段与 DSP）：v0.9.0 候选；本版本音频 clip 1:1 回放，采样器只做音高变调（重采样）。
- **录音**、**音频输出**（`render` 仍输出 WAV 文件，`play` 仍走既有设备）：不在本版本。
- 音频源采样率与渲染采样率不同时的重采样（`prepare` 报错）；非 16-bit/非立体声/压缩 WAV 的读取；WAV 写出格式不变（仍 16-bit PCM 立体声）。
- 音频 clip 的切分/合并/量化/音符编辑：既有 `split_clip`/`merge_clips` 只接受 midi clip，对 audio clip 报错；`quantize_notes`/`add_notes`/`move_notes`/`set_note_*`/`remove_notes`/`add_control_events`/`set_control_event`/`remove_control_events` 对 audio clip 报错（audio clip 没有音符与控制事件）。
- 采样器的多 zone / velocity 分层 / 根音可调 / ADSR / 滤波 / SoundFont / SFZ；音频 clip 的包络/效果。
- SMF 导入导出包含音频 clip（`exportSmf` 跳过 audio clip 并计入 `ExportReport` 的 `skippedAudioClips`；`midi2json` 不产生 audio clip / audioSources）。
- `show` 行、`session status` 行、`session help` 文本、`get_project_summary` 字段形状不变。
- 不改 `platform`；不改 v0.1.0–v0.7.0 的 MIDI 渲染语义（无音频的工程输出逐字节不变）。

## 功能需求

### FR-1 音频 clip、音频源模型与 `daw.project` v4

- `core/include/daw/core/document.hpp`：
  - `enum class ClipKind { Midi, Audio };`；`clipKindName(ClipKind) -> std::string_view` 返回 `"midi"`/`"audio"`，`parseClipKind(std::string_view) -> std::optional<ClipKind>` 识别 `"midi"`/`"audio"`、其他输入返回 `std::nullopt`（与 `controlEventTypeName`/`parseControlEventType` 同形）。
  - `Clip` 在 `controlEvents` 之后追加字段：`ClipKind kind = ClipKind::Midi;`、`std::string sourceId;`、`Tick sourceOffsetTicks = 0;`、`double gain = 1.0;`、`Tick fadeInTicks = 0;`、`Tick fadeOutTicks = 0;`、`bool loopEnabled = false;`、`Tick loopTicks = 0;`（带默认值，既有 `Clip{id, startTick, lengthTicks, notes, controlEvents}` 聚合初始化继续合法）。
  - `struct AudioSource { std::string id; std::string path; int sampleRate = 48000; int channels = 2; std::uint64_t frameCount = 0; bool operator==(const AudioSource&) const = default; };`；`IdKind` 增加 `AudioSource = 's'`。
  - `Project` 在 `markers` 之后、`tracks` 之前增加 `std::vector<AudioSource> audioSources;`（保持数组顺序，不排序）。
- `validateProject`（路径 `/tracks/<ti>/clips/<ci>/<field>` 与 `/audioSources/<i>/<field>`）：
  - 音频源：`id` 用 `checkId`（`s` 前缀、全工程序号唯一、计入 `maxSequence_`）；`path` 非空（`audio source path must not be empty`）；`sampleRate` 在 `1..0x7FFFFFFF`（`audio source sampleRate out of range`）；`channels == 2`（`audio source channels must be 2`）。
  - midi clip：`sourceId` 必须为空（`midi clip must not have a sourceId`）、`sourceOffsetTicks == 0`（`midi clip sourceOffsetTicks must be 0`）、`gain == 1.0`（`midi clip gain must be 1`）、`fadeInTicks == 0`（`midi clip fadeInTicks must be 0`）、`fadeOutTicks == 0`（`midi clip fadeOutTicks must be 0`）。
  - audio clip：`sourceId` 非空（`audio clip sourceId must not be empty`）、必须引用存在的 `audioSources` ID（`audio clip source '<id>' does not exist`）；`notes` 为空（`audio clip must not contain notes`，路径 `/notes`）、`controlEvents` 为空（`audio clip must not contain control events`，路径 `/controlEvents`）；`gain` 有限（`audio clip gain must be finite`）且 `>= 0`（`audio clip gain must not be negative`）；`sourceOffsetTicks`/`fadeInTicks`/`fadeOutTicks` 在 `0..kMaxTick`（`<field> out of range`）。
  - 循环（两种 clip 共用）：`loopEnabled` 为 true 时 `loopTicks` 必须在 `1..kMaxTick`（`loopTicks < 1` 报 `clip loopTicks must be positive when loop is enabled`，`> kMaxTick` 报 `clip loopTicks out of range`）；`loopEnabled` 为 false 时 `loopTicks` 必须为 0（`clip loopTicks must be 0 when loop is disabled`）。
  - 采样器：`Track.instrument.id == "builtin.sampler"` 时 `instrument.preset` 必须引用存在的 `audioSources` ID（`sampler source '<preset>' does not exist`，路径 `/tracks/<ti>/instrument/preset`）。
  - 校验顺序（`Validator`）：`ppq`/`nextId` → `checkTimeline` → `checkMarkers` → `checkAudioSources`（在 markers 之后、tracks 之前，与 JSON 顺序一致）→ `checkTrack` 循环；clip 内在既有 `checkId`/`startTick`/`lengthTicks` 之后、`notes`/`controlEvents` 循环之前按上表顺序检查（循环字段顺序：范围 → `loopEnabled && loopTicks == 0` → `!loopEnabled && loopTicks != 0`；测试断言第一条错误）。
- `daw.project` version 4：
  - 顶层字段顺序固定：`format`、`version`、`ppq`、`nextId`、`tempoMap`、`timeSignatures`、`keySignatures`、`markers`、`audioSources`、`tracks`。
  - `audioSources` 元素键序 `id`、`path`、`sampleRate`、`channels`、`frameCount`，单行写法 `{ "id": "s5", "path": "kick.wav", "sampleRate": 48000, "channels": 2, "frameCount": 4800 }`；空数组写作 `"audioSources": [\n  ],\n`。
  - clip 键序：`id`、`startTick`、`lengthTicks`、`notes`、`controlEvents`、`kind`、`sourceId`、`sourceOffsetTicks`、`gain`、`fadeInTicks`、`fadeOutTicks`、`loopEnabled`、`loopTicks`；每个 clip 总是写出全部 8 个新字段（midi 写 `"kind": "midi"`、`"sourceId": ""`、`"sourceOffsetTicks": 0`、`"gain": 1.0`、`"fadeInTicks": 0`、`"fadeOutTicks": 0`、`"loopEnabled": false`、`"loopTicks": 0`）；`gain` 用 `formatNumber` 写；`sourceId` 用 `quoteString` 写；`kind` 写 `"midi"` 或 `"audio"`；`loopEnabled` 写 `true`/`false`。8 个新键在 `controlEvents` 的值之后各占一行（10 空格缩进，与 `id`/`startTick`/`lengthTicks` 相同），`loopTicks` 为 clip 对象最后一个键（无尾逗号）：
    ```text
          "controlEvents": [...],
          "kind": "midi",
          "sourceId": "",
          "sourceOffsetTicks": 0,
          "gain": 1.0,
          "fadeInTicks": 0,
          "fadeOutTicks": 0,
          "loopEnabled": false,
          "loopTicks": 0
        }
    ```
    （`controlEvents` 为 `[]` 时写作 `"controlEvents": [],`。）`tests/io/project_json_v4_test.cpp` 逐字符断言该段文本。
  - 解析：`kind` 可省略（默认 `midi`）；`sourceId`/`sourceOffsetTicks`/`gain`/`fadeInTicks`/`fadeOutTicks`/`loopEnabled`/`loopTicks` 均可省略取默认值；给出时类型必须正确：`kind` 字符串且为 `"midi"`/`"audio"`（否则 `tracks[<ti>].clips[<ci>].kind must be "midi" or "audio"`，clip 解析错误上下文同既有 `tracks[<ti>].clips[<ci>].<field>`）、`sourceId` 字符串、`sourceOffsetTicks`/`fadeInTicks`/`fadeOutTicks`/`loopTicks` 整数 tick（`must be an integer tick`/`is out of range`）、`gain` 有限数（`must be a number`/`must be a finite number`）、`loopEnabled` 布尔（`must be a boolean`）。`notes`/`controlEvents` 仍必填数组。解析顺序：`ppq` → `nextId` → `parseTimeline` → `tracks`（含 clips）→ `markers` → `audioSources`，**全部读入后才调用一次 `validateProject`**（`parseV4` 必须在解析 `audioSources` 之后再校验，否则 audio clip 的源引用会误报不存在）；解析错误先于校验错误，第一条错误以 `Project JSON: <message>` 抛出。
  - `audioSources` 解析错误上下文：`audioSources[<i>].id must be a string`、`audioSources[<i>].path must be a string`、`audioSources[<i>].sampleRate must be an integer`/`is out of range`、`audioSources[<i>].channels must be an integer`/`is out of range`、`audioSources[<i>].frameCount must be an integer`/`must not be negative`（复用 `requireUnsigned` 的既有消息）。
  - 加载器分支：`version == 4` 按 v4 解析；`version == 3` 按 v3 规则解析后补默认值（`kind = Midi`、音频字段默认、循环默认）、`audioSources` 为空，`sourceVersion = 3`；`version == 2`、`1` 按既有迁移链迁移到 v4，`sourceVersion = 2`/`1`；其他版本 `unsupported version N`；只写 v4。
  - `LoadResult::sourceVersion` 仍为读入 `version`（1..4）；`kProjectVersion = 4`、`ProjectJson::kVersion = 4`；CLI 迁移提示 `note: migrated project from version <源版本> to version 4`（v1/v2/v3 输入各提示对应源版本）。
  - 迁移不分配 ID、不改变 `nextId` 与已有顺序；`audioSources` 为空。

验收：
- 含 0/1/2 个音频源、midi clip 与 audio clip 的 Project 往返：`serialize` → `read` 逐字段相等、再次 `serialize` 文本相同；顶层顺序 `markers` → `audioSources` → `tracks`；`audioSources` 元素键序；clip 键序与 8 个新字段总是写出（逐字符断言）。
- v3 输入（无 `audioSources`、clip 无新字段）加载成功：`sourceVersion == 3`、clip 为 `kind == Midi` 且音频字段默认、`audioSources` 空，`serialize` 输出 `"version": 4` 与空的 `audioSources`；v2/v1 输入迁移到 v4（`sourceVersion` 2/1）。
- v4 拒绝：`kind` 非法枚举/非字符串、`sourceId` 非字符串、`gain` 非有限数或负数、`fadeInTicks`/`fadeOutTicks`/`sourceOffsetTicks`/`loopTicks` 越界或非整数、`loopEnabled` 非布尔、midi clip 带非默认音频字段、audio clip 缺 `sourceId` 或引用不存在的源、audio clip 带音符或控制事件、循环组合非法、采样器 `preset` 不存在（错误文本与路径按 FR-1 与 14.1）；`audioSources` 非数组/元素非对象/缺字段/类型错/`channels != 2`/`sampleRate` 越界/`path` 空/ID 非法或序号重复。
- `audioSources` 可省略（等价空数组）；未知字段、未知 clip/源字段被接受。
- `version` 为 0、5、非整数、缺失报错（`unsupported version 0`/`unsupported version 5`）。
- CLI：v1/v2/v3 工程经 `show`/`edit`/`query` 输出对应迁移提示 `to version 4`；保存后再读无提示。
- `ValidateProject` 单元测试（`tests/core/audio_clip_test.cpp`）覆盖 FR-1 全部校验消息与路径。

### FR-2 音频源与音频 clip 命令

- 新命令（C++ 结构体与命令 JSON `args` 字段同名；`CommandResult` 增加 `std::size_t affectedAudioSources = 0;`（放在 `affectedMarkers` 之后、`createdIds` 之前））：

| `op` | `args` | 新建 ID | 失败条件（除字段缺失/类型错外，抛 `CommandError`） |
|---|---|---|---|
| `add_audio_source` | `{path, sampleRate, channels, frameCount}` | AudioSource（`s`） | path 空（`path must not be empty`）；sampleRate 不在 1..0x7FFFFFFF（`sampleRate out of range 1..0x7FFFFFFF`）；channels != 2（`channels must be 2`）；frameCount < 0（`frameCount must not be negative`） |
| `remove_audio_source` | `{sourceId}` | — | 源不存在（`audio source '<id>' does not exist`）；仍被 audio clip 或采样器引用（`audio source '<id>' is in use`） |
| `add_audio_clip` | `{trackId, startTick, lengthTicks, sourceId, sourceOffsetTicks?, gain?, fadeInTicks?, fadeOutTicks?, loopEnabled?, loopTicks?}`（可选项省略取默认：0、1.0、0、0、false、0） | Clip（`c`） | track 不存在（`track '<id>' does not exist`）；startTick 越界（`clip startTick must not be negative`/`clip startTick out of range`）；lengthTicks 负或 `startTick + lengthTicks > kMaxTick`（`clip lengthTicks must not be negative`/`clip startTick + lengthTicks exceeds 0x0FFFFFFF`）；sourceId 为空或不存在（`audio clip source '<id>' does not exist`，空串同样报 `audio clip source '' does not exist`）；gain 非有限或负（`audio clip gain must be finite`/`audio clip gain must not be negative`）；fadeIn/fadeOut/sourceOffsetTicks 越界（`<field> out of range 0..0x0FFFFFFF`）；`loopTicks` 越界（`clip loopTicks out of range 0..0x0FFFFFFF`）；循环组合非法（`clip loopTicks must be positive when loop is enabled`/`clip loopTicks must be 0 when loop is disabled`）。校验顺序同 FR-1 的 clip 顺序：startTick → lengthTicks → sourceId → gain → offset/fade → 循环范围 → 循环组合 |
| `set_audio_clip` | `{clipId, sourceId?, sourceOffsetTicks?, gain?, fadeInTicks?, fadeOutTicks?}`（给出要改的字段；都省略成功且内容不变） | — | clip 不存在（`clip '<id>' does not exist`）；clip 不是 audio（`clip '<id>' is not an audio clip`）；sourceId 为空或不存在（`audio clip source '<id>' does not exist`）；gain/fade/offset 非法同上 |
| `set_clip_loop` | `{clipId, loopEnabled, loopTicks}`（两种 clip 都可用；两个字段必填） | — | clip 不存在；`loopTicks > kMaxTick`（`clip loopTicks out of range 0..0x0FFFFFFF`）；`loopEnabled` true 且 `loopTicks` 不在 1..kMaxTick、或 false 且 `loopTicks != 0`（同上两条消息）；校验顺序：范围 → 组合 |

- 计数字段：`add_audio_source`/`remove_audio_source` → `affectedAudioSources += 1`；`add_audio_clip` → `affectedClips += 1`、新 ID 进 `createdIds`、`sortClips`；`set_audio_clip`/`set_clip_loop` → `affectedClips += 1`（`set_audio_clip` 无字段也计 1）；失败不改变状态（Editor 事务回滚）。
- 既有命令与 audio clip：
  - 允许作用于 audio clip：`move_clip`（只改 `startTick`；`startTick + lengthTicks <= kMaxTick` 仍校验）、`resize_clip`（只改 `lengthTicks`）、`remove_clip`（`affectedNotes`/`affectedControlEvents` 为 0，音符/控制事件计数不含 audio clip）、`remove_track`（计数同上）、`split_clip` 对 audio clip 报 `clip '<id>' is not a midi clip`、`merge_clips` 涉及 audio clip 报 `clip '<id>' is not a midi clip`。
  - 拒绝（`clip '<id>' is not a midi clip`）：`add_notes`/`remove_notes`/`move_notes`/`set_note_velocity`/`set_note_duration`/`quantize_notes`（含 `noteIds` 省略）、`add_control_events`/`remove_control_events`/`set_control_event`、`split_clip`、`merge_clips`（`merge_clips` 先查 `firstClipId` 再查 `secondClipId`，消息里的 `<id>` 是那个 audio clip 的 ID）。
  - 设置类命令（`add_notes`/`move_notes`/`set_note_*`/`remove_notes`/`add_control_events`/`set_control_event`/`remove_control_events`/`quantize_notes`）的拒绝在按 `clipId` 找到 clip 之后、校验其余参数之前（找到的 clip 是 audio 即报错）。
  - SMF 导出：`exportSmf` 跳过 audio clip，`ExportReport` 增加 `int skippedAudioClips = 0;`（`midi2json`/`json2midi` 对不含 audio clip 的工程输出不变；含 audio clip 的工程导出不报错，audio clip 不进 SMF）。
  - 拒绝（采样器）：`add_track`/`set_track_instrument` 在 `instrument.id == "builtin.sampler"` 且 `preset` 不是已存在 `audioSources` ID 时抛 `CommandError("sampler source '<id>' does not exist")`；其它 `instrument.id` 不在此层校验（仍由快照构建报未知 instrument）。
  - `remove_audio_source` 的引用检查：任一 audio clip 的 `sourceId` 或任一轨的 `instrument.preset`（`id == "builtin.sampler"`）引用该源时报 `audio source '<id>' is in use`。
- 命令 JSON：`isKnownOp` 增加 5 个 op（共 42 个）；`add_audio_source` 需 `path` 字符串、`sampleRate` 整数、`channels` 整数、`frameCount` 非负整数；`remove_audio_source` 需 `sourceId` 字符串；`add_audio_clip` 需 `trackId` 字符串、`startTick`/`lengthTicks` 整数、`sourceId` 字符串，可选 `sourceOffsetTicks`/`fadeInTicks`/`fadeOutTicks`/`loopTicks`（整数 tick）、`gain`（数字）、`loopEnabled`（布尔）；`set_audio_clip` 需 `clipId` 字符串，可选 `sourceId`（字符串）、`sourceOffsetTicks`/`fadeInTicks`/`fadeOutTicks`（整数 tick）、`gain`（数字）；`set_clip_loop` 需 `clipId` 字符串、`loopEnabled` 布尔、`loopTicks` 整数。未知 args 字段忽略。
- 查询：`core::query::listAudioSources(project) -> std::vector<AudioSource>`（工程数组顺序拷贝）、`findAudioSource(project, sourceId) -> std::optional<AudioSource>`；`ProjectSummary.audioSources`（计数，不进 `QueryJson::summary`/`showLine`）；`QueryJson::clip` 与 `QueryJson::track`/`tracks` 中每个 clip 输出 8 个新字段（键序同 FR-1，紧凑 JSON：`"kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0`）；`QueryJson::audioSources(items)`（紧凑 JSON 数组，键序 `id`、`path`、`sampleRate`、`channels`、`frameCount`）与 `daw.query` op `list_audio_sources`（`args` 省略或 `{}` 等价；`args` 存在但非对象报 `queries[i].args must be an object`；未知 args 字段忽略；共 10 个查询 op）。
- CLI：新命令经 `edit`/`session batch` 自动可用；`show` 行不变；`session` 行协议与 `help` 不变。

验收：
- `add_audio_source` 分配 `s` 前缀 ID 并计入 `createdIds`；`remove_audio_source` 删除未引用的源；被引用时报 `is in use`；错误文本与类型错符合约定。
- `add_audio_clip` 生成 audio clip（`kind == Audio`、`notes`/`controlEvents` 空、字段与默认值正确）；`set_audio_clip` 只改给出字段（只 sourceId、只 gain、只 fade、只 offset、无字段成功且计 1）；`set_clip_loop` 对 midi 与 audio clip 都生效、非法组合报错；每个命令 undo/redo 往返；失败批次不改状态、`version` 不变。
- 既有命令对 audio clip 的拒绝/允许按 FR-2；`split_clip`/`merge_clips` 拒绝 audio clip；`quantize_notes` 等拒绝 audio clip；`add_audio_source` 后 `add_track`（`builtin.sampler`）成功、未知源失败。
- 命令 JSON 5 个新 op 的解析与直接 C++ 执行一致；缺字段/类型错 `CommandJsonError`；`commandJsonParsesAllFortyTwoOps`（原 37 op 用例不变）。
- `QueryJson::clip`/`track` 输出新字段、`QueryJson::audioSources`/`list_audio_sources` 逐字符断言；`summary`/`showLine` 形状不变。
- CLI：`edit` 执行 `add_audio_source` + `add_audio_clip` 后 `query` 的 `get_clip` 输出新字段、`list_audio_sources` 返回源；`session` 的 `batch` 同。

### FR-3 MIDI clip 循环与音频 clip 的渲染（`buildRenderSnapshot` 与 `Renderer`）

- MIDI clip 循环展开（`buildRenderSnapshot`）：`loopEnabled == true` 时 `loopTicks > 0`；`loopEnabled` 为 true 但 `loopTicks == 0` 的未校验工程按非循环处理（`buildRenderSnapshot` 不抛错）。
  - 只展开相对 tick 落在 `[0, loopTicks)` 的音符与控制事件；相对 tick `>= loopTicks` 的不播放（隐藏）。
  - 对 `k = 0, 1, ...`，副本起点 `rel + k × loopTicks` 只要 `< clip.lengthTicks` 就产生一份：音符副本的起点绝对 tick `clip.startTick + rel + k × loopTicks`，终点 `clip.startTick + min(rel + k × loopTicks + durationTicks, (k + 1) × loopTicks, clip.lengthTicks)`（即先按循环周期截断，再按窗口末端截断）；控制事件副本在 `clip.startTick + rel + k × loopTicks`（仅在窗口内）；`rel + k × loopTicks >= clip.lengthTicks` 的副本不产生。
  - 副本被截断为 0 长度（终点 `<=` 起点）时跳过。
  - `noteInstance` 分配顺序：`tracks` 数组顺序 → 每轨 `clips` 规范顺序 → **循环副本 k 升序 → 每个 k 内 `notes` 规范顺序**（`noteLess`，与 v0.6 之后的非循环顺序一致：k = 0 时与 v0.7.0 相同）→ 实际进入 `events` 的副本从 1 连续编号；控制事件不占号。
  - 非循环 clip（`loopEnabled == false`）与 v0.7.0 完全一致。
  - `RenderEvent` 不新增字段；`events` 仍按 `tick` → `kind` 数值 → `noteInstance` 稳定排序。
- 音频快照模型（`engine/include/daw/engine/render_snapshot.hpp`）：
  - `struct AudioSourceBuffer { int sampleRate = 48000; std::size_t frameCount = 0; std::shared_ptr<const std::vector<float>> interleaved; };`（`interleaved` 长度 `frameCount × 2`，左右交错）。
  - `using AudioSourceTable = std::map<std::string, AudioSourceBuffer>;`
  - `struct RenderAudioSource { std::string id; int sampleRate = 48000; std::size_t frameCount = 0; std::shared_ptr<const std::vector<float>> interleaved; bool operator==(const RenderAudioSource&) const = default; };`
  - `struct RenderAudioClip { core::Tick startTick = 0; core::Tick lengthTicks = 0; std::size_t trackIndex = 0; std::size_t sourceIndex = 0; core::Tick sourceOffsetTicks = 0; double gain = 1.0; core::Tick fadeInTicks = 0; core::Tick fadeOutTicks = 0; bool loopEnabled = false; core::Tick loopTicks = 0; bool operator==(const RenderAudioClip&) const = default; };`
  - `RenderTrack` 在末尾追加 `int samplerSourceIndex = -1;`（`-1` 非采样器；否则为 `audioSources` 下标；`operator==` 仍为 default；`RenderTrack{}` 与既有聚合初始化继续合法）。
  - `RenderSnapshot` 增加 `std::vector<RenderAudioSource> audioSources;`（只含被引用源，按 ID 字典序升序）与 `std::vector<RenderAudioClip> audioClips;`（按 `tracks` 顺序 → 每轨 `clips` 规范顺序）。
  - `RenderSnapshot buildRenderSnapshot(const core::Project& project, const AudioSourceTable& audio);`；既有 `buildRenderSnapshot(const core::Project& project)` 行为：工程不含 audio clip 且不含 `builtin.sampler` 轨道时与 v0.7.0 完全一致（`audioSources`/`audioClips` 为空、所有 `samplerSourceIndex == -1`）；工程含 audio clip 或 `builtin.sampler` 轨道时抛 `std::invalid_argument("render snapshot: audio data is required for '<sourceId>'")`（取第一个被引用源，按 tracks → clips 顺序查找）。
  - 带数据表的重载校验：每个被引用源（audio clip 的 `sourceId`、sampler 轨道 `instrument.preset`）在表中存在（缺报 `render snapshot: audio data is missing for '<sourceId>'`）；`buffer.sampleRate == source.sampleRate`、`buffer.frameCount == source.frameCount`、`buffer.interleaved != nullptr` 且 `size() == frameCount × 2`（不符报 `render snapshot: audio data for '<sourceId>' does not match the project`）；`source.sampleRate` 在 1..0x7FFFFFFF 且 `source.channels == 2`（报 `render snapshot: audio source '<id>' has invalid sample rate` / `render snapshot: audio source '<id>' channels must be 2`）；audio clip 的 `sourceId` 不存在的报错与 `validateProject` 一致。
  - `RenderSnapshot.endTick` 修订（v0.8.0 起）：进入 `events` 的事件与 `audioClips` 中 `lengthTicks > 0` 的 clip 的 `startTick + lengthTicks` 两者的最大值；都没有时 0。零长度音频 clip 不影响 `endTick`。`ClickTrack::prepare` 用 `endTick` 决定拍点范围（v0.4 FR-6），因此纯音频工程开启节拍器时 click 范围延伸到最后一个音频 clip 末端；`totalFrames` 不受 `endTick` 影响。
  - `RenderAudioSource`/`RenderAudioClip` 提供默认 `operator==`（`RenderAudioSource` 的 `shared_ptr` 按存储指针比较；测试用字段逐一断言，不依赖整结构相等）；`RenderSnapshot`/`RenderTrack` 不提供 `operator==`。`engine/include/daw/engine/render_snapshot.hpp` 增加 `#include <map>` 与 `<memory>`。
- `Renderer` 音频播放（`engine/src/renderer.cpp`）：
  - 时间换算口径（FR-3 与 14.3）：`framesForTick(值)` 取「从 tick 0 起经过 `值` 个 tick 的帧数」；`startFrame = framesForTick(startTick)`、`endFrame = framesForTick(startTick + lengthTicks)`（clip 窗口绝对位置）；`sourceOffsetFrame = framesForTick(sourceOffsetTicks)`、`fadeInFrames = framesForTick(fadeInTicks)`、`fadeOutFrames = framesForTick(fadeOutTicks)`、`loopFrames = framesForTick(loopTicks)`。
  - `prepare` 校验（失败保留旧的 prepared 状态）：`audioClips` 的 `trackIndex < tracks.size()`（`RenderSnapshot: audio clip track index out of range`）、`sourceIndex < audioSources.size()`（`RenderSnapshot: audio clip source index out of range`）、源 `sampleRate == config.sampleRate`（`std::invalid_argument("RenderSnapshot: audio source '<id>' sample rate must match the render sample rate")`）；`interleaved` 非空且 `size() == frameCount × 2`（`RenderSnapshot: audio source '<id>' data size mismatch`）；`samplerSourceIndex >= -1 && < audioSources.size()`（越界 `RenderSnapshot: sampler source index out of range`）；`gain` 有限且非负（`RenderSnapshot: audio clip gain out of range`）；`startTick`/`lengthTicks`/`sourceOffsetTicks`/`fadeInTicks`/`fadeOutTicks`/`loopTicks` 非负（`RenderSnapshot: audio clip field out of range`）且 `startTick + lengthTicks` 不溢出 `int64`（`RenderSnapshot: audio clip field out of range`）；手构快照 `loopEnabled && loopTicks == 0` 合法并按非循环播放（`loopFrames = 0`）。
  - 音频 clip 每采样点（在 `renderBlock` 中按绝对样本位置 `s` 求值）：`t = s − startFrame`；若 `t < 0 || t >= endFrame − startFrame` 不贡献；否则 `L = endFrame − startFrame`、`srcPos = sourceOffsetFrame + (loopEnabled && loopFrames > 0 ? t % loopFrames : t)`；`srcPos >= frameCount` 时贡献 0，否则左 = `interleaved[2 × srcPos]`、右 = `interleaved[2 × srcPos + 1]`（**不插值**：`srcPos` 为整数）；乘 `gain × fadeIn(t) × fadeOut(t)`，其中淡入因子 `fadeInFrames == 0 || t >= fadeInFrames ? 1.0 : double(t) / fadeInFrames`，淡出因子 `fadeOutFrames == 0 || L − 1 − t >= fadeOutFrames ? 1.0 : double(L − t) / fadeOutFrames`（`L − 1 − t < fadeOutFrames` 蕴含 `L − t <= fadeOutFrames`，所以淡出因子在 `[0, 1]` 内，不会大于 1；两段重叠时相乘）；结果左乘 `trackLeft_`、右乘 `trackRight_` 加入轨道的 `trackLeft_`/`trackRight_` 累加器；**不乘 `channelGain_`**。`audible == false` 时贡献 0（仍参与总帧数与 `endTick`）。
  - 采样器（`Track.instrument.id == "builtin.sampler"`，`samplerSourceIndex >= 0`）：`NoteOn` 占用 `Voice` 池空闲槽（满则 `ignoredNoteOns_ += 1`），初始化 `position = 0.0`、`step = 2^((pitch − 60) / 12)`；每采样点：`i = floor(position)`，`frameCount == 0 || i >= frameCount` → voice 失活、输出 0；否则 `j = min(i + 1, frameCount − 1)`、`frac = position − i`，`left = buf[2i] + (buf[2j] − buf[2i]) × frac`、`right = buf[2i + 1] + (buf[2j + 1] − buf[2i + 1]) × frac`，各乘 `amplitude = velocity / 127 × 0.1`，再乘 `trackMix.left/right × channelGain_[channel]` 加入轨道累加器；`position += step × bendRatio_[channel]`（每采样点推进，Pitch Bend 生效）；无 ADSR、无低通；`NoteOff` 直接失活（踏板按下时 `sustained` 标记、抬起时失活）；`totalFrames` 的 `hasRelease`/`lastRelease` 规则对采样器轨道同样生效（`releaseSamples = 0`）。
  - 混音顺序：每采样点 ① 事件（合成器与采样器）→ ② 通道增益平滑 → ③ 轨道当前增益 → ④ `voices_` 池下标升序（合成器与采样器各按池槽顺序）→ ⑤ `audioClips_` 按快照顺序 → ⑥ 轨道按 `trackIndex` 升序求和写出。输出不 clamp（同 v0.3.0）。
  - 总帧数：既有 `hasRelease`/`lastRelease` 结果与「所有 `lengthTicks > 0` 的 audio clip 的 `endFrame`」取最大值；两者都没有时 0。音频 clip 不计踏板/释放；muted/solo 排除的轨道仍参与。
  - `locate(frame)`：清 voice、恢复通道状态同 v0.7.0；音频 clip 无状态（从绝对位置求值）；`locate` 后重放与离线切片逐样本一致（音频部分）。
  - `prepare` 之后 `renderBlock` 不分配、不加锁、不做 I/O；`audioClips_` 与音频缓冲在 `prepare` 中整理为固定结构；音频缓冲的指针只指向快照中 `audioSources[].interleaved` 的只读内容（由快照持有 `shared_ptr`，快照必须先于 `Renderer` 存活——与既有 `Renderer` 的「快照必须比 renderer 活得久」约定一致，`RenderProgram` 的成员顺序保证这一点）。
  - 实时与离线一致：`PlaybackSession`（`RenderProgram`）使用同一 `Renderer`；无循环/节拍器/定位时流式与 `renderOffline` 逐样本一致（含音频 clip 与采样器）。

验收：
- MIDI 循环：clip `[0, 1920)`、`loopTicks 480`、音符 `n`（相对 0，时长 200）→ 4 个副本（tick 0/480/960/1440），每个终点 `tick + 200`；音符时长 500 → 终点截到 `480/960/1440/1920`（前三个截到周期末，最后一个截到窗口末）；相对 tick 500（>= loopTicks）不播放；`lengthTicks` 不是 `loopTicks` 整数倍时最后一个副本截到窗口末；控制事件同理按周期重复；`noteInstance` 按 k 升序 → 音符规范顺序；非循环 clip 输出与 v0.7.0 逐字节一致；未校验工程的循环字段防御规则：`loopEnabled == true && loopTicks <= 0` 或 `loopEnabled == false && loopTicks != 0` 都按非循环（`loopEnabled == false`）展开、`buildRenderSnapshot` 不抛错（校验由 `validateProject` 负责）。
- 音频 clip：单 clip（源 4 帧，交错缓冲 `[1,1, 2,2, 3,3, 4,4]`，左右声道相同）、`startTick 0`、`lengthTicks` 覆盖 4 帧 → 输出逐样本等于源帧 × 轨道增益（左/右）；`sourceOffsetTicks` 跳过源帧；`gain` 缩放；淡入/淡出逐帧按公式（含 `fadeOutFrames > L` 时淡出因子在窗口内从 `L/fadeOutFrames` 递减、最大不超过 1；含 `fadeInFrames + fadeOutFrames > L` 的重叠相乘；含 `L − 1 − t < fadeOutFrames` 时淡出因子公式的逐帧值）；循环 `loopTicks` 回绕源位置；`srcPos >= frameCount` 输出 0；`lengthTicks == 0` 不贡献、不影响 `endTick`/总帧数；多 clip 同轨按累加；muted/solo 排除；不乘通道增益（同通道 CC7 不影响音频 clip）；`locate` 后与切片一致；block size 32/64/512 逐样本一致；两次渲染逐字节一致；`prepare` 校验（采样率不符、数据大小不符、越界、负值）；失败保留旧状态。
- 采样器：根音 60 1:1 回放（输出 = 源帧 × amplitude × 轨道/通道增益）；pitch 72 步长 2（隔帧取，插值）；pitch 48 步长 0.5（`frac 0.5` 插值）；pitch bend 影响步长；`NoteOff` 立即失活；`srcPos` 超出 `frameCount` 失活；无 ADSR/无低通；64 voice 共享池；`totalFrames` 规则；block size 与确定性。
- 混合：MIDI 合成器 + 采样器 + 音频 clip 同轨/跨轨同时渲染按混音顺序叠加，与手算一致；无音频工程输出与 v0.7.0 逐字节一致。
- `buildRenderSnapshot(project)`（无表）对含音频的工程抛 `render snapshot: audio data is required for '<id>'`；带表重载校验缺源/数据不匹配/采样率非法。
- `endTick`：只有音频 clip 时 = 最大 `startTick + lengthTicks`；同时有事件与音频 clip 时取两者最大值。

### FR-4 `io::WavReader`

- `io/include/daw/io/wav_reader.hpp`、`io/src/wav_reader.cpp`（加入 `daw_io` 源列表）：
  - `struct WavData { int sampleRate = 0; int channels = 2; std::size_t frameCount = 0; std::vector<float> interleaved; };`
  - `class WavParseError : public std::runtime_error`（消息以 `WAV: ` 开头）。
  - `class WavReader { public: static WavData parse(std::span<const std::uint8_t> bytes); static WavData readFile(const std::filesystem::path& path); };`
- 解析规则（与 `WavWriter` 输出对齐）：`RIFF` + 4 字节小端 size + `WAVE`；遍历子块（4 字节 ID、4 字节小端 size、size 字节数据、奇数 size 后 1 字节填充）：`fmt `（chunk size >= 16；`audioFormat == 1`、`channels == 2`、`sampleRate > 0`、`bitsPerSample == 16`、`blockAlign == 4`、`byteRate == sampleRate × 4` 不强制校验，只校验前四项）、`data`（`size % 4 == 0`，否则 `data chunk length is not a multiple of the frame size`）；未知块跳过；`fmt ` 与 `data` 都必须存在（缺报 `missing fmt chunk`/`missing data chunk`）；`data` 块在 `fmt ` 之前出现报 `data chunk before fmt chunk`；子块头/数据超出字节数报 `truncated chunk`；开头不是 `RIFF`/`WAVE` 报 `not a RIFF/WAVE file`（少于 12 字节同样）；`audioFormat != 1` 报 `unsupported audio format`；`bitsPerSample != 16` 报 `bitsPerSample must be 16`；`channels != 2` 报 `channels must be 2`；`sampleRate <= 0` 报 `sampleRate must be positive`；`RIFF` size 字段与实际可读长度不一致时以实际字节为准（能读到合法子块即成功）。
- 解码：小端有符号 16 位 `v` → `std::max(-1.0f, static_cast<float>(v) / 32767.0f)`；`frameCount = dataSize / 4`；`interleaved.size() == frameCount × 2`。
- `readFile`：`std::ifstream` 二进制读入全部字节后 `parse`；打不开报 `WavParseError("WAV: cannot open file: <path>")`（UTF-8 路径）。
- 验收：
  - `WavWriter::serialize` 写出的 PCM（含 0 帧、满幅 ±1、多帧）→ `WavReader::parse`：`sampleRate`/`channels`/`frameCount` 正确、解码值手算一致（`32767 → 1.0`、`-32767 → -1.0`、`0 → 0`、`16384 → 16384/32767`）；再 `WavWriter::serialize` 与原字节逐字节相等。
  - 跳过未知块（在 `fmt ` 前后各插一个未知块，含奇数 size 的填充字节）成功。
  - 错误（消息列表与检查顺序以 `docs/data-models.md` 14.4 为准）：非 RIFF/WAVE 或少于 12 字节（`not a RIFF/WAVE file`）、缺 `fmt `（`missing fmt chunk`）、缺 `data`（`missing data chunk`）、`data` 在 `fmt ` 前（`data chunk before fmt chunk`）、`fmt ` size 小于 16（`fmt chunk too small`）、`audioFormat` 非 1（`unsupported audio format`）、位深 8/24（`bitsPerSample must be 16`）、单声道（`channels must be 2`）、`sampleRate` 0（`sampleRate must be positive`）、`data` 长度非 4 倍数（`data chunk length is not a multiple of the frame size`）、块头/数据超出文件（`truncated chunk`）→ `WavParseError` 且 `what()` 以 `WAV: ` 开头并含对应消息。
  - `readFile` 读临时文件与不存在路径（`WAV: cannot open file: <path>`）。
  - 性能：1 秒 48kHz 立体声（192000 字节）解析 < 50ms（计时打印，宽松上界）。

### FR-5 CLI 接线

- `render`（`render <project.json> <out.wav>`）：读取工程后，对 `Project.audioSources` 每一项用 `WavReader::readFile` 读取（相对路径 `path` 相对于**工程文件所在目录**解析，绝对路径直接使用），按源 ID 构造 `AudioSourceTable` 传给 `buildRenderSnapshot(project, table)`；WAV 的 `sampleRate`/`frameCount` 与 `AudioSource` 记录的 `sampleRate`/`frameCount` 不符时 `buildRenderSnapshot` 抛 `render snapshot: audio data for '<id>' does not match the project`（CLI 输出 `error: ...` 退出 1）；读取失败 `error: WAV: ...` 退出 1；不再引用任何源的源不读（`buildRenderSnapshot` 会忽略）。无 `audioSources` 的工程行为不变（不读文件）。
- `play` 与 `session` 的 `play`/播放中快照更新（`refreshSnapshot`）：同样构造 `AudioSourceTable` 后调用 `buildRenderSnapshot(project, table)`；`play` 成功时与 `render` 相同规则解析相对路径（`play` 有工程路径）；`session` 的相对路径**相对于进程当前工作目录**解析（`runSession(Editor&, ...)` 不接收工程路径，会话层不改变这一事实；绝对路径直接使用）；`refreshSnapshot` 失败时仍输出 `error: snapshot: <message>`（既有行为，消息内保留 `WAV: ` 前缀的原文）。
- 新增 CLI 命令入口不新增（`add_audio_source` 经 `edit`/`session batch`）。
- 验收：
  - 写一个 WAV（`WavWriter::save`，例如 4 帧常数样本），在工程 JSON 的 `audioSources` 以相对文件名引用，`render` 输出该源（`frames=` 与 WAV 样本按 FR-3 断言）；`play`/`session play` 在 FakeDevice 下测试路径可用（音频数据被读入并能 `playing: frames=`；`session` 测试用绝对路径或把进程工作目录设到 WAV 所在目录）。
  - 源文件缺失：`render`/`play` 退出 1，stderr 含 `error: WAV: cannot open file:`；源元数据不匹配：退出 1，stderr 含 `does not match the project`；`session play` 失败输出 `error: WAV: cannot open file:`（不置 `active`）；播放中 `batch` 触发 `refreshSnapshot` 读源失败输出 `error: snapshot: WAV: ...`（不更新快照）。
  - 无音频源的工程：`render` 输出与 v0.7.0 相同。

### FR-6 兼容性与既有测试更新

- 无音频的工程（不含 `audioSources`、audio clip、`builtin.sampler`）：
  - `render` 输出 WAV 与 v0.7.0 逐字节一致；`buildRenderSnapshot(project)` 快照与 v0.7.0 相同（`audioSources`/`audioClips` 空、`samplerSourceIndex == -1`）；
  - `play`/`session` 行为不变；`show`/`notes`/`controls`/`automation`/`summary`/`showLine` 输出不变；
  - `edit` 保存的 JSON 文本版本号变为 4、`audioSources` 空数组、每个 clip 追加 8 个新字段（值默认）；`midi2json`/`json2midi` 输出 v4 JSON。
- 既有测试中只允许以下因 schema v4、`sourceVersion`、迁移提示文本与 clip JSON 形状必须更新的改动（除上列条目外，既有断言不改并通过）：
  1. `tests/io/project_json_test.cpp`：`v2Header`/`v2Track`/`v2Clip` helper 与作为当前格式的夹具 `version: 3` 改 `version: 4`（`v2JsonFieldOrderIsFixed` 前缀加 `"audioSources": [\n  ],\n` 且 `pos("markers") < pos("audioSources") < pos("tracks")`；clip 键序断言在 `controlEvents` 后加 8 个新字段的顺序断言；`v2JsonRoundTrips*` 的 `sourceVersion == ProjectJson::kVersion` 自动随常量；`v2JsonRejectsEnvelopeErrors` 的未知版本行改 `version: 5`、其余保持；`v2JsonRejectsTimelineErrors` 的 `head` 改 `version: 4`；`v1MigrationMarksOnlyV1AndRoundTripsAsV3` 中 `"version": 3,` 改 4）；`Clip{...}` 聚合初始化因新字段带默认值不需要改；`v2JsonAcceptsOmittedKeySignaturesAndUnknownFields` 的夹具 `version: 3` 改 4。
  2. `tests/io/project_json_v3_test.cpp`：该文件用当前格式文档测 v0.7.0 的 markers 行为，当前格式变为 v4 后：`v3Doc` 改为输出 `"version":4`（可改名 `v4Doc`），夹具中 clip 不存在（文件内 tracks 基本为空），无需加新字段；`projectV3VersionConstantsMatch` 的 `kVersion == 3`/`kProjectVersion == 3` 改 4；所有作为当前格式的 `"version": 3,` 文本断言改 4 并在 `markers` 后加空 `"audioSources": [
  ],
` 的断言；`projectV3WritesDataModelExampleText`/`projectV3RoundTrips*` 的期望文本在 `markers` 与 `tracks` 之间加空 `audioSources`；`projectRejectsUnsupportedAndMalformedVersions` 里 `version: 4` 改为未知版本 `version: 5`（`version: 0` 不变）；v2/v1 分支用例的 `"version": 3,` 改 `"version": 4,`；原本以 `version: 3` 为输入的用例改作 v3→v4 迁移（`sourceVersion == 3`、输出 v4），或与 `tests/io/project_json_v4_test.cpp` 的新迁移用例合并；`tests/io/project_json_v4_test.cpp` 必须覆盖 v3→v4（见上）。
  3. `tests/io/roundtrip_test.cpp`：`"version": 3,` 断言改 4。
  4. `tests/io/roundtrip_migration_test.cpp`：断言文本随 `serialize` 变（无硬编码版本号，仅 `sourceVersion == 1` 不变）。
  5. `tests/io/query_json_test.cpp`：`QueryJson::track`/`clip`/`tracks` 的逐字符期望字符串在每个 clip 的 `controlEvents` 之后加 8 个新字段（`"kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0`，即 `"controlEvents":[...]` 之后、`}` 之前）；`list_tracks`/`get_track`/`get_clip` 相关期望同；`queryJsonEmptyContainers` 的 `track` 期望串同步。
  6. `tests/io/command_json_test.cpp`：`queryJsonShowLineAndStructuredResults` 中 `QueryJson::track(...)`/`QueryJson::clip(...)` 的逐字符期望串同第 5 条在 `controlEvents` 之后加 8 个新字段；`ProjectSummary{960, 0, 0, 0, 0}` 位置式聚合初始化因 `audioSources` 在末尾带默认值继续合法。
  7. `tests/cli_test.cpp`：`kMigrationNotice` 改 `to version 4`；所有硬编码 `from version 1 to version 3`/`from version 2 to version 3` 改 `to version 4`；`"version": 3,` 文本断言（`midi2json`、`v2Text`、`saved`、`firstText`）改 `"version": 4,`；`kQueryClipC2Json`/`kQueryClipC10Json`/`kAllEightQueryOutput` 的 clip 期望在 `controlEvents` 之后加 8 个新字段；`kMigrationNotice` 的精确比较自动更新。
  8. `tests/acceptance/acceptance_test.cpp`：`kCanonicalV2`/`kEmptyV2`/`kBaseV2`/`kMigrationV3`/`kMarkersV3` 与 `v2Project`/`v2Clip` helper 改 `version: 4`、`markers` 后加空 `"audioSources": [\n  ],\n`、每个 clip 在 `controlEvents` 之后加 8 个新字段（文本夹具与 `v2Clip` helper 都要改；`topKeys` 列表在 `"markers"` 与 `"tracks"` 之间加 `"audioSources"` 共 10 项）；`value("version", -1), 3` 的断言改 4；迁移提示 `to version 3` 改 `to version 4`；未知版本 `version: 4` 改 5（`v0.7.0 version 4` 用例、`unknown version 4`、`unsupported version 4` 用例、`render` 的 `project["version"] = 4` 等）；`v2Doc["version"] = 2` 保持不变；`all31` 保持 31 op；`FR-3 shape` 的 clip 键列表加 8 个新字段（顺序断言）；`testV07ListMarkersQueryOp` 的 9-op 查询逐字符期望输出（含 3 个 clip 的 `list_tracks`/`get_track`/`get_clip`）在每个 clip 的 `controlEvents` 之后加 8 个新字段。
- 新增测试：
  - `tests/core/audio_clip_test.cpp`：`ClipKind`/`AudioSource` 模型、`s` 前缀 ID、`validateProject` 全部新错误（逐条断言消息与路径）、`sortProject` 不改变 `audioSources` 顺序、`add_audio_source`/`remove_audio_source`/`add_audio_clip`/`set_audio_clip`/`set_clip_loop`（含 undo/redo、计数、createdIds、错误、批量回滚、被引用源的删除拒绝）、既有命令对 audio clip 的允许/拒绝、`listAudioSources`/`findAudioSource`、1000 audio clip 的 `validateProject` 与序列化计时（100ms 上界，打印）。
  - `tests/io/project_json_v4_test.cpp`：v4 往返与文本（clip 键序、8 字段、`audioSources` 键序与空写法）、省略与未知字段、v3→v4/v2→v4/v1→v4 迁移（`sourceVersion` 3/2/1、默认值、空 `audioSources`）、v4 拒绝（FR-1 列表逐条 `ProjectJsonError` 完整消息含路径）、版本 0/5/非整数/缺失、`audioSources` 与 clip 新字段的类型错、1000 clip 序列化计时。
  - `tests/io/wav_reader_test.cpp`：FR-4 验收。
  - `tests/engine/render_snapshot_audio_test.cpp`：MIDI 循环展开（FR-3 验收）、`audioSources`/`audioClips`/`samplerSourceIndex`、`endTick`、无表重载抛错、带表重载校验、只含被引用源、按 ID 字典序。
  - `tests/engine/renderer_audio_test.cpp`：FR-3 的音频 clip 与采样器渲染、混音顺序、总帧数、`locate`、block size、确定性、`prepare` 校验、`PlaybackSession` 流式=离线一致（含音频 clip 与采样器，FakeDevice 或直接 `render`）。
  - `tests/io/command_json_test.cpp` 追加 5 个新 op（`commandJsonParsesAllFortyTwoOps` 保留原 37 op 用例）与解析/执行一致性、缺字段/类型错；`tests/io/query_json_test.cpp` 追加 `audioSources`/`list_audio_sources` 与 clip 新字段；`tests/cli_test.cpp` 追加音频相关 CLI 用例。
- 独立黑盒验收套件（`tests/acceptance/acceptance_test.cpp`）：更新到 v0.8.0（上述夹具/版本/迁移/clip 键列表更新 + v0.8.0 用例：`add_audio_source`/`add_audio_clip`/`set_audio_clip`/`set_clip_loop` 经 `edit`、`list_audio_sources`、`get_clip` 新字段、v3→v4 迁移提示、`render` 含音频 clip 的 WAV 帧数；采样器 `builtin.sampler` 的 `render` 帧数与输出）；检查数在验收 issue 的 PR 中记录，最终以 release PR 的运行结果为准。

验收：
- 无音频的工程：`render` 输出 WAV 与 v0.7.0 逐字节一致（对照一个既有夹具，如 `kBaseV2` 的等价 v4 文本与 v3 文本的渲染结果）；`show`/`notes`/`controls`/`query` 既有 op 输出与 v0.7.0 相同（除 clip JSON 新字段）。
- 既有断言除上列条目外未修改并通过；`ctest --preset dev` 全绿。

## 非功能需求

- NFR-1 确定性：MIDI 循环展开与 `noteInstance` 顺序只由输入与 `loopTicks` 决定；音频 clip 每帧输出只由绝对样本位置与快照数据决定（不依赖块大小、不累积状态）；采样器每帧只由绝对样本位置、voice 状态与源数据决定；同输入同配置两次渲染逐字节一致。
- NFR-2 跨平台：Windows MinGW 与 Linux CI 都通过；不新增依赖、`core`/`engine` 不使用平台 API；`std::shared_ptr`/`std::map` 为标准库。
- NFR-3 测试：每条 FR 验收有自动化测试；独立黑盒验收套件更新到 v0.8.0 并全过（检查数在验收 PR 中记录）。
- NFR-4 依赖：不新增第三方依赖（`WavReader` 手写 RIFF 解析）。
- NFR-5 性能：`Renderer::prepare` 对 100 秒 48kHz 音频源（约 480 万帧）的校验与表构建 < 100ms（计时打印，宽松上界）；`renderBlock` 对 8 轨含 2 个音频 clip + 1 采样器轨的工程单块开销与无音频工程相比不超过 2 倍（计时打印，不做失败断言）；`validateProject` 与 `serialize` 对 1000 个 audio clip 的工程 < 100ms。
- NFR-6 错误处理：命令参数非法抛 `CommandError` 且整批无副作用；JSON 层错误分别抛 `ProjectJsonError`/`CommandJsonError`/`QueryJsonError`/`WavParseError`；`buildRenderSnapshot` 缺数据/数据不匹配抛 `std::invalid_argument`；`Renderer::prepare` 校验失败抛 `std::invalid_argument` 且保留旧状态；保存失败不留半成品（沿用临时文件替换）。

## 约束与假设

- 音频 clip 1:1 回放（源采样率必须等于渲染采样率）；采样器根音固定 MIDI 60，步长 `2^((pitch − 60) / 12)`，线性插值，无 ADSR/滤波；`builtin.sampler` 的 `preset` 是 `audioSources` 的源 ID。
- 音频 clip 的帧换算（`sourceOffsetFrame`/`fadeInFrames`/`fadeOutFrames`/`loopFrames`）统一用 `TempoMap::framesForTick(值)`（从 tick 0 起经过该 tick 数的帧数）；clip 窗口两端用绝对位置 `framesForTick(startTick)`/`framesForTick(startTick + lengthTicks)`。单 tempo 工程中二者一致；多 tempo 工程中它们是相对 tick 0 的固定时长（与 ticks 域的 MIDI 循环在 tempo 变化点可能有少量帧差）。这是有意的口径（纯函数、可手算）。
- MIDI clip 循环周期 `loopTicks` 只从 clip 自身起点对齐（相对 tick 0）；相对 tick `>= loopTicks` 的内容不播放；非循环 clip 行为不变。
- 音频 clip 不参与通道状态（CC7/CC11/CC64/Pitch Bend 只作用于音符 voice，包括采样器 voice）；轨道 gain/pan/automation/mute/solo 对两者都生效。
- 音频源路径相对工程 JSON 文件目录解析（绝对路径直接用）；`core` 不读文件、不校验文件存在；`engine` 不碰文件系统。
- `daw.project` v4 只在 v3 基础上增加 `audioSources` 与 clip 的 8 个新字段；旧版本加载器读到 `version: 4` 报 `unsupported version 4`。
- 不改 `session` 行协议与 `help` 固定文本；不改 `show` 行与 `get_project_summary` 的字段（不含 audioSources 计数）；不改 `platform`。
- 既有 37 个命令与既有 9 个查询 op 的输出形状除 clip 新字段外不变；新增内容只做增量；audio clip 的校验/命令拒绝规则以 14.1 与 FR-1/FR-2 为准。
- 音频 clip 的 8 个新字段在 `daw.project` v4 与 `QueryJson` 输出中总是出现（默认值也写）；v3 文档迁移后 clip 的新字段为默认值、`audioSources` 为空。
- 流式磁盘读取与时间拉伸/变调为后续版本范围（ADR-0007 决策 1）；SMF 导入导出不含音频 clip。

---

# 需求文档：效果与插件（v0.9.0）

- 状态：已实现并发布（v0.9.0，2026-12-29）；设计已确认（2026-12-29 冻结）
- 日期：2026-12-29
- 设计依据：`docs/decisions/0008-effects-decisions.md`、`docs/data-models.md` 第 15 节。

本节术语：效果（effect，挂在轨道插入链上的音频处理器实例，`Effect { id, kind, enabled, parameters }`）、效果种类（`EffectKind`：`eq`/`compressor`/`delay`/`reverb`）、效果参数（effect parameter，`{ name, value }` 表；每种效果有固定的一组命名参数，见 15.2）、插入链（insert chain：`Track.effects` 有序数组，按数组顺序逐级处理，第 0 个最先处理）、旁路（bypass：`enabled == false` 的效果在链中直接跳过、输入原样输出）、post-fader（轨道增益/声像/automation 与通道增益之后的位置）、双二阶滤波器（biquad，RBJ Audio EQ Cookbook 形式的二阶 IIR 滤波器）、峰值压缩器（peak compressor，以立体声峰值检测的压缩器）、环形缓冲（ring buffer，延迟与混响用的固定容量循环写入缓冲）、comb 与 allpass（混响中的梳状滤波器与全通滤波器）、latency（效果引入的处理延迟，v0.9.0 四种内置效果均为 0）、schema 版本（`daw.project` 顶层的 `version` 字段，v0.9.0 从 4 升为 5）。

## 目标

完成路线图阶段 7「效果与插件」的 v0.9.0 范围：给 `Track` 增加有序的效果插入链（`Effect { id, kind, enabled, parameters }`，4 种内置效果 `eq`/`compressor`/`delay`/`reverb`），把 `daw.project` 升到 schema v5 与 v1–v4 自动迁移，补上效果编辑命令（`add_effect`/`remove_effect`/`set_effect_enabled`/`set_effect_param`/`move_effect`）与命令 JSON（47 个 op），让 `RenderSnapshot` 携带效果并把 4 个内置效果的 DSP 在 `Renderer` 中按轨道插入链渲染（离线与实时一致、无效果工程与 v0.8.0 逐字节一致）。发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象推迟到后续版本（见非目标与 ADR-0008 决策 1）。

## 范围

### 做（v0.9.0）

- `core`：`EffectKind`（`eq`/`compressor`/`delay`/`reverb`）、`EffectParameter { name, value }`、`Effect { id, kind, enabled, parameters }`、`IdKind::Effect = 'f'`、`Track.effects`（顺序即链顺序，不排序）；每种效果的参数表（名称、默认值、范围见 15.2）与 `validateProject` 校验。
- `core`：5 个新命令 `add_effect`、`remove_effect`、`set_effect_enabled`、`set_effect_param`、`move_effect`（命令结构体、`apply` 重载、`EditCommand` 变体）；`CommandResult` 增加 `affectedEffects` 字段；`remove_track` 把被删轨道上的效果计入 `affectedEffects`。
- `io`：`daw.project` version 5（Track 在 `instrument` 与 `clips` 之间增加 `effects` 数组，总是写出）；v1–v4 自动迁移到 v5（Track 无 `effects` → 空数组）；只写 v5；`kProjectVersion = 5`、`ProjectJson::kVersion = 5`；CLI 迁移提示 `note: migrated project from version <源版本> to version 5`。
- `io`：命令 JSON 解析 5 个新 op（共 47 个）；`QueryJson::track`/`tracks`（含 `daw.query` 的 `get_track`/`list_tracks`）的 Track 对象增加 `effects` 数组（键序在 `instrument` 之后、`clips` 之前）；不新增查询 op（仍 10 个）；`summary`/`showLine` 不加效果计数。
- `engine`：`RenderTrack.effects`（`std::vector<core::Effect>`，拷贝）与 `buildRenderSnapshot` 校验；新 `engine/include/daw/engine/effects.hpp`、`engine/src/effects.cpp`（4 个效果的参数结构与逐采样点处理、状态重置）；`Renderer`：`prepare` 预计算系数、预分配状态（不按参数动态分配）、`locate` 复位效果状态、每采样点按 `trackIndex` 升序应用每轨效果链（post-fader，在按轨道求和之前）、无效果轨道恒等变换（无效果工程与 v0.8.0 逐字节一致）。
- 测试：新增 `tests/core/effect_test.cpp`、`tests/io/project_json_v5_test.cpp`、`tests/engine/render_snapshot_effects_test.cpp`、`tests/engine/renderer_effects_test.cpp`；更新既有 schema/迁移/Track 文本断言（清单见 FR-4）；独立黑盒验收套件更新到 v0.9.0。

### 不做（v0.9.0 非目标）

- **发送/返回与总线**、**轨道分组**：与混音图改造一起留到 v0.10.0（ADR-0008 决策 1）；`Track.route` 仍固定 `"master"`。
- **延迟补偿**：4 个内置效果均为零延迟（`latencyFrames = 0`），不实现延迟补偿（留到 v0.10.0 与总线/宿主一起设计）。
- **插件宿主抽象**、第三方插件加载/扫描/授权：留到后续版本（ADR-0008 决策 1）；仓库边界外。
- 效果参数 automation（`AutomationLane.parameter` 仍只允许 `gain`/`pan`）；效果尾音延长 `totalFrames`；效果链作用于 master；效果在 `show`/`session` 新行；`get_project_summary`/`showLine` 加效果计数；新查询 op。
- 新效果种类（失真、合唱、镶边等）与效果预设/工厂预设；效果参数单位换算/显示名（参数只用 `name` 与数值）。
- 不改 `engine` 的既有合成器/采样器/音频 clip 算法与 `platform`；不改无效果工程的渲染输出。

## 功能需求

### FR-1 效果模型与 `daw.project` v5

- `core/include/daw/core/document.hpp`：
  - `enum class EffectKind { Eq, Compressor, Delay, Reverb };`；`effectKindName(EffectKind) -> std::string_view`（`"eq"`/`"compressor"`/`"delay"`/`"reverb"`）；`parseEffectKind(std::string_view) -> std::optional<EffectKind>`（其他输入返回 `std::nullopt`）。
  - `struct EffectParameter { std::string name; double value = 0.0; bool operator==(const EffectParameter&) const = default; };`
  - `struct Effect { std::string id; EffectKind kind = EffectKind::Eq; bool enabled = true; std::vector<EffectParameter> parameters; bool operator==(const Effect&) const = default; };`
  - `IdKind` 增加 `Effect = 'f'`。
  - `Track` 在 `automation` 之后追加 `std::vector<Effect> effects;`（带默认值，既有聚合初始化继续合法；`Track.effects` 顺序即插入链顺序，`sortProject` 不排序它）。
  - 参数表（每种 `kind` 的固定参数名、默认值、范围；`parameters` 必须按 `name` 字符串字典序严格升序、刚好包含该 `kind` 的全部参数名、每个值有限且在范围内；`effectParameterSpecs(EffectKind)` 或等价内部表供校验与命令默认值使用）：

    | `kind` | 参数（按 `name` 字典序） | 默认 | 范围 | 含义 |
    |---|---|---|---|---|
    | `eq` | `highFreqHz` | 6000 | 1000..16000 | 高架中心频率（Hz） |
    | | `highGainDb` | 0 | -18..18 | 高架增益（dB） |
    | | `lowFreqHz` | 120 | 20..2000 | 低架中心频率（Hz） |
    | | `lowGainDb` | 0 | -18..18 | 低架增益（dB） |
    | | `midFreqHz` | 1000 | 100..10000 | 峰值中心频率（Hz） |
    | | `midGainDb` | 0 | -18..18 | 峰值增益（dB） |
    | | `midQ` | 0.70710678 | 0.1..10 | 峰值 Q（只影响峰值频段） |
    | `compressor` | `attackMs` | 10 | 0.1..1000 | 起音时间（毫秒） |
    | | `makeupGainDb` | 0 | 0..24 | 补偿增益（dB） |
    | | `ratio` | 4 | 1..20 | 压缩比（`ratio == 1` 不压缩） |
    | | `releaseMs` | 100 | 1..5000 | 释放时间（毫秒） |
    | | `thresholdDb` | -18 | -60..0 | 阈值（dB） |
    | `delay` | `delayMs` | 250 | 1..2000 | 延迟时间（毫秒） |
    | | `feedback` | 0.3 | 0..0.95 | 反馈量 |
    | | `mix` | 0.5 | 0..1 | 湿声比例（0 干声、1 湿声） |
    | `reverb` | `damping` | 0.2 | 0..0.9 | 高频阻尼（comb 反馈中的低通系数） |
    | | `mix` | 0.33 | 0..1 | 湿声比例 |
    | | `roomSize` | 0.5 | 0..0.98 | 房间大小（comb 反馈基数） |
    | | `width` | 1.0 | 0..1 | 立体声宽度（1 全立体声、0 左右相同） |
- `validateProject`（路径 `/tracks/<ti>/effects/<ei>/...`）：校验规则、错误消息与**唯一规范顺序**见 `docs/data-models.md` 15.1 的 1–4 步（1 `checkId(effect.id, IdKind::Effect, base + "/id")`；2 逐参数先名字有效性 `effect parameter '<name>' is not valid for <kind>` 再数值 `must be finite`/`out of range <min>..<max>`；3 重复 `is duplicated` 与未排序 `effect parameters must be sorted by name`；4 缺失 `effect parameter '<name>' is missing`）。`checkTrack` 内 `effects` 排在 `instrument` 之后、`clips` 之前。`Track.effects` 不要求按 ID 或任何顺序排序（链顺序即数组顺序）。
- `daw.project` version 5：
  - Track 对象键序：`id`、`name`、`channel`、`gain`、`pan`、`mute`、`solo`、`route`、`instrument`、`effects`、`clips`、`automation`；`effects` 总是写出：空数组 `"effects": [],`（与 `clips` 空数组写法一致）；非空时每个效果一个对象（缩进 8 空格开始）：
    ```text
            {
              "id": "f12",
              "kind": "eq",
              "enabled": true,
              "parameters": [
                { "name": "highFreqHz", "value": 6000.0 },
                { "name": "highGainDb", "value": 0.0 }
              ]
            }
    ```
    参数顺序即 `name` 字典序；`value` 用 `formatNumber`（最短往返形式）写出；`enabled` 写 `true`/`false`；`kind` 写 `"eq"`/`"compressor"`/`"delay"`/`"reverb"`。
  - 顶层字段顺序与 v4 相同（`audioSources` 仍在 `markers` 与 `tracks` 之间）；clip 8 个新字段与 `controlEvents` 行保持 v4 写法。
  - 解析（v5）：Track 的 `effects` 可省略（等价空数组）；存在时必须是数组（`tracks[<ti>].effects must be an array`）、元素必须是对象（`tracks[<ti>].effects[<ei>] must be an object`），元素字段 `id`/`kind`/`enabled`/`parameters` 全部必填：`id` 字符串（`...effects[<ei>].id must be a string`，缺失同）；`kind` 字符串且为四个枚举之一（非字符串报 `...effects[<ei>].kind must be a string`；字符串但不在四个枚举中报 `...effects[<ei>].kind is not a known effect kind: <kind>`）；`enabled` 布尔（`...enabled must be a boolean`）；`parameters` 数组（`...parameters must be an array`），元素是对象（`...parameters[<pi>] must be an object`），`name` 字符串（`...name must be a string`，缺失同）、`value` 有限数（`...value must be a number` / `must be a finite number`）；未知字段忽略；解析后统一 `validateProject` 校验 ID、参数集合/顺序/范围。
  - 解析（v1–v4）：Track 解析**不**读 `effects`（旧文档中若带 `effects` 字段按未知字段丢弃、迁移后为空数组）；其余按各自版本规则；全部读入后只调用一次 `validateProject`（沿用 v0.8.0 的推迟校验：v1 走 `migrateV1` 后校验；v2/v3/v4 各自解析完、补默认值后校验一次）。
  - 加载器分支：`version == 5` → `parseV5`（`sourceVersion = 5`）；`version == 4` → `parseV4`（Track 无 `effects`，`sourceVersion = 4`）；`version == 3/2/1` → 既有版本分支，`sourceVersion = 3/2/1`；其他 → `unsupported version N`。只写 v5。
  - `LoadResult::sourceVersion` 仍为读入的 `version`（1..5）；`kProjectVersion = 5`、`ProjectJson::kVersion = 5`；CLI 迁移提示 `note: migrated project from version <源版本> to version 5`。

验收：
- 含 0/1/多效果（不同 kind、多参数）的 Track 的 Project 往返：`serialize` → `read` 逐字段相等、再次 `serialize` 文本相同；Track 键序 `instrument` → `effects` → `clips`；空 `effects` 写 `"effects": [],`；效果对象键序 `id`/`kind`/`enabled`/`parameters`，参数键序 `name`/`value` 且按 `name` 字典序、`value` 用最短往返形式；`effects` 顺序（链顺序）保持不被排序。
- v4 输入（无 `effects`）加载成功：`sourceVersion == 4`、`effects` 为空、`serialize` 输出 `"version": 5` 与空 `effects`；v4 Track 若带 `effects` 字段被丢弃、`effects` 为空；v3/v2/v1 迁移到 v5（`sourceVersion` 3/2/1、ID 分配顺序不变、`nextId` 不变）。
- v5 拒绝：`effects` 非数组/元素非对象、`kind` 非法或非字符串、`enabled` 非布尔、`parameters` 非数组/元素非对象/`name` 非字符串/`value` 非数或非有限、`id` 为空/非法/序号重复、参数缺少/多出/重复/未排序/越界（逐条断言 `ProjectJsonError` 完整消息含 `tracks[<ti>].effects[<ei>]...` 或校验路径 `at /tracks/<ti>/effects/<ei>/...`）。
- `effects` 可省略（等价空数组）；未知字段、未知效果/参数对象字段被接受。
- `version` 为 0、6、非整数、缺失报错（`unsupported version 0`/`unsupported version 6`）。
- CLI：v1/v2/v3/v4 工程经 `show`/`edit`/`query` 输出对应迁移提示 `to version 5`（v4 输入为 `from version 4 to version 5`）；保存后再读无提示。
- `tests/core/effect_test.cpp` 覆盖 FR-1 全部校验消息与路径、`f` 前缀 ID、`nextId` 共享序号、`sortProject` 不排序 `effects`；`tests/io/project_json_v5_test.cpp` 覆盖 v5 读写/迁移/拒绝。

### FR-2 效果命令与查询

- 新命令（C++ 结构体与命令 JSON `args` 字段同名；`CommandResult` 增加 `std::size_t affectedEffects = 0;` 放在 `affectedAudioSources` 之后、`createdIds` 之前）：

| `op` | `args` | 新建 ID | 失败条件（除字段缺失/类型错外，抛 `CommandError`） |
|---|---|---|---|
| `add_effect` | `{trackId, kind, parameters?}`（`kind` 为 `"eq"`/`"compressor"`/`"delay"`/`"reverb"`；`parameters` 省略时用该 `kind` 的默认参数表全部默认值；给出时必须是 `{name, value}` 对象数组，值覆盖默认值——缺的参数取默认；同一 `name` 出现多次时按数组顺序后者覆盖前者；多出/未知参数名报错；结果 `parameters` 按 `name` 字典序排好） | Effect（`f`） | track 不存在（`track '<id>' does not exist`）；`kind` 非法（`unknown effect kind '<kind>'`）；`parameters` 中未知参数名（`effect parameter '<name>' is not valid for <kind>`）或值非有限/越界（`effect parameter '<name>' must be finite`/`effect parameter '<name>' out of range <min>..<max>`） |
| `remove_effect` | `{effectId}` | — | 效果不存在（`effect '<id>' does not exist`） |
| `set_effect_enabled` | `{effectId, enabled}` | — | 效果不存在（`effect '<id>' does not exist`） |
| `set_effect_param` | `{effectId, name, value}` | — | 效果不存在；`name` 不是该效果的参数（`effect parameter '<name>' is not valid for <kind>`）；`value` 非有限或越界（同上两条消息） |
| `move_effect` | `{effectId, index}`（`n` = 该轨 `effects` 的现有个数（移动前）；`index` 取 `0..n-1`；语义：把该效果从当前位置移除后插入到下标 `index`；`index == n-1` 等价于移到链尾；`index` 等于原下标时数组不变且计 1；例：3 个效果 `[a,b,c]`，`move_effect(a, 2)` → `[b,c,a]`，`move_effect(c, 0)` → `[c,a,b]`） | — | 效果不存在（`effect '<id>' does not exist`）；`index` 不在 `0..n-1`（`effect index out of range 0..<n-1>`，`<n-1>` 为 `n−1`） |

- 计数：`add_effect` → `createdIds` 追加新 `f` ID、`affectedEffects += 1`、新效果追加到该轨 `effects` 末尾（链尾）；`remove_effect`/`set_effect_enabled`/`set_effect_param`/`move_effect` → `affectedEffects += 1`；`set_effect_enabled` 设同一个值也计 1；`set_effect_param` 设成同一个值也计 1；`move_effect` 移到当前位置也计 1；`add_effect`/`remove_effect`/`move_effect` 后 `sortProject` 不动 `effects`（链顺序是语义）。
- 效果参数表（`effects` 的参数默认值与范围）在 `core` 暴露为可查询的常量函数（例如 `const std::vector<EffectParameterSpec>& effectParameterSpecs(EffectKind)`，`struct EffectParameterSpec { std::string_view name; double defaultValue; double minValue; double maxValue; }`），供 `add_effect` 默认值、`validateProject` 与 `set_effect_param` 共用；`test_effect` 等测试可直接引用。
- 既有命令：`remove_track` 把被删轨道上的效果数量计入 `affectedEffects`；`add_track` 不接受effects（新轨 `effects` 为空）；`move_clip`/`resize_clip`/`remove_clip`/`set_track_*` 不受影响；`split_clip`/`merge_clips` 不影响效果链（效果属于 Track 而非 clip）。
- 查询：`QueryJson::track`/`tracks`（以及 `daw.query` 的 `get_track`/`list_tracks`）的 Track 对象在 `instrument` 之后、`clips` 之前输出 `effects` 数组：空数组 `[]`；每个效果紧凑 JSON 为 `{"id":"f12","kind":"eq","enabled":true,"parameters":[{"name":"highFreqHz","value":6000.0},...]}`（参数按键序 `name`、`value`，`value` 用 nlohmann 默认最短形式）；`QueryJson::summary`/`showLine`/`get_project_summary` 字段不变；不新增查询 op（仍 10 个查询 op）；`QueryJson::clip` 不变；`core::query` 不新增函数（效果随 Track 返回）。
- 命令 JSON：`isKnownOp` 增加 5 个 op（共 47 个）；`add_effect` 需 `trackId` 字符串、`kind` 字符串，可选 `parameters` 数组（每项对象，`name` 字符串、`value` 数字；非对象/非数组报 `CommandJsonError`）；`remove_effect` 需 `effectId` 字符串；`set_effect_enabled` 需 `effectId` 字符串、`enabled` 布尔；`set_effect_param` 需 `effectId` 字符串、`name` 字符串、`value` 数字；`move_effect` 需 `effectId` 字符串、`index` 整数。未知 args 字段忽略。
- CLI：新命令经 `edit`/`session batch` 自动可用；`show` 行、`session status`、`session` 行协议与 `help` 不变。

验收：
- `add_effect` 用默认参数分配 `f` ID 并追加到链尾（`createdIds`、`affectedEffects`）；给出部分参数时其余取默认；未知参数名/越界/非有限值报错；未知 track/kind 报错。
- `set_effect_param` 改一个参数（只改该参数、其它不变，`parameters` 顺序不变）；`set_effect_enabled` 切换旁路；`move_effect` 前移/后移/原地；`remove_effect` 删除；每个命令 undo/redo 往返；失败批次不改状态、`version` 不变。
- `remove_track` 的 `affectedEffects` 计数；`add_track` 新轨 `effects` 空。
- 命令 JSON 5 个新 op 解析与直接 C++ 执行一致；缺字段/类型错 `CommandJsonError`；`commandJsonParsesAllFortySevenOps`（原 42 op 用例保留）。
- `QueryJson::track`/`tracks`/`get_track`/`list_tracks` 输出含 `effects`（键序 `instrument` → `effects` → `clips`），逐字符断言；`summary`/`showLine` 不变；`list_audio_sources` 等既有 op 不变。
- CLI：`edit` 执行 `add_effect`/`set_effect_param` 后 `query` 的 `get_track` 输出效果；`session` 的 `batch` 同。

### FR-3 效果渲染（`RenderSnapshot` 与 `Renderer`）

- `engine/include/daw/engine/render_snapshot.hpp`：`RenderTrack` 末尾追加 `std::vector<core::Effect> effects;`（在 `samplerSourceIndex` 之后；带默认值，`RenderTrack{}` 与既有聚合初始化继续合法；`operator==` 仍 `= default`）。`buildRenderSnapshot(project)` 与 `buildRenderSnapshot(project, table)` 都把 `track.effects` 拷贝进 `RenderTrack.effects`；对每个效果的校验与 `validateProject` 同一套规则（按 `tracks` 顺序、每轨 `effects` 顺序），不通过抛 `std::invalid_argument("render snapshot: effect '<id>' ...")`（消息形式：`render snapshot: effect '<id>' has invalid parameters` 用于集合/顺序/未知参数名；`render snapshot: effect '<id>' parameter '<name>' is out of range` 用于越界/非有限；`render snapshot: effect '<id>' has unknown kind` 不可能由 `core::EffectKind` 手构触达则不加）。未知 `kind` 枚举值在 `core` 中不可能出现（强类型枚举），只在 `Renderer::prepare` 做 `static_cast` 范围防御。
- `engine/include/daw/engine/effects.hpp` 与 `engine/src/effects.cpp`：效果的准备后模型（内部）与逐采样点处理。`struct PreparedEffect { const core::Effect* effect = nullptr; EffectKind kind; bool enabled; /* 按 kind 联合的系数与状态 */ }` 或等价设计；状态在 `prepare` 中按 `RenderConfig.sampleRate` 预计算/预分配，**`renderBlock` 与 `process` 不分配、不加锁、不做 I/O、不抛异常**。环形缓冲在 `prepare` 中按最大参数容量预分配：`delay` 每声道 `maxFrames = max(1, ceil(2.0 × sampleRate))` 帧（`delayMs` 上限 2000 ms = 2.0 s）；`reverb` 的 comb/allpass 长度按 15.3 的帧数表 ×（`sampleRate / 44100`）缩放并取 `max(1, floor(...))`，右声道用 +23 帧的基础长度。`prepare` 校验每个效果的参数表（集合/顺序/值范围）；失败保留旧的 prepared 状态。
- 每采样点顺序（在 v0.8.0 ①–⑥ 之后）：现有 ①事件 → ②通道增益平滑 → ③轨道当前增益 → ④`voices_` 池 → ⑤`audioClips_` → ⑥得到 `trackLeft_[t]`/`trackRight_[t]`（每轨）→ **⑦ 每轨效果链**：对 `t = 0..tracks-1` 升序，取 `(inL, inR) = (trackLeft_[t], trackRight_[t])`，按 `track.effects` 数组顺序处理：`enabled == false` 跳过（原样传递）；`enabled == true` 按该效果种类的状态机把 `(inL, inR)` 变为 `(outL, outR)` 作为下一个效果的输入，最终写回 `(trackLeft_[t], trackRight_[t])` → ⑧ 按 `trackIndex` 升序求和写出 master（与既有相同）。无效果轨道的 `(L, R)` 不变（恒等）。
- 四个效果的精确算法（逐采样点；输入 `(xL, xR)`、输出 `(yL, yR)`；系数在 `prepare` 计算一次；所有状态初值为 0，除非注明；运算全部用 `double`，公式逐项按书写顺序求值）——与 `docs/data-models.md` 15.3 的伪代码一致：
  - **`eq`**：三个 RBJ biquad 串联：低架（`lowFreqHz`、`lowGainDb`）→ 峰值（`midFreqHz`、`midGainDb`、`midQ`）→ 高架（`highFreqHz`、`highGainDb`）。每段是直接 I 型：`y[n] = b0·x[n] + b1·x[n−1] + b2·x[n−2] − a1·y[n−1] − a2·y[n−2]`（系数已除以 `a0` 归一化），每声道保存 `x1, x2, y1, y2`（三段各自保存，初值 0）。系数：`A = 10^(gainDb/40)`、`w0 = 2π·freqHz/Fs`、`c = cos(w0)`、`s = sin(w0)`；低架（架斜率 `S = 1`，`alpha = s/2·√2`）：`b0 = A[(A+1) − (A−1)c + 2√A·alpha]`、`b1 = 2A[(A−1) − (A+1)c]`、`b2 = A[(A+1) − (A−1)c − 2√A·alpha]`、`a0 = (A+1) + (A−1)c + 2√A·alpha`、`a1 = −2[(A−1) + (A+1)c]`、`a2 = (A+1) + (A−1)c − 2√A·alpha`；高架：`b0 = A[(A+1) + (A−1)c + 2√A·alpha]`、`b1 = −2A[(A−1) + (A+1)c]`、`b2 = A[(A+1) + (A−1)c − 2√A·alpha]`、`a0 = (A+1) − (A−1)c + 2√A·alpha`、`a1 = 2[(A−1) − (A+1)c]`、`a2 = (A+1) − (A−1)c − 2√A·alpha`；峰值（`alpha = s/(2·Q)`、`Q = midQ`）：`b0 = 1 + alpha·A`、`b1 = −2c`、`b2 = 1 − alpha·A`、`a0 = 1 + alpha/A`、`a1 = −2c`、`a2 = 1 − alpha/A`。三段输出依次传入下一段；`gainDb = 0` 的架与 `midGainDb = 0` 的峰值段系数为恒等（`b0/a0 = 1`、其余 0，输出等于输入）。
  - **`compressor`**：每采样点：`peak = max(|xL|, |xR|)`；`peakDb = 20·log10(max(peak, 1e-9))`；`over = peakDb − thresholdDb`；`targetDb = over > 0 ? −over·(1 − 1/ratio) : 0`（`ratio == 1` 时恒 0）；`attackCoef = exp(−1/(attackMs·0.001·Fs))`、`releaseCoef = exp(−1/(releaseMs·0.001·Fs))`；`gainDb = targetDb + coef·(gainDb − targetDb)`，其中 `coef = (targetDb < gainDb) ? attackCoef : releaseCoef`（差值 `gainDb − targetDb` 为负时用 `attackCoef`）；`g = 10^((gainDb + makeupGainDb)/20)`；`yL = xL·g`、`yR = xR·g`。`gainDb` 初值 0（dB）。
  - **`delay`**：每声道独立的环形缓冲（容量 `maxFrames`）、写指针 `w`（初值 0）、延迟帧数 `D = clamp(llround(delayMs·0.001·Fs), 1, maxFrames)`（`delayMs ∈ 1..2000` 保证 `1 ≤ D ≤ maxFrames`）；每采样点：读下标 `r = (w + maxFrames − D) % maxFrames`；`wet = buf[r]`；`y = (1 − mix)·x + mix·wet`；`buf[w] = x + feedback·wet`；`w = (w + 1) % maxFrames`。左右声道各用自己的缓冲与写指针。
  - **`reverb`**（Freeverb 风格）：每声道 4 个并联 comb（长度 `L_i = max(1, floor(base_i·Fs/44100))`，`base = {1116, 1188, 1277, 1356}`；右声道用 `base_i + 23`）与 2 个串联 allpass（`base = {556, 441}`，右声道同样 +23）。`roomFeedback = 0.7 + 0.28·roomSize`。输入 `inL = xL·0.015`、`inR = xR·0.015`。每个 comb（每声道 4 个，各自有缓冲 `buf`、写/读指针 `idx`（初值 0）与低通状态 `store`（初值 0））：`out = buf[idx]`；`store = out·(1 − damping) + store·damping`；`buf[idx] = in + store·roomFeedback`；`idx = (idx + 1) % L`；comb 输出累加 `sum += out`。`sum` 作为第一个 allpass 的输入，两个 allpass 串联：每个 allpass（缓冲 `buf`、指针 `idx`、长度 `L`）：`bufout = buf[idx]`；`out = −in + bufout`；`buf[idx] = in + bufout·0.5`；`idx = (idx + 1) % L`；`in = out`；串联后的输出为 `wetL`（左声道）、`wetR`（右声道）。宽度混合：`wet1 = width/2 + 0.5`、`wet2 = (1 − width)/2`；`outL = wet1·wetL + wet2·wetR`、`outR = wet1·wetR + wet2·wetL`。最终 `yL = (1 − mix)·xL + mix·outL`、`yR = (1 − mix)·xR + mix·outR`。左右声道的 comb/allpass 各自的缓冲与状态独立。
- `locate(frame)`：既有清 voice、恢复通道状态不变；**新增**把所有效果的状态复位到初值（EQ 历史 0、压缩器 `gainDb = 0`、延迟/混响缓冲全 0 与写/读指针 0）；不追尾音、不重建缓冲；`locate` 后重放的输出等于离线从该位置（若效果状态为初值，即按「从头开始」语义）重放的效果部分——测试以「`locate(0)` 与从头渲染逐字节一致」「`locate(f)` 之后运行到末尾与同一配置从头开始、对效果部分按初值推进的参考实现一致」断言。① 与 v0.8.0 的 `locate` 语义（定位立即截断、不追音）保持一致：效果状态同样清空。
- `RenderConfig`/`Renderer` 公开 API 不变；新增的行为全部在既有 `prepare`/`renderBlock`/`locate` 内；无效果工程输出与 v0.8.0 逐字节一致（`RenderTrack.effects` 空时轨道效果链不执行或恒等，求和顺序不变）。
- `PlaybackSession` 复用同一 `Renderer`：无循环/节拍器/定位时流式与 `renderOffline` 逐样本一致（含效果）；`updateSnapshot` 切换后新程序 `locate(position)` 复位效果状态；循环回绕的 `locate(loop.startFrame)` 同样复位效果状态（与既有效果状态清空语义一致）。

验收：
- EQ：`lowGainDb = highGainDb = midGainDb = 0` 时按恒等段规则整条 EQ 精确旁通（输出逐位等于输入）；每个频段的增益/频率在手工构造的测试信号上与 15.3 的参考公式逐样本一致（用直接 I 型实现的手算对照，非零增益段）；`enabled == false` 时旁路（输出等于输入）。
- 压缩器：输入恒定幅度 0.5（`peakDb = -6.02 dB`）且 `thresholdDb = -18`、`ratio = 4` 时稳态 `gainDb = -(−6.02 + 18)·(1 − 0.25) = -8.98 dB`（手算依据 15.3）；`ratio = 1` 恒不压缩；`makeupGainDb` 只乘输出；起音/释放系数随 `attackMs`/`releaseMs` 与采样率变化；左右声道共享同一 `gainDb`。
- 延迟：冲激输入下 `delayMs` 对应的延迟帧数 `D = llround(delayMs·0.001·sampleRate)`；`mix = 0` 输出干声、`mix = 1` 输出湿声；`feedback` 形成逐步衰减的回声；左右声道独立；`delayMs` 在范围内（1..2000 ms）的边界值不越界。
- 混响：冲激输入下冲激响应按 15.3 的 comb/allpass 结构逐样本与手算参考一致；`mix`/`roomSize`/`damping`/`width` 各自的作用；`width = 0` 左右相同、`width = 1` 左右有差异；缓冲全 0 时零输入输出零。
- 链顺序：同轨两个效果（如 `delay` → `compress`）与反序结果不同且各与手算一致；`enabled == false` 的效果在链中跳过；`move_effect` 后渲染结果随新顺序改变。
- 位置：效果在轨道增益/声像/automation/通道增益之后（post-fader）：轨道 `gain 0.5` 时压缩器输入按 0.5 缩放后的峰值触发；效果不影响其他轨道；master 无效果。
- `locate`：`locate(0)` 后重新渲染与从头渲染逐字节一致（效果状态复位）；`locate(f)` 后从 `f` 起的输出与参考一致；`PlaybackSession` 循环回绕/定位后与离线从头渲染对应片段一致（按复位语义）；block size 32/64/512 逐样本一致；两次渲染逐字节一致。
- `buildRenderSnapshot`/`Renderer::prepare` 校验：非法效果参数按 `docs/data-models.md` 15.5 的消息与顺序（名字无效/重复/未排序/缺失 → `... has invalid parameters`；值非有限或越界 → `... parameter '<name>' is out of range`，引擎层不区分非有限与越界；`prepare` 另有 `has unknown kind`）分别由快照构建抛 `render snapshot: effect '<id>' ...`、`prepare` 抛 `RenderSnapshot: effect '<id>' ...` 再防御一次（失败保留旧的 prepared 状态；效果校验在既有音频校验之后、状态修改之前）。
- 无效果工程输出与 v0.8.0 逐字节一致；`tests/engine/render_snapshot_effects_test.cpp` 与 `tests/engine/renderer_effects_test.cpp` 覆盖以上全部条目。

### FR-4 兼容性与既有测试更新

- 无效果工程（无任何 `effects`）：
  - `render` 输出 WAV 与 v0.8.0 逐字节一致；`buildRenderSnapshot(project)` 快照中 `RenderTrack.effects` 为空（其余字段与 v0.8.0 相同）；
  - `play`/`session` 行为不变；`show`/`notes`/`controls`/`automation`/`summary`/`showLine` 输出不变；
  - `edit` 保存的 JSON 文本版本号变为 5、每条 Track 在 `instrument` 之后有 `"effects": [],`；`midi2json`/`json2midi` 输出 v5 JSON；
  - `query` 的 `get_track`/`list_tracks` 输出中 Track 增加 `"effects":[]`。
- 既有测试中只允许以下因 schema v5、`sourceVersion`、迁移提示文本与 Track JSON 形状必须更新的改动（除上列条目外，既有断言不改并通过）：
  1. `tests/io/project_json_test.cpp`：当前格式夹具 `version: 4` 改 5；`v2JsonFieldOrderIsFixed` 的 Track 前缀在 `instrument` 后加 `"effects": [],` 且键序断言 `instrument` < `effects` < `clips`；`v2JsonRejectsEnvelopeErrors` 的未知版本行 `version: 5` 改 6（若已有）；`v2JsonRejectsTimelineErrors` 的 `head` 改 `version: 5`；`v2JsonAcceptsOmittedKeySignaturesAndUnknownFields` 的夹具改 5（可带一个 `effects` 未知字段验证忽略）；`v1MigrationMarksOnlyV1AndRoundTripsAsV3` 中 `"version": 4,` 改 5 并加 `"effects": [],` 断言；其它以当前格式出现的 `version: 4` 夹具与 `"version": 4,` 文本断言同步改 5；`LoadResult::sourceVersion == ProjectJson::kVersion` 自动随常量。
  2. `tests/io/project_json_v3_test.cpp`：`v3Doc` 的 `"version": 4` 改 5（该文件只有 `v3Doc`，无 `v4Doc`）；`projectV3VersionConstantsMatch` 的 `kVersion == 4`/`kProjectVersion == 4` 改 5；八处 `"version": 4,` 文本断言改 `"version": 5,`；`projectV3ReportsTrackErrorsBeforeMarkerErrors` 的 Track 精确子串在 `instrument` 之后加 `"effects": [],`（按实际 `formatProject` 输出）；`projectRejectsUnsupportedAndMalformedVersions` 的 `version: 5` 改 6（`version: 0` 不变）；原 `version: 3` 为输入的用例仍是 v3→v5 迁移（`sourceVersion == 3`，输出 v5）；v2/v1 分支用例的 `"version": 4,` 断言改 `"version": 5,`。
  3. `tests/io/project_json_v4_test.cpp`：`projectV4VersionConstantsMatch`（约 109–112 行）`kProjectVersion == 4`/`ProjectJson::kVersion == 4`/`LoadResult{}.sourceVersion == 4` 改 5；`projectV4AcceptsOmittedAudioSourcesAndClipFields`（约 263 行）与 `projectV3InputMigratesToV4`（约 331 行）的 `loaded.sourceVersion == 4` 改 5（或该夹具保留 `version: 4` 作为 v4→v5 迁移输入并断言 `sourceVersion == 4`、输出 `"version": 5,`，二者择一并在 `project_json_v5_test.cpp` 覆盖 v4→v5）；`"version": 4,` 输出文本断言（约 122/223/317–321/336–337/352–354）改 `"version": 5,` 并加空 `"effects": [],`；`projectV4RejectsUnsupportedVersions`（约 372 行）的未知版本 5 改 6。
  4. `tests/io/roundtrip_test.cpp`：`"version": 4,` 断言改 5。
  5. `tests/io/query_json_test.cpp`：`QueryJson::track`/`tracks` 的逐字符期望在 `"instrument":{...}` 之后、`"clips"` 之前加 `"effects":[]`（含 `queryJsonEmptyContainers` 的 `track` 期望串：`...,"instrument":{...},"effects":[],"clips":[],...`）。
  6. `tests/io/command_json_test.cpp`：`queryJsonShowLineAndStructuredResults` 的 `QueryJson::track(...)` 逐字符期望同加 `"effects":[]`。
  7. `tests/cli_test.cpp`：`kMigrationNotice`（约 198 行）、约 314 行的内联迁移提示、`v2Notice`（约 569 行）改 `to version 5`；`"version": 4,` 文本断言（`midi2json`、`v2Text`、`saved`、`firstText` 等）改 `"version": 5,`；`kQueryTrackT1Json`/`kQueryTrackT9Json` 的 Track 期望在 `"instrument":{...}` 之后加 `"effects":[]`（`kAllEightQueryOutput` 由它们拼成随之生效）；`version: 9` 的未知版本用例保持不变（无 `v4`/`unsupported version` 用例需要改）。
  8. `tests/acceptance/acceptance_test.cpp`：按 FR-4 第 1–7 条的同类规则更新（具体条目：文本夹具 `kCanonicalV2`/`kEmptyV2`/`kBaseV2`/`kMigrationV3`/`kMarkersV3` 改 `"version": 5,`，其中 `kCanonicalV2`/`kBaseV2`/`kMigrationV3` 的每个 Track 在 `"instrument"` 行后加 `"effects": [],`（`kEmptyV2`/`kMarkersV3` 无 Track 只改版本行）；`v2Project` 与 `v4AudioProject` helper 的 `project["version"]` 改 5；`value("version", -1), 4` 的断言（FR-3 shape、FR-6 roundtrip、FR-7 migration、FR-5 edit、FR-8 real file、FR-8 stability、v0.7.0 roundtrip / v2 migrated output、v0.8.0 roundtrip 等）改 5；Track 键列表加 `"effects"`（`"instrument"` 与 `"clips"` 之间）并改 Track 键数 11→12；`query` 的 Track 输出（含 `testV07ListMarkersQueryOp` 的 9-op 逐字符期望的 3 处 Track、`kAllEightQueryOutput` 对应处）加 `"effects":[]`；迁移提示 `to version 4` 全部改 `to version 5`；未知版本 `version: 5` 改 6（`unsupported version 5` 的 v1 校验表条目与 `unknown version 5`、`testV07UnsupportedVersion5`（改名 version 6）、`render` 的 `project["version"] = 5` 用例）；`to version 4`/`"version": 4,` 的文本断言按实际输出改为 `to version 5`/`"version": 5,`）；v0.9.0 新用例见下条。
- 新增测试：
  - `tests/core/effect_test.cpp`：`EffectKind`/`effectKindName`/`parseEffectKind`、`EffectParameter`/`Effect` 默认值与相等、`IdKind::Effect = 'f'`、`f` 与其它类型共享序号、`effectParameterSpecs` 表（每个 kind 的名称/默认值/范围）、`validateProject` 全部新错误（逐条断言消息与路径）、`effects` 顺序不被 `sortProject` 排序。
  - `tests/io/project_json_v5_test.cpp`：v5 文本（Track 键序、`"effects": [],`、效果对象与参数文本、`formatNumber` 值）、往返、省略/未知字段、v4→v5/v3→v5/v2→v5/v1→v5 迁移（`sourceVersion`、Track 无 `effects`、旧文档带的 `effects` 被丢弃）、v5 拒绝（逐条）、版本 0/6/非整数/缺失、1000 个效果序列化计时。
  - `tests/engine/render_snapshot_effects_test.cpp`：`RenderTrack.effects` 拷贝、校验消息、与 `validateProject` 一致的参数规则。
  - `tests/engine/renderer_effects_test.cpp`：FR-3 验收全部条目。
  - `tests/io/command_json_test.cpp` 追加 5 个新 op 的解析/执行一致性、缺字段/类型错、`commandJsonParsesAllFortySevenOps`（保留 42 op 用例）；`tests/io/query_json_test.cpp` 追加 Track 含 `effects` 的逐字符断言与 `list_tracks`/`get_track`；`tests/cli_test.cpp` 追加 `edit`/`session batch` 效果命令与 `query` 用例。
- 独立黑盒验收套件（`tests/acceptance/acceptance_test.cpp`）：更新到 v0.9.0（FR-4 第 8 条 + v0.9.0 用例：`add_effect`/`set_effect_param`/`set_effect_enabled`/`move_effect`/`remove_effect` 经 `edit` 与错误、`get_track`/`list_tracks` 输出 `effects`、v4→v5 迁移提示、含 `delay` 与 `eq` 的 `render` 输出 WAV 与干声不同且 `enabled:false` 等于干声）；检查数在验收 issue 的 PR 中记录，最终以 release PR 的运行结果为准。

验收：
- 无效果工程：`render` 输出 WAV 与 v0.8.0 逐字节一致；`show`/`notes`/`controls`/`query` 既有 op 输出与 v0.8.0 相同（除 Track JSON 的 `"effects":[]` 与 schema 版本号）。
- 既有断言除上列条目外未修改并通过；`ctest --preset dev` 全绿。

## 非功能需求

- NFR-1 确定性：同一快照与 `RenderConfig` 两次渲染逐字节一致（含效果）；不同 `blockSize`（32/64/512）逐样本一致；效果公式按 15.3 的固定运算顺序（每声道独立、左右同乘压缩增益），不含随机数或依赖块大小的状态。
- NFR-2 跨平台：Windows MinGW 与 Linux CI 都通过；不新增依赖（DSP 手写，只用 `<cmath>` 等标准库）；`core`/`engine` 不使用平台 API。
- NFR-3 测试：每条 FR 验收有自动化测试；独立黑盒验收套件更新到 v0.9.0 并全过（检查数在验收 PR 中记录）。
- NFR-4 依赖：不新增第三方依赖；不引入插件/宿主 SDK。
- NFR-5 性能：实时路径 `renderBlock`（含效果链）不分配、不加锁、不做 I/O；预分配在 `prepare` 中完成（延迟/混响环形缓冲按最大参数容量分配）；60 秒 8 轨 1000 音符工程离线渲染加 4 种效果仍在 5 秒内（沿用 v0.3.0 预算，计时打印）；`prepare` 对 1000 个效果轨道的工程准备 < 100ms（计时打印，宽松上界）。
- NFR-6 错误处理：命令参数非法抛 `CommandError` 且整批无副作用；JSON 层错误分别抛 `ProjectJsonError`/`CommandJsonError`/`QueryJsonError`；`buildRenderSnapshot` 对非法效果抛 `std::invalid_argument`；`Renderer::prepare` 校验失败抛 `std::invalid_argument` 且保留旧状态；保存失败不留半成品（沿用临时文件替换）。

## 约束与假设

- 效果链位于轨道（post-fader，含轨道 gain/pan/automation 与通道增益）之后、master 求和之前；master 与总线在 v0.9.0 没有效果链；效果不额外乘增益。
- 4 个内置效果零延迟（不实现延迟补偿），尾音不延长 `totalFrames`（在 `totalFrames` 处截断）；状态在 `prepare` 初始化、`locate`/循环回绕/快照切换时复位到初值（不追尾音）。
- 效果参数不支持 automation；参数在 `prepare` 时确定，渲染期间不变；参数值范围见 15.2，参数顺序按 `name` 字典序。
- `Track.effects` 是插入链顺序（数组顺序），不做排序；效果 ID 与其它对象共享全局 `nextId`。
- `daw.project` v5 只在 v4 基础上给 Track 增加 `effects`；旧版本加载器读到 `version: 5` 报 `unsupported version 5`。
- 不改 `show` 行、`get_project_summary` 字段、`session` 行协议与 `help`；不新增查询 op；不改 `platform`；不改 `Project` 中除 `Track.effects` 外的字段；不改插件宿主/总线/延迟补偿（后续版本）。
- 既有 42 个命令与既有 10 个查询 op 的输出除 Track JSON 增加 `effects` 外不变；新增内容只做增量。

---

# 需求文档：审计修复（v0.9.1）

- 状态：已实现并发布（v0.9.1，2026-12-30）；设计已确认（2026-12-30 冻结）
- 日期：2026-12-30
- 设计依据：`docs/decisions/0009-audit-fix-decisions.md`、`docs/data-models.md` 第 16 节。
- 来源：GitHub issue #111（代码审计，基于 `main` `9f9dde5`）。本版本**只修复「实现与已冻结文档不一致」**的问题（实现违反冻结文档写明的规则/承诺，或因冻结模型内部不一致而需要本版补规格并同步实现）；issue 中属于已冻结设计取舍、规格缺口、未实现功能与工程建议的条目只在本文档逐条回应，不在 v0.9.1 修改。

本节术语：契约违背（implementation contradicts a frozen contract，指实现行为与已冻结文档写明的规则/承诺不一致）、规格缺口（spec gap，冻结文档没有规定该行为，或两节冻结条款互相覆盖不全）、已冻结设计取舍（intentional design，冻结文档明确选择并写明理由的行为）、未实现（not implemented，数据结构已定义但冻结版本范围不含其语义/行为，属后续功能）、工程建议（engineering suggestion，不改变契约的正确性/性能/工程卫生建议）。

## 目标

修复 issue #111 中的 6 个问题：`PlaybackSession` 状态发布缺少 release/acquire 配对（契约违背）；`Renderer::prepare` 在抛错前已改写已准备状态（契约违背）；`validateProject` 允许同轨重复 `automation` lane（8.4 的「升序」未区分重复，而命令/查询/`Renderer` 对同 parameter 多 lane 行为不一致——本版在 16.3 补规格并修实现）；文件读写与 CLI 的目录路径处理不一致（读侧与 `cannot open file` 约定不符；写侧目标为空目录时可能被 `remove(path)` 删除——本版在 16.4 首次写入目录规则，并把 `WavWriter::save` 的既有实现行为推广到其余入口）；`WavWriter` 对过大 `sampleRate` 的 `byteRate` 计算回绕（契约违背）；CLI `play` 等待循环不观察 `device->running()`（契约违背）。不改变 `Project` JSON 格式、命令/查询接口与正常输入下的渲染结果。

## 范围

### 做（v0.9.1）

- `engine`：`PlaybackSession` 音频线程对 `playing_`/`finished_`/`positionFrames_`/`totalFrames_` 的写入改为 `release`（与既有 `acquire` getter 配对）。
- `engine`：`Renderer::prepare` 把全部可能抛出的准备工作改为先在局部对象中完成、全部成功后再一次提交；任何抛出（含 `std::bad_alloc`）后保留之前的 prepared 状态（未 prepare 时保持未 prepare）。
- `core`：`validateProject` 拒绝同一轨道中重复 `parameter` 的 `automation` lane（新错误消息 `automation parameter '<parameter>' is duplicated`）；`daw.project` 读取经同一校验拒绝。
- `io`/`cli`：`ProjectJson::save`、CLI `json2midi` 写出在目标为目录时报错、不删目录、不留 `.tmp`；`ProjectJson::loadFile`、`CommandJson::loadFile`、`SmfReader::readFile` 与 CLI `query` 读查询文件在路径为目录时报 `cannot open file: <path>`（与不存在时的消息一致）。
- `io`：`WavWriter` 校验 `sampleRate <= 0x3FFFFFFF`（保证 `byteRate = sampleRate × channels × 2` 在 `uint32_t` 内不回绕），超出抛 `std::invalid_argument("WavWriter: sampleRate exceeds 32-bit byteRate limit")`。
- `cli`：`play` 的等待循环同时观察 `device->running()`，设备线程退出（`running()` 为 false）时按播完路径停止会话与设备并返回 0；新增可测试入口 `daw::cli::runPlay(projectPath, hasSeconds, seconds, deviceFactory)`（与 v0.5 的 `runSession` 同类，供测试注入 `FakeDevice`；`run()` 的 `play` 分支使用 `createDefaultAudioDevice`）。
- 测试：新增 `tests/engine/renderer_prepare_exception_test.cpp`；扩展 `tests/allocation_hook.hpp` 与 `tests/engine/click_track_test.cpp` 的全局分配钩子以支持可控的分配失败；补充各模块回归测试（见各 FR 验收）；独立黑盒验收套件追加 v0.9.1 的可见行为检查（重复 automation lane 与目录路径错误）。
- 文档：`docs/data-models.md` 第 16 节逐项修订、`docs/decisions/0009-audit-fix-decisions.md`、`docs/backlog.md` v0.9.1 表、`docs/roadmap.md`、`CLAUDE.md`、`README.md` 同步。

### 不做（v0.9.1 非目标）

- 不改 `PlaybackSession` 循环区间的三个独立原子量与混合区间读取（`docs/data-models.md` 10.4 明示允许）；不改快照切换后 `positionFrames()` 不截断（v0.4.0 FR-7 明示）；不改 `render()` 请求标志的既有内存序。
- 不改 WASAPI 的 COM 公寓模型、混音格式限制（仍只支持 float32 双声道）；不实现 `Waveform` 的 `Triangle`/`Saw`/`Square` 合成（`docs/data-models.md` 9.5 的波形公式写为 `x = sin(phase) × envelope × amplitude`，v0.3.0 只内置 `default` 正弦预设，其余枚举值的语义未规定，属未实现功能）；不改 `renderBlock` 不校验 `span` 长度（9.5 写明调用方前置条件）；不改 `TempoMap::tickForSeconds` 对无穷大/超大秒数的行为（`tempo_map.hpp` 注明无穷大输入不支持）；不改 32 位目标下的 `size_t`/`uint64_t` 混用（冻结目标平台为 64 位 Linux CI 与 Windows MinGW）。
- 不改 `track.gain` 负值语义、automation 的 gain clamp、audio clip gain 禁负（8.3/9.5/14.1 冻结文本）；不改多 tempo 下 audio clip 时长口径（`docs/data-models.md` 14.3 规定的口径，`docs/requirements.md` v0.8.0 约束段说明是有意的口径）；不改 `fadeOut` 末帧公式（14.3 冻结公式）；不改 SMF 同 tick 导出优先级（8.6 冻结规则）；不改 `session` 相对路径按进程 CWD 解析、`startPlayback` 先建设备、`refreshSnapshot` 之后立即 `collectRetired()`（v0.8.0 FR-5 与 11.5 冻结顺序/规则）。
- 不处理 `split_clip`/`merge_clips` 与循环 MIDI clip 的组合（13.5 为 v0.7.0 条款、未随 v0.8.0 的循环字段修订，属规格缺口；待后续设计决策）。
- 不做性能优化（`WavReader`/`SmfReader` 逐字节读取、按 ID 线性查找音符、`formatNumber` 临时 JSON）；不改 CI（仍只跑 `ubuntu-latest`）；不添加 `LICENSE`；不重构三处原子写/读取的重复逻辑（只补目录保护与错误一致性）。
- 新增命令/查询/JSON 字段/渲染行为不变（正常输入输出逐字节不变）。

## 功能需求

### FR-1 `PlaybackSession` 状态发布的 release/acquire 配对

- 依据：`docs/data-models.md` 10.4 写明「`playing()`/`finished()`/`positionFrames()` 反映最近一次 `render` 之后的状态」「查询是原子读」；`docs/data-models.md` 16.1 明确内存序。实现中控制线程 getter 用 `std::memory_order_acquire`，但音频线程在 `render` 与构造函数对 `playing_`、`finished_`、`positionFrames_`、`totalFrames_` 的 store 是 `std::memory_order_relaxed`，不构成 happens-before。
- `engine/src/playback.cpp`：`render()` 内与构造函数对 `playing_`、`finished_`、`positionFrames_`、`totalFrames_` 的所有 `.store(...)` 改为 `std::memory_order_release`；`playing()`、`finished()`、`positionFrames()`、`totalFrames()` 保持 `acquire`。`sampleRate_` 构造后不变，保持原样。`playRequested_`/`stopRequested_`/`locateRequest_`/`loop*`/`metronome*` 的现有内存序不变。
- 不改变任何可观察的数值或时序行为（仅内存序）。
- 验收：
  - 所有对上述 4 个状态原子量的音频线程写入为 `release`（代码审查与 grep 核对 `playback.cpp` 中 `playing_`/`finished_`/`positionFrames_`/`totalFrames_` 的 `.store` 与 `.load` 配对）。
  - 既有 `tests/engine/playback_loop_switch_test.cpp`（含 `concurrentRenderLoopAndControlCallsSmoke`）与 `tests/engine/playback_session_test.cpp` 全部通过，输出与 v0.9.0 逐字节一致。

### FR-2 `Renderer::prepare` 强异常安全

- 依据：`engine/include/daw/engine/renderer.hpp` 注释「any throw leaves the previous prepared state untouched」；`docs/data-models.md` 14.6/15.5 与 `docs/requirements.md` v0.8.0 FR-3 / v0.9.0 FR-3 写明「失败保留旧的 prepared 状态」。
- `engine/src/renderer.cpp`：`prepare(config)` 中所有可能抛出的工作——参数校验、构造 `TempoMap`、构建 `trackParams_`/`trackMix_`、构建 `PreparedAudioClip` 表、构建 `EffectProcessor` 表、构建并稳定排序 `scheduled_`、追加兜底合成事件（含局部 `held` 向量）、计算 `totalFrames_`（含局部 `hasRelease`/`lastRelease`/`held` 向量）、构建 pedal/gain/bend 点表、分配 `trackLeft_`/`trackRight_`、拷贝 `tempoMap_`——全部先在局部对象（局部 vector/array 与局部标量）中完成；全部成功后才把这些结果以不抛出的移动/交换/赋值一次提交到 `Impl`（`sampleRate_`、`blockSize_`、`tempoMap_`、`prepared_`、`scheduled_`、`trackParams_`、`trackMix_`、`trackLeft_`、`trackRight_`、`voices_`、`eventCursor_`、`currentSample_`、`totalFrames_`、`ignoredNoteOns_`、`volume_`、`expression_`、`channelGainTarget_`、`channelGain_`、`gainSmoothing_`、`gainPoints_`、`pedalDown_`、`pedalPoints_`、`bendRatio_`、`bendPoints_`、`audioClips_`、`effects_`、`prepared_`）。
- 任何抛出（校验错误、`TempoMap` 构造、`EffectProcessor::prepare`、任意分配失败 `std::bad_alloc`）后，`Impl` 的全部已准备状态与 `positionFrames()`/`totalFrames()`/`renderBlock()` 输出保持调用前不变；此前从未成功 prepare 的 `Renderer` 在抛错后保持 `prepared_ == false`（`frameForTick` 仍抛 `std::logic_error`、`totalFrames() == 0`、`renderBlock` 返回 0）。公开 API、校验顺序与消息文本不变；成功后行为与 v0.9.0 逐字节一致。
- 测试设施：`tests/allocation_hook.hpp` 增加分配失败注入（`void failAllocationsAfter(std::size_t allowed) noexcept;` 与 `void clearAllocationFailure() noexcept;`）：启用后下一次分配起允许 `allowed` 次成功分配，第 `allowed+1` 次 `operator new` **在抛 `std::bad_alloc` 之前先清除注入开关**（避免异常展开路径上的分配再次抛错），然后抛出 `std::bad_alloc`；默认关闭、不影响既有分配计数断言。`tests/engine/click_track_test.cpp` 的全局 `operator new` 实现读取该开关并计数；既有断言不改。
- 新增 `tests/engine/renderer_prepare_exception_test.cpp`（加入 `tests/CMakeLists.txt`）：
  - 校验错误路径（非法 `RenderConfig`、非法快照事件/音频/效果）抛错后旧 prepared 状态与输出不变（含 `positionFrames()`/`totalFrames()` 不变）；
  - 分配失败路径：对含多轨/事件/音频 clip/效果的目标快照，逐次以 `allowed = 0,1,2,...` 注入失败，循环以某次 `prepare` 成功为终点（分配次数有限）；每次捕获 `std::bad_alloc` 后解除注入，断言 `positionFrames()`/`totalFrames()` 与后续 `renderBlock` 输出与此前成功状态连续渲染的控制组逐字节一致；每次失败的 `prepare` 都未部分提交；
  - 未 prepare 的 `Renderer` 首次 `prepare` 分配失败后仍处于未准备状态（`frameForTick` 抛 `std::logic_error`、`totalFrames() == 0`、`renderBlock` 返回 0）；
  - 分配计数钩子自检（注入失败确实让 `prepare` 抛 `bad_alloc` 且成功时注入解除）。

### FR-3 `validateProject` 拒绝重复 `automation` lane

- 依据：`docs/data-models.md` 8.4 只写「`automation` 按 `parameter` 升序」（同一措辞也用于允许重复键的 `notes`/`controlEvents`/`clips`），没有区分重复；而命令按 `parameter` 查找/删除 lane（`core/src/commands.cpp` 的 `add_automation_points`/`set_automation_point`/`remove_automation_lane`）、`core::findAutomationLane` 取首条（`core/src/query.cpp`）、`Renderer::makeTrackMix` 后条覆盖前条（`engine/src/renderer.cpp`）——对同 `parameter` 多 lane 的行为不一致。本版在 16.3 补规格（每个 `parameter` 至多一条、严格升序）并让 `validateProject` 落实。
- `core/src/document.cpp`：`Validator::checkTrack` 的 automation 循环中，对 `ai > 0`：若 `lane.parameter == track.automation[ai - 1].parameter` → 添加错误 `automation parameter '<parameter>' is duplicated at /tracks/<ti>/automation/<ai>`（`<parameter>` 为相等的那条参数名，`<ai>` 为后出现 lane 的下标）；否则若 `lane.parameter < track.automation[ai - 1].parameter` → 保持原消息 `automation must be sorted by parameter at /tracks/<ti>/automation/<ai>`。检查位置不变（在 `checkAutomationLane(lane, laneBase)` 之前，与既有一致）；`automationLaneLess`/`sortAutomation` 不变。
- 影响：`daw.project` 读取（v1–v5 所有版本经 `validateProject`）拒绝重复 lane；`validateProject` 的该错误进入首条错误消息。
- 验收：
  - `tests/core/document_test.cpp` 新增：同轨两条 `gain` lane（或两条 `pan`）→ `validateProject` 包含 `automation parameter 'gain' is duplicated at /tracks/0/automation/1`；`gain` 后 `pan` 合法；`pan` 后 `gain` → `automation must be sorted by parameter at /tracks/0/automation/1`；三条 `gain` 报两条重复（下标 1、2）。
  - `tests/io/project_json_test.cpp` 新增：含重复 `gain` lane 的 v2/v5 JSON 读取抛 `ProjectJsonError`，消息以 `Project JSON: automation parameter 'gain' is duplicated at /tracks/0/automation/1` 开头；既有 `v2JsonRejectsInvalidAutomation` 与 `v2JsonRejectsUnsortedArraysOnLoad` 断言保持通过。
  - 既有测试中不含重复 lane 的夹具均不受影响；`tests/engine/render_snapshot_test.cpp` 的 `renderSnapshotAutomationKeepsOnlyGainAndPan` 构造了同轨重复 `pan` 的 lane 但走 `buildRenderSnapshot`（不经 `validateProject`），保持原样不改（`buildRenderSnapshot` 仍只保留 `gain`/`pan`）；`ctest --preset dev` 全绿。

### FR-4 目录路径与文件读写的错误一致性

- 依据：`docs/data-models.md` 16.4（本版首次写入目录路径规则）。冻结文档此前未规定目录目标行为：`WavWriter::save`（v0.3.0 实现，`io/src/wav_writer.cpp`）已选择「目标为目录时失败且保留目录」并报 `output path is a directory: <path>`，`io::WavReader::readFile` 已对目录报 `WAV: cannot open file: <path>`（`docs/data-models.md` 14.4「打不开报 `WAV: cannot open file: <path>`」），但这两条行为没有写进冻结文档，其余入口也没跟上：`ProjectJson::save` 与 CLI `json2midi` 的原子写会在目标为空目录时经 `std::filesystem::remove(path)` 删掉目录；读侧违背既有约定（`docs/requirements.md` v0.1.0「读不存在的文件抛 `ProjectJsonError`」、11.5「读查询文件失败：`error: cannot open file: <path>`」）：`ProjectJson::loadFile`/`CommandJson::loadFile`/`SmfReader::readFile`/CLI `query` 读查询文件在 Linux 上打开目录成功后读空内容并报解析错误而不是 `cannot open file`。
- `io/src/project_json.cpp`：
  - `ProjectJson::save`：在 `serialize` 后、创建 `.tmp` 之前，若 `std::filesystem::is_directory(path, ec)` 为真 → 抛 `ProjectJsonError("Project JSON: output path is a directory: " + pathToUtf8(path))`；不创建 `.tmp`、不改动/不删除目录。其他失败消息与临时文件替换逻辑不变。
  - `ProjectJson::loadFile`：在打开 `ifstream` 之前检查 `is_directory(path, ec)` → 抛 `ProjectJsonError("Project JSON: cannot open file: " + pathToUtf8(path))`（与不存在时一致）；其余不变。
- `io/src/command_json.cpp`：`CommandJson::loadFile` 在打开前 `is_directory` → 抛 `CommandJsonError("Command JSON: cannot open file: " + pathToUtf8(path))`。
- `io/src/smf_reader.cpp`：`SmfReader::readFile` 在打开前 `is_directory` → 抛 `SmfParseError("SMF: cannot open file: <path>")`（路径转 UTF-8 规则同现实现）。
- `cli/cli_app.cpp`：
  - `writeBytesAtomically`（`json2midi` 等写出）：在创建 `.tmp` 之前若 `is_directory(path, ec)` → 抛 `std::runtime_error("output path is a directory: " + pathToUtf8(path))`（顶层 CLI 输出 `error: output path is a directory: <path>`、退出码 1，目录保持原样、无 `.tmp` 残留）。
  - `runQueryFile`：在打开查询文件前若 `is_directory(queryPath, ec)` → 抛 `std::runtime_error("cannot open file: " + pathToUtf8(queryPath))`（顶层输出 `error: cannot open file: <path>`、退出码 1，与不存在时一致）。
- `WavWriter::save` 与 `io::WavReader::readFile` 的既有目录行为与消息保留不变。
- 验收（`tests/io/project_json_test.cpp`、`tests/io/command_json_test.cpp`、`tests/io/smf_reader_test.cpp`、`tests/cli_test.cpp` 新增）：
  - `ProjectJson::save(project, existingEmptyDir)` 抛 `ProjectJsonError`，消息 `Project JSON: output path is a directory: <dir>`；目录仍存在且为空、无 `<dir>.tmp` 文件；非空目录同理。
  - `ProjectJson::loadFile(dir)` / `CommandJson::loadFile(dir)` / `SmfReader::readFile(dir)` 分别抛对应异常且消息含 `cannot open file: <dir>`；平台一致（Linux 与 Windows 都走同一分支）。
  - CLI `json2midi in.json <dir>` 退出码 1、stderr `error: output path is a directory: <dir>\n`、目录保留、无 `.tmp`；`edit <valid-project> <valid-commands> <dir>` 同样由 `ProjectJson::save` 报 `error: Project JSON: output path is a directory: <dir>\n`、目录保留。
  - CLI `query <project> <dir>` 退出码 1、stderr `error: cannot open file: <dir>\n`；`show <dir>` / `edit <dir> <valid-commands> <out>` 报 `error: Project JSON: cannot open file: <dir>\n`；`midi2json <dir> out.json` 报 `error: SMF: cannot open file: <dir>\n`。`tests/io/command_json_test.cpp` 与 `tests/io/smf_reader_test.cpp` 此前没有 `loadFile`/`readFile` 目录用例（新增）。
  - 既有 `wav_writer_test` 目录测试与 `wav_reader_test` 目录测试保持通过；其余既有测试不变。

### FR-5 `WavWriter` 的 `sampleRate` 上限防止 `byteRate` 回绕

- 依据：`docs/requirements.md` v0.3.0 FR-5 与 `docs/data-models.md` 9.4/16.5：`byteRate = sampleRate × channels × 2`（`channels == 2` 时 `sampleRate × 4`）写入 32 位小端字段；`sampleRate > 0x3FFFFFFF` 时当前 `uint32_t` 乘法回绕，写出的 `byteRate` 不等于公式值。
- `io/src/wav_writer.cpp`：`validate` 在 `sampleRate <= 0` 检查之后增加 `if (format.sampleRate > 0x3FFFFFFF) throw std::invalid_argument("WavWriter: sampleRate exceeds 32-bit byteRate limit");`。校验顺序为：`bitsPerSample != 16` → `channels != 2` → `sampleRate <= 0` → `sampleRate > 0x3FFFFFFF` → `frameCount` 溢出检查，仍全部在读取 `interleaved` 之前。
- 验收（`tests/io/wav_writer_test.cpp` 新增）：`sampleRate = 0x3FFFFFFF` 合法（0 帧与 n 帧的头部 `byteRate == 0xFFFFFFFC`、`sampleRate` 字段正确）；`sampleRate = 0x40000000`、`0x7FFFFFFF` 抛 `std::invalid_argument` 且消息为 `WavWriter: sampleRate exceeds 32-bit byteRate limit`，`save` 不产生文件/`.tmp`；与 `channels != 2` 同时非法时仍先报 `channels must be 2`（校验顺序）。既有 WAV 测试不变。

### FR-6 CLI `play` 观察 `device->running()` 与可测试入口 `runPlay`

- 依据：`docs/data-models.md` 10.2 定义 `running()`「设备线程因错误退出后为 false」；`docs/data-models.md` 16.6 与 v0.9.1 约束。当前 `playProject` 的等待循环 `while (!session.finished() && gStopRequested == 0)` 在设备线程退出后不结束（未给 `--seconds` 时挂死）。
- `cli/cli_app.cpp`：
  - 等待循环条件改为 `while (!session.finished() && gStopRequested == 0 && device->running())`；循环退出后沿用既有结束顺序 `session.stop(); device->stop();`，恢复信号处理并返回 0。`--seconds` 到时、播完、Ctrl+C 三条既有路径行为与输出不变；`--seconds` 到时与 `running()` 变 false 同时发生（或先后）时先到者生效，结果相同（都走 `session.stop(); device->stop();` 并返回 0）。
  - 拆出可测试入口并声明在 `cli/cli_app.hpp`：`int runPlay(const std::filesystem::path& projectPath, bool hasSeconds, double seconds, AudioDeviceFactory deviceFactory);`（`cli/cli_app.hpp` 需补 `#include <filesystem>`，与 v0.5.0 给 `runSession` 补头文件包含的先例相同）。行为与顶层 `play` 经参数解析后的流程相同：加载工程（含迁移提示）、读音频源（相对路径相对工程文件目录）、`buildRenderSnapshot`、`device = deviceFactory()`（返回空指针 → `error: audio device factory returned null` 退出码 1）、读取 `info()`、构造 `RenderConfig` 与 `PlaybackSession`、`device->start`、`session.play`、stdout 两行 `device:`/`playback:` 摘要、等待循环、停止、返回 0。任何异常在 `runPlay` 内捕获并写 `std::cerr << "error: " << error.what() << '\n'`，返回 1（不打印 `device:`/`playback:` 行）；`run()` 的 `play` 分支在参数解析成功后调用 `runPlay(projectPath, hasSeconds, seconds, &daw::platform::createDefaultAudioDevice)` 并返回其结果（既有 CLI 行为/输出/退出码不变）。
- 验收（`tests/cli_test.cpp` 新增）：
  - 用自定义设备（继承 `AudioDevice`，`start` 后 `running()` 在前若干次查询后变为 false）调用 `runPlay`：退出码 0，stdout 为 `device:` 与 `playback:` 两行，`stop()` 被调用一次，未挂死（测试在百毫秒内结束）。
  - 正常设备工厂下 `runPlay` 对非法工程/缺源/元数据不匹配返回 1、stderr 以 `error: ` 开头、stdout 无 `device:`/`playback:`；工厂返回空指针返回 1 且消息含 `audio device factory returned null`。
  - 既有 `cliPlay*` 测试（用法错误、非法工程、无设备、音频源错误）全部保持通过。

## 对 issue #111 各条的回应

下表逐条回应 GitHub issue #111 的全部条目（编号沿用 issue 内的小节与项目符号顺序）。结论只有六类：**已修复**（v0.9.1 实现修复；含「本版补规格并同步实现」的情形，行内注明）、**已解决**（v0.9.0 已修正，无需再改）、**设计**（冻结文档已明确规定的取舍，非 bug）、**未实现**（数据结构已定义但冻结版本范围不含其语义/行为，属后续功能）、**规格缺口**（冻结文档未规定或条款覆盖不全，留待后续设计决策，v0.9.1 不改）、**工程建议**（另立项）。

| issue #111 条目 | 结论 | 依据 / 处理 |
|---|---|---|
| P0-1 循环区间三个独立原子量的撕裂读（`setLoop` 重设 / `clearLoop`） | 设计 | `docs/data-models.md` 10.4 原文写明「`setLoop` 依次写 `loopStartTick_`、`loopEndTick_`、`loopEnabled_` 三个原子量…可能读到新旧混合的区间（旧起点配新终点）；这是允许的、下一个块边界自愈」。这是 v0.4.0 冻结的设计取舍；打包成单个 64 位原子会改 10.4 的冻结字段定义，属后续规格变更，v0.9.1 不改 |
| P0-2 `render()` 状态 store 全为 `relaxed` | 已修复（FR-1） | 控制线程 getter 用 `acquire` 而音频线程 store 用 `relaxed`，不构成 happens-before，违背 10.4「查询反映最近一次 `render` 之后状态」的契约；FR-1 改为 `release` 并补 16.1 |
| P0-3 快照切换缩短总长度后 `positionFrames() > totalFrames()` | 设计 | `docs/requirements.md` v0.4.0 FR-7 验收写明「无有效循环时 → `finished`，`positionFrames()` 保留原值（不截断）」；`docs/data-models.md` 10.4 第 1 步写明「`positionFrames_` 不截断，保持原值；超过新 `totalFrames` 时 `locate` 截到新 `totalFrames`，`positionFrames_` 原值保留」。实现与冻结文档一致，不是 bug；不变量 `positionFrames() <= totalFrames()` 不是冻结不变量 |
| P0-4a WASAPI 控制线程创建 COM 对象、音频线程 `CoInitializeEx(MTA)` 后直接调用裸指针 | 设计（补充文档约束） | 10.2 未规定 COM 公寓模型；当前 CLI 主线程与音频线程均为 MTA，MTA 之间传指针可用。v0.9.1 不改实现，在 `docs/data-models.md` 16.0/16.6 注明：设备对象必须在 MTA 控制线程创建与 `start`（STA 控制线程不在支持范围） |
| P0-4b 设备失效（`AUDCLNT_E_DEVICE_INVALIDATED` 等）导致 `cli play` 永久挂死 | 已修复（FR-6） | 10.2 已定义 `running()` 在设备线程因错误退出后为 false；CLI 等待循环未观察该信号。FR-6 增加 `device->running()` 条件并加可测试入口 `runPlay`，文档见 16.6 |
| P0-4c `isSupportedMixFormat` 只接受 float32 双声道（拒绝单声道蓝牙/多声道） | 设计 | `docs/data-models.md` 10.2 与 `docs/requirements.md` v0.4.0 FR-1 明确「混音格式必须是 float32、双声道、交错；不满足时 `start` 抛 `std::runtime_error`，不做格式转换」；不改 |
| P1-1 `Renderer::prepare()` 破坏强异常安全承诺 | 已修复（FR-2） | `engine/include/daw/engine/renderer.hpp` 注释与 14.6/15.5 写明抛错保留旧 prepared 状态；实现先在原地改写 `impl` 再做可能抛出的分配。FR-2 改为局部构建后一次提交，文档说明见 16.2 |
| P1-2 `Waveform` 枚举未生效（固定 `sin`）、`phase` 无 2π 回绕 | 未实现 | `docs/data-models.md` 817 行把 `Sine`/`Triangle`/`Saw`/`Square` 都定义为 `SynthPreset.waveform` 的合法取值，9.5（932 行）的波形公式写为 `x = sin(phase) × envelope × amplitude`；v0.3.0 冻结的实现范围只含唯一预设 `builtin.synth/default`（`Sine`，ADR-0002 决策 3），其余三种波形的公式与预设未规定、未实现。`phase` 连续累加亦为 9.5 定义，未要求回绕。属后续功能，v0.9.1 不改 |
| P1-3 `renderBlock` 忽略 `std::span<float>` 长度 | 设计 | `docs/data-models.md` 9.5 与 `docs/requirements.md` v0.3.0 FR-2 写明「要求 `interleaved.size() >= 2 × min(frames, blockSize, totalFrames − 当前绝对采样点)`」，是调用方前置条件；不校验符合冻结契约，不改 |
| P1-4 `validateProject` 漏检同轨重复 `automation` lane | 已修复（补规格 + 实现一致）（FR-3） | 8.4 只写「`automation` 按 `parameter` 升序」，未区分重复；而命令按 `parameter` 查/删 lane（`core/src/commands.cpp`）、`core::findAutomationLane` 取首条（`core/src/query.cpp`）、`Renderer::makeTrackMix` 后条覆盖前条（`engine/src/renderer.cpp`）对同 `parameter` 多 lane 行为不一致。本版在 16.3 补规格（每 parameter 至多一条、严格升序），`validateProject` 新增 `automation parameter '<parameter>' is duplicated`（16.3） |
| P1-5 文件读写目录保护不一致（`ProjectJson::save` / CLI 原子写可能删空目录；多个 `loadFile` 未拒目录） | 已修复（读侧契约违背；写侧实现不一致 + 本版补规格）（FR-4） | 冻结文档此前未规定目录目标行为（`WavWriter::save` 与 `WavReader::readFile` 的实现已选择保留目录/报 `cannot open file`，但未写入文档）。读侧与既有约定不符：`docs/requirements.md` v0.1.0「读不存在的文件抛 `ProjectJsonError`」、11.5「读查询文件失败：`error: cannot open file: <path>`」，而 Linux 上 `ifstream` 打开目录成功、读空内容并报解析错误。写侧在目标为空目录时可被 `std::filesystem::remove(path)` 删除（`WavWriter::save` 已防、其余入口没有）。FR-4 统一加 `is_directory` 检查与消息并首次写入 16.4；三处原子写/读代码重复问题不重构（仅行为一致） |
| P1-6a `TempoMap::tickForSeconds` 对无穷大/超大秒数 `llround` UB | 设计（头文件已声明不支持） | `core/include/daw/core/tempo_map.hpp` 注明「Infinite input is not supported」；`docs/requirements.md` v0.2.0 FR-6 只定义负秒返回 0 与有限秒外推。不在冻结契约内，不改；若后续要硬化另行立项 |
| P1-6b `Renderer` 把 `uint64_t` 帧号强转 `std::size_t`（32 位目标截断） | 设计（目标平台 64 位） | 冻结目标为 Linux CI 与 Windows MinGW（均 64 位）；`Frame = uint64_t` 用于 `TempoMap` 公开接口，`Renderer` 公开 `size_t` 为 v0.3.0 起的冻结签名（9.3/10.3）。没有 32 位目标承诺，不改 |
| P1-7 `track.gain` 负值语义不一致（静态允许反相、automation clamp ≥0、audio clip 禁负） | 设计 | 三处均为冻结文本：8.3「`gain` 有限数」、9.5「automation 插值结果 gain clamp（夹取）到 ≥0（不设上限）」、14.1「audio clip gain 非负」。实现与文档一致；若要统一为同一语义需要改规格，属后续决策 |
| P1-8a `session` 相对路径 WAV 按进程 CWD 解析（与 `render`/`play` 相对工程目录不同） | 设计 | `docs/requirements.md` v0.8.0 FR-5 明确「`session` 的相对路径相对于进程当前工作目录解析（`runSession(Editor&, ...)` 不接收工程路径，会话层不改变这一事实）」。不改 |
| P1-8b `session` `startPlayback` 先打开设备再读 WAV（`playProject` 相反） | 设计 | `docs/data-models.md` 11.5 的 session `play` 流程冻结顺序为 `device = deviceFactory() → info → … → PlaybackSession(buildRenderSnapshot(editor.project()), config) → … → device->start`；实现与文档一致；v0.8.0 FR-5 只要求 `session play` 失败输出 `error: WAV: cannot open file:` 且不置 `active`（已满足）。不改 |
| P1-8c `refreshSnapshot` 每次编辑重读解码全部 WAV、`updateSnapshot` 后立刻 `collectRetired()` | 设计 | 11.5 原文明确「播放中（active）的 batch/undo/redo 成功后在本次命令输出之后执行 updateSnapshot(buildRenderSnapshot(editor.project())) 再 collectRetired()」。旧程序在下次回收或析构时释放（不是泄漏），属冻结行为；重读解码为 v0.5 设计时的简化（无缓存），性能优化另议 |
| P1-9 `WavWriter::serialize` 的 `byteRate` 32 位回绕 | 已修复（FR-5） | v0.3.0 FR-5/9.4 定义 `byteRate = sampleRate × channels × 2` 写入 32 位字段；`sampleRate > 0x3FFFFFFF` 时回绕使写出值违反公式。FR-5 限制 `sampleRate <= 0x3FFFFFFF` 并给出错误消息，文档见 16.5 |
| P2 多变速下 audio clip 时长换算（`fadeInTicks`/`fadeOutTicks`/`loopTicks`/`sourceOffsetTicks` 按 tick 0 口径） | 设计 | `docs/data-models.md` 14.3 规定「统一用 `TempoMap::framesForTick(值, sampleRate)`——从工程 tick 0 起经过 `值` 个 tick 的帧数」，`docs/requirements.md` v0.8.0 约束与假设段说明「这是有意的口径（纯函数、可手算）」。不改（改口径需改 14.3 与渲染测试，属规格修订） |
| P2 音频 clip `fadeOut` 末帧为 `1/fadeOutFrames`、`fadeOutFrames==1` 恒 1 | 设计 | `docs/data-models.md` 14.3 明确「`t = L − 1` 为 `1/fadeOutFrames`，`t = L − fadeOutFrames` 为 1」，公式即冻结定义；不改 |
| P2 `split_clip`/`merge_clips` 与循环 MIDI clip 交互（丢循环设置/未展开） | 规格缺口 | 13.5 是 v0.7.0 条款、`loopEnabled`/`loopTicks` 是 v0.8.0 新增；14.0 修订表未覆盖 13.5，文档未规定切分/合并产生的右半 clip 的循环字段取值（实现取 `Clip` 默认值 false/0）。属规格缺口，需先补设计决策，v0.9.1 不改 |
| P2 SMF 导出同 tick `NoteOn` 在 `NoteOff` 前（相邻同音高被切断）、未考虑 clip 窗口/循环 | 设计（同 tick 顺序）+ 规格缺口（窗口/循环） | `docs/data-models.md` 8.6 明确「同 tick 导出优先级：轨道名/时间线 meta → 控制事件 → `NoteOn` → `NoteOff`」，实现按此写出（priority 2/3），改顺序会改 SMF 字节与 golden 测试，属规格修订，不改。窗口/循环：8.6 未规定导出是否裁剪 `clip.lengthTicks` 窗口或展开循环，实现 `io/src/midi_importer.cpp` 的 `exportSmf` 直接按绝对 tick 导出 clip 内全部声明事件（不裁窗口、不展开循环）——属规格缺口，待后续设计决策 |
| P2 性能：`WavReader`/`SmfReader` 逐字节 `get()`、`QuantizeNotes`/`MoveNotes` 按 ID 线性查找、`formatNumber` 临时 JSON | 工程建议 | 正确性无问题；属性能优化，另立项，不进 v0.9.1 |
| P2 CI 只跑 `ubuntu-latest`、未编 WASAPI、无 Clang/ASan/TSan | 工程建议（设计） | ADR-0003 决策 2 与 `docs/data-models.md` 10.8-4 明确「CI 保持 `ubuntu-latest`，Windows WASAPI 由开发机验证」；加多平台 job 会改 CI 配置，需负责人批准并另立项，v0.9.1 不改 |
| P2 缺 `LICENSE` 文件 | 工程建议 | 仓库层面许可证需负责人决定，非代码缺陷，v0.9.1 不改 |
| P2 `README.md` L27「`daw.project` JSON v4」笔误 | 已解决 | v0.9.0 发布 PR（`c588559`）已改为「JSON v5（读取 v1–v4 时自动迁移为 v5）」；无需再改 |

## 非功能需求

- NFR-1 确定性：正常输入下所有渲染、JSON、命令/查询输出与 v0.9.0 逐字节一致；新增的错误路径只影响非法输入。
- NFR-2 跨平台：Linux CI 与 Windows MinGW 构建/测试均通过；目录检查使用 `std::filesystem::is_directory(path, ec)` 使两平台走同一分支与消息。
- NFR-3 测试：FR-2/3/4/5/6 有自动化测试（FR-2 含分配失败注入）；FR-1 为内存序修正（无可观察时序差异，以既有并发 smoke test 与代码审查验证）；独立黑盒验收套件追加 FR-3/FR-4 的可见检查。
- NFR-4 依赖：不新增第三方依赖；`core`/`engine` 不依赖平台 API；`engine` 不碰文件系统。
- NFR-5 实时线程纪律：`PlaybackSession::render`、`Renderer::renderBlock`/`locate`、`renderBlock` 热路径不新增分配/锁/IO/异常；`Renderer::prepare` 的局部构建只在控制线程进行。
- NFR-6 错误处理：新增错误均为既有异常类型（`ProjectJsonError`/`CommandJsonError`/`SmfParseError`/`std::invalid_argument`/`std::runtime_error`/CLI `error:`）；抛错后不产生半成品文件或 `.tmp` 残留（FR-4）。

## 约束与假设

- 只改实现与冻结文档不一致的 6 项（FR-1..FR-6）；其他 issue #111 条目按上文回应表保持不变。
- `daw.project` 仍为 schema v5；命令 JSON 仍 47 个 op；查询 op 仍 10 个；`QueryJson`/CLI 输出格式不变（除错误消息新增两处：重复 automation lane、目录路径）。
- FR-4 的目录检查只针对显式路径为已存在目录的场景；不改变父目录不存在、无权限等其他 IO 失败路径的既有消息。
- FR-6 的 `runPlay` 是新增测试入口（`cli/cli_app.hpp`），不改变顶层 `play` 的命令行语法、摘要行与退出码；`--seconds` 到时、播完、Ctrl+C 三路径不变，新增设备 `running()` 变 false 按播完路径返回 0。
- 不改 `platform` 行为（WASAPI COM 公寓/格式限制不改）、不实现 `Waveform` 非正弦波形、不改 `TempoMap` 对未支持输入（无穷大/超大秒数）的行为、不改与循环字段相关的切分/合并语义。
---

# 需求文档：测试反馈修复（v0.9.2）

- 状态：已实现并发布（v0.9.2，2026-12-31）；设计已确认（2026-12-31 冻结）
- 日期：2026-12-31
- 设计依据：`docs/decisions/0010-test-feedback-fix-decisions.md`、`docs/data-models.md` 第 17 节。
- 来源：GitHub issue #128（对 v0.9.1 `d8174ff` 的两轮测试汇总，16 项；分单 #129–#143 已并入）。本版本按 `docs/requirements.md` v0.9.1 节确立的同一分类标准（契约违背 / 规格缺口 / 已冻结设计取舍 / 工程建议）逐条判断：**契约违背直接修**；**规格缺口先在本版补规格（第 17 节）再同步实现**；**已冻结设计取舍不改**，只做回应。

本节术语：契约违背（implementation contradicts a frozen contract，指实现行为与已冻结文档写明的规则/承诺不一致）、规格缺口（spec gap，冻结文档没有规定该行为，或两节冻结条款互相覆盖不全）、已冻结设计取舍（intentional design，冻结文档明确选择并写明理由的行为）。

## 目标

修复 issue #128 中属于契约违背或必须先补规格才能修的问题：

1. 三个写文件入口（`ProjectJson::save`、`WavWriter::save`、CLI `writeBytesAtomically`）的原子写固定使用 `<path>.tmp`，会截断并占用用户已有的同名文件（失败路径也会），且 Windows 替换路径先 `std::filesystem::remove(path)` 再重命名，二次失败会丢失旧目标；
2. 跨目录另存（`edit` 输出到新目录、`session save` 到新目录）时 `audioSources[].path` 的相对基准仍按旧工程目录解释，重新打开后改用了新目录下同名 WAV（静默换源）；
3. SMF 轨道名是 GBK/Shift-JIS 等非 UTF-8 字节时 `midi2json` 返回 0，但写出的工程 JSON 不是合法 UTF-8，`show` 打不开；
4. `Editor` 在 undo/redo 历史栈扩容分配失败（`std::bad_alloc`）时 `executeBatch`/`undo`/`redo` 抛错但工程、版本或历史已部分改变；
5. `nextId == 0xFFFFFFFF` 时仍能分配 ID，使 `nextId` 自增到 `0x100000000`（超上限），工程无法保存、撤销也无法恢复；
6. `ProjectJson::read`、`CommandJson::parse`、`QueryJson::run` 把输入中的第一个原始 `0x00` 字节当作文档结束，忽略其后的内容（`edit` 会执行被截断的命令）；
7. `eq` 效果在 `RenderConfig.sampleRate` 较低（如 16 kHz）时接受达到或超过 `Fs/2` 的频段频率（`highFreqHz` 上限 16000 是静态表），脉冲响应发散出现非有限值；
8. `midi2json` 导入的 clip 长度取「最大结束 tick − startTick」，位于 clip 右端点上的最后一条控制事件落在半开窗口 `[start, start + length)` 之外，渲染时被丢弃（末尾 CC64 松踏板失效，示例少 375 ms）；
9. 交互式 `session` 在音频设备线程先退出（`running()` 变 false）后仍视为 `active`，`status` 显示 active、再次 `play` 报 `already playing`，必须先手动 `stop`；
10. `TempoMap` 在等价分段（多一个与原速度相同的 tempo 事件）下 `framesForTick` 舍入结果可以差一帧（`long double` 秒累加误差），同速冗余分段不应改变帧号或音频长度；
11. 极短循环时 `PlaybackSession` 每次回调多次回绕，`Renderer::locate` 对旁路（`enabled == false`）的 delay/reverb 也清零整个长缓冲；8 个旁路 delay 即让 512 帧回调超出 10.67 ms 预算；
12. `SmfReader` 读通道消息的数据字节时未检查 7 位范围，弯音低字节 `0x80` 被当作合法数据字节并合成 `value = 128`。

不改变 `daw.project` schema（仍 v5）、命令 JSON（仍 47 个 op）与查询 op（仍 10 个）；正常输入下的输出除 FR-2（跨目录另存路径重算）、FR-3（非 UTF-8 轨道名的 warning 与默认名）、FR-8（导入 clip 长度）、FR-10（半帧舍入修正）外不变；FR-11 只改性能不改输出。

## 范围

### 做（v0.9.2）

- `io`（FR-1）：三处原子写统一为「在目标目录独占创建唯一临时文件（Windows 用 `_wfopen(..., L"wbx")` 宽字符路径、其他平台 `std::fopen(..., "wbx")`）→ 写入 → 替换目标」，失败只清理本次创建的文件；替换直接 `rename`，任何失败都不先 `remove(path)`（旧目标保留）；预先存在的同名 `.tmp` 不受影响。
- `cli`（FR-2）：`edit` 与 `session save` 跨目录保存时，把 `audioSources[].path` 中相对旧工程/基准目录的路径重算为相对新输出目录的路径；绝对路径不变。
- `io`（FR-3）：`SmfReader` 读到的轨道名（`FF 03`）若不是合法 UTF-8，`importSmf` 发出 warning 并把 `Track.name` 替换为默认名 `Track <N>`（N 为源轨道序号），保证 `midi2json` 产出的工程 JSON 永远能被 `ProjectJson` 读回。
- `core`（FR-4）：`Editor::executeBatch`/`undo`/`redo` 先完成可能抛出（含分配）的历史存储（把当前工程拷贝入目标栈），再以不抛出的移动/标量赋值提交工程与版本；任何抛出后 `project()`、`version()`、undo/redo 栈深度与内容均保持调用前不变，且之后仍可正常编辑。
- `core`（FR-5）：`allocateId` 在 `nextId >= kMaxIdSequence` 时拒绝分配（抛 `std::out_of_range("ID sequence exhausted")`，整批回滚），`kMaxIdSequence` 仍为 `0xFFFFFFFF`；`nextId` 永不超过上限。
- `io`（FR-6）：`ProjectJson::read`、`CommandJson::parse`、`QueryJson::run` 在解析前检查输入：出现未转义的原始 `0x00` 字节 → 以各层既有消息前缀报 `invalid JSON: ...`（不执行命令、不写出）；JSON 字符串内的 `\u0000` 转义（6 个 ASCII 字符）与文档末尾空白仍合法。
- `engine`（FR-7）：`EffectProcessor::prepare` 对 `eq` 的每个非恒等频段检查 `freqHz < Fs/2`（`Fs = sampleRate`），不满足抛 `std::invalid_argument(prefix + "effect '<id>' parameter '<name>' is out of range for sampleRate")`（`<name>` 为 `lowFreqHz`/`midFreqHz`/`highFreqHz` 中首个违规项，按 low → mid → high 顺序）；恒等段（对应 gain 为 0）不检查。
- `io`（FR-8）：`importSmf`（及 v1 迁移 `migrateV1`）的 clip `lengthTicks` 规则改为 `max(内容结束跨度, 最后一条控制事件相对 tick + 1)` 并仍夹到 `kMaxTick - startTick`，使最后一条控制事件落在播放窗口 `[start, start + length)` 内。
- `cli`（FR-9）：`runSession` 在处理每条会话命令前检查 `PlaybackSession` 所属设备的 `running()`：若 `active` 且 `device->running()` 为 false，先按 `stop` 清理（`device->stop()`、销毁会话与设备、`active = false`，不输出 `stopped`），保留 `loop`/`metronome` 会话配置；之后 `status` 与 `play` 行为与正常 `inactive` 相同。
- `core`（FR-10）：`TempoMap` 改为精确整数累计（微秒·tick 单位，`U ≤ 4.5e15` 放得进 64 位；`U = q·D + r` 商余 + 整数 `llround` 半离零，见 17.10），`secondsForTick` 为精确值的 `double` 投影（误差 ≤ 1 ULP）；`tick > kMaxTick` 夹取到 `kMaxTick`；等价分段（相邻同速事件）下结果与单段一致。
- `engine`（FR-11）：`EffectProcessor::reset()` 在 `bypassed_ == true` 时直接返回（旁路效果不更新状态，状态恒为初值），使 `Renderer::locate` 不写旁路效果的 delay/reverb 长缓冲；`enabled == true` 的清零语义不变；不做「有效长度」等其他优化。
- `io`（FR-12）：`SmfReader` 读取通道消息数据字节（`data1`、`data2` 及后续同类读取）时若字节 `>= 0x80`（状态字节出现在数据位置）→ 抛 `SmfParseError("SMF: data byte out of range: 0xNN")`（显式状态与 running status 共用同一读取路径；系统消息、元事件与 VLQ 不套用）。
- 测试：按各 FR 验收新增/更新测试（`tests/core/editor_test.cpp`、`tests/core/document_test.cpp`、`tests/core/tempo_map_test.cpp`、`tests/engine/effects` 相关、`tests/engine/renderer_locate_test.cpp`、`tests/engine/playback_loop_switch_test.cpp`、`tests/io/project_json_test.cpp`、`tests/io/command_json_test.cpp`、`tests/io/query_json_test.cpp`、`tests/io/smf_reader_test.cpp`、`tests/io/midi_importer_test.cpp`、`tests/io/wav_writer_test.cpp`、`tests/cli_test.cpp`）；独立黑盒验收套件追加 v0.9.2 可见行为检查。
- 文档：`docs/data-models.md` 第 17 节、`docs/decisions/0010-test-feedback-fix-decisions.md`、`docs/backlog.md` v0.9.2 表、`docs/roadmap.md`、`CLAUDE.md`、`README.md` 同步。

### 不做（v0.9.2 非目标）

- 不改冻结设计取舍：静音/被 solo 排除的轨道仍按 9.5 先到先得占用 `Voice`（issue #128 第 13 项，设计）；`controlEvents` 规范顺序仍为 `tick → type → channel → number → value → program` 升序（第 14 项，设计）；`merge_clips` 仍按 13.5 扩大窗口使窗口外隐藏事件恢复发声（第 16 项，设计）；这三项在回应表中记录为「设计」，不实现。
- 不改 SMF 同 tick 导出优先级（8.6）、不改 SMF 导出对 clip 窗口/循环的处理（8.6 既有语义）；不处理同通道同音高嵌套音符（第 15 项在 v0.9.2 记录为「规格缺口（往返保证范围已在 README/FR-6 写明）」，只补文档约束、不改导出算法，见 ADR-0010 决策 6）。
- 不改 `session` 相对路径按进程 CWD 解析（v0.8.0 FR-5）、不改 `startPlayback` 先建设备再读 WAV（11.5）、不改 `refreshSnapshot` 每次重读 WAV（11.5）——第 2 项的另存重算只针对「编辑后保存到新目录」的 `audioSources[].path` 重写，不改变上述会话加载规则。
- 不做性能优化（`WavReader`/`SmfReader` 逐字节读取、按 ID 线性查找、`formatNumber` 临时 JSON）；不改 CI；不添加 `LICENSE`；不重构 `ProjectJson`/`WavWriter`/CLI 三处原子写为公共 helper（FR-1 只要求三处行为一致，仍各自实现）。
- 不新增命令/查询/JSON 字段/项目 schema 版本；不改 `daw.project` 与命令/查询 JSON 格式。

## 功能需求

### FR-1 原子写：唯一临时文件、不占用用户文件、替换不先删旧目标

- 依据：v0.1.0 FR-3「写文件用临时文件加原子替换」、data-models 3.3「写出时先写临时文件再原子替换，写到一半失败不会留下损坏的 JSON」、NFR-6「保存失败不留半成品」。当前三处实现（`io/src/project_json.cpp` `ProjectJson::save`、`io/src/wav_writer.cpp` `WavWriter::save`、`cli/cli_app.cpp` `writeBytesAtomically`）都把临时路径固定为 `path + ".tmp"`：`std::ofstream` 以 `trunc` 打开会截断用户原有的同名 `.tmp` 文件（成功与失败路径都会）；目录目标是目录时 `WavWriter::save` 在 `rename` 失败后才检查，需先修订 16.4 的「不创建 `.tmp`」为三处统一在创建临时文件前 `is_directory` 检查；Windows `rename` 覆盖已存在的普通文件在 v0.9.1 实测可直接成功（`std::filesystem::rename` → `MoveFileExW(MOVEFILE_REPLACE_EXISTING)`），而现有代码在 `rename` 失败时先 `remove(path)` 再 `rename`，若第二次 `rename` 失败就丢失旧目标。
- 规则（写入 `docs/data-models.md` 17.1，三处入口统一）：
  1. 目标为已存在目录 → 与 16.4 相同消息（`Project JSON: output path is a directory: <path>` / `WavWriter: output path is a directory: <path>` / CLI `output path is a directory: <path>`），不创建任何临时文件、不改动目录；
  2. 在目标所在目录以**独占创建**方式创建唯一临时文件名：`<目标文件名>.<N>.tmp`（`tempPath = path.parent_path() / (path.filename() + "." + N + ".tmp")`，`std::filesystem::path` 拼接，不经窄字符串转换），`N` 为从 1 起递增的小整数，`N` 从 1 递增到 32；用独占模式打开：Windows 用 `_wfopen(tempPath.c_str(), L"wbx")`（`std::filesystem::path` 在 Windows 上 `c_str()` 是 `wchar_t*`，非 ASCII 路径安全），其他平台用 `std::fopen(tempPath.c_str(), "wbx")`（`"wbx"` 为 C11 的独占创建模式，文件已存在则失败、不截断已有文件）；成功后用 `std::fwrite`/`std::fflush`/`std::fclose` 写入并检查返回值。32 次都失败报既有「cannot open output file: <tempPath>」类消息（`tempPath` 为最后尝试的路径）。该命名只依赖目标路径与目录现状、不依赖随机数（确定性、可测试；不引入新依赖）：预先存在的 `<目标>.tmp` 与 `<目标>.1.tmp` 等都被跳过、不被截断，两个并发进程写同一目标也会拿到不同临时文件（先到者创建 `N = 1`，后到者打开 `N = 1` 失败后试 `N = 2`）；
  3. 写失败只删除**本次创建**的临时文件，再抛既有「failed to write output file: <tempPath>」类消息；
  4. 替换：先 `std::filesystem::rename(tempPath, path, ec)`；现代 Windows（`MOVEFILE_REPLACE_EXISTING`）与 POSIX 均可直接替换已存在的普通文件，成功即完成。**任何** `rename` 失败都**不得**调用 `remove(path)`（旧目标保留），只清理本次临时文件：若失败后 `is_directory(path, ec2)` 为真（目标在检查后变成了目录）→ 抛 `output path is a directory: <path>`（各入口前缀同上），否则抛既有「failed to replace output file: <path>」类消息。
  5. 既有其他错误消息与异常类型保持不变（`ProjectJsonError`/`std::runtime_error`）；三条消息的前缀与 17.1 第 1 条相同（`Project JSON: `、`WavWriter: `、CLI 无前缀）；不引入新依赖。
- 验收：
  - `tests/io/wav_writer_test.cpp`、`tests/io/project_json_test.cpp`、`tests/cli_test.cpp` 各新增：目标旁预置 `<目标>.tmp` 内容 `keep me`，成功保存与各失败路径（目标为目录、写失败模拟）后该预置文件仍存在且内容不变；无 `<目名>.<后缀>.tmp` 残留；保存后目标内容正确；目标为已存在文件时被替换为新内容；目标为已存在目录时目录保留、无任何临时文件；并发/重入不可能共享同一临时文件名（同一目录两次不同目标的临时文件名不同——由后缀保证，测试可断言成功路径目标旁只剩目标文件）。
  - 三处入口的错误消息与既有测试一致（现有目录测试、失败测试不改语义，仅断言不再依赖固定的 `<目标>.tmp` 名字；若既有断言检查 `path + ".tmp"` 不存在，仍成立但不充分，新增用例检查预置 `.tmp` 保留）。
  - `tests/acceptance/acceptance_test.cpp` `testV091` 的 `no .tmp` 检查保持通过（新实现不留任何 `.tmp`）。

### FR-2 跨目录另存时重算相对音频源路径

- 依据：data-models 14.3「音频源路径相对工程 JSON 文件目录解析（绝对路径直接用）」（`docs/requirements.md` v0.8.0 FR-3）；见 FR-2 定义的规则写入 17.2。当前 `editProject` 与 `session save` 直接 `ProjectJson::save(editor.project(), outPath)`，`audioSources[].path` 中的相对路径仍以**原工程文件**为基准，保存到另一个目录后按新目录解析，静默换源（issue #128 第 2 项）。
- 规则：
  - 新增内部规则（只在 CLI 层执行，不改 `ProjectJson::save` 签名、不改 `core`）：CLI 在 `edit` 与 `session save` 写盘前，把 `Project.audioSources` 中每个 `path` 按「旧基准目录（原工程文件所在目录）→ 新输出目录」重算相对路径；已经绝对路径的保持不变（`std::filesystem::path::is_absolute` 为真不改）；**旧基准未知（直接调用公开 `runSession`、会话没有工程文件路径）时跳过重算、不改任何 `path`**（v0.8.0 FR-5 的会话相对路径按进程 CWD 解析不受影响，也不把 CWD 当成工程基准）；`session <project.json>` 的 `save` 以命令行给出的工程文件目录为旧基准；
  - 重算：两边基准都先绝对化并规范化（`oldAbs = std::filesystem::absolute(oldBase).lexically_normal()`、`newAbs = std::filesystem::absolute(newBase).lexically_normal()`，按 `std::filesystem::path` 比较是否相同）；**相同（含相对/绝对写法不同的同一目录）不改动任何路径**；否则对相对的 `stored`：`abs = (oldAbs / stored).lexically_normal()`，`rel = abs.lexically_relative(newAbs)`；`rel` 为空（例如不同盘符）时写 `abs.generic_string()`（`/` 分隔 UTF-8）；`rel == "."` 时保留原字符串；重算只作用于一个**局部工程副本**并 `ProjectJson::save(copy, out)`（不修改 `Editor` 手中的 `Project`——架构红线 1，文档对象只经命令修改，且没有命令能改 `audioSources[].path`）；保存成功后会话的当前基准更新为 `newBase`（后续再次 `save` 以新基准为旧基准重算，内存工程的 `audioSources[].path` 保持原字符串）；保存失败时当前基准与内存工程均不变；
  - `runSession` 签名保持 `runSession(Editor&, istream&, ostream&, ostream&, AudioDeviceFactory)` 不变（不破坏 v0.5 冻结签名）；`cli/cli_app.cpp` 的 `run()` 在创建 `Editor` 之后、`runSession` 之前把原工程文件路径存入一个会话上下文（新内部 struct `SessionPaths { std::filesystem::path projectPath; }`，通过 `runSession` 的内部重载或 `SessionContext` 传递；公开 `runSession` 保持原签名并默认 `projectPath` 为空 → 跳过重算）。测试通过内部重载或 CLI 的 `session <project.json>` 路径验证。
  - 顶层 `edit <in> <commands> <out>`：旧基准 = `in.parent_path()`（为空按当前目录），新基准 = `out.parent_path()`（为空按当前目录）。
  - 重算只发生在保存（`edit` 写盘或 `session save`）；`render`/`play`/`session play` 的源解析规则不变。
- 验收：
  - `tests/cli_test.cpp` 新增：`a/take.wav`（+1000）与 `b/take.wav`（−1000）、`a/project.json` 引用 `take.wav`，`edit a/project.json batch.json b/edited.json` 只改名 → 输出 JSON 的 `audioSources[0].path` 重算为指向原 `a/take.wav` 的相对路径 `../a/take.wav`；`render b/edited.json` 首样本仍为 +1000；同目录另存（含 `edit ./a/project.json ... a/out.json`、`b/../a` 等相对/绝对等价写法）路径不变；目标目录无同名文件时重算结果仍指向原文件；绝对路径源保持绝对路径不变；`session <project.json>` 的 `save b/saved.json` 同样重算，随后 `save c/second.json` 以 `b/` 为旧基准再重算，且会话内存工程的 `audioSources[].path` 字符串不变（`query` 的输出不变）；直接调用公开 `runSession` 的 `save` 不改路径（`cliSessionBatchAudioCommandsAndSave` 的 `snare.wav` 保持原样）；保存失败（目标为目录）时当前基准与内存工程不变。
  - 既有 `tests/cli_test.cpp` 音频测试（`cliEditAudioCommandsAndQueryAudioSources` 等同目录、`cliSessionPlayAndRefreshReadAudioSources` 的绝对路径、`cliSessionBatchAudioCommandsAndSave` 的直接 `runSession` 无工程路径）保持通过。

### FR-3 SMF 非 UTF-8 文本（轨道名）：warning + 默认名，保证导入结果可读回

- 依据：v0.1.0 FR-6「MIDI → JSON → MIDI → JSON：两次得到的结果逐字段相等」隐含导入产物必须能被 `ProjectJson` 读回；`docs/data-models.md` 1.5 `FF 03` Track Name 只说「文本，放进 `SmfTrack.name`」，未规定编码。当前 `SmfReader` 的 `decodeText` 直接拷贝原始字节，`ProjectJson` 的 `quoteString` 把 ≥0x20 的字节原样输出，`nlohmann` 解析要求合法 UTF-8，导致 GBK/Shift-JIS 轨道名写出的工程打不开（issue #128 第 3 项）。本版补规格（17.3）。
- 规则：
  - `SmfReader` 解析层保持原样（`decodeText` 保留原始字节，`SmfTrack.name` 仍是原始字节串，解析层不做编码转换——v0.1.0 FR-1「解析层不改写任何值」）；
  - `importSmf` 在生成 `Track.name` 前检查 `smfTrack.name` 是否为合法 UTF-8（RFC 3629 严格规则：拒绝过长编码、代理区、超出 `U+10FFFF` 的字节序列、截断的多字节序列、孤立续字节）：合法则使用原名；空名用默认名 `Track <N>`（既有规则、不写 warning）；非空但非法 UTF-8 也替换为默认名 `Track <N>`（`N` 为源轨道序号，从 1 起），并写一条 warning：`SMF track <N>: non-UTF-8 track name replaced with "Track <N>"`（`report.warnings`，`midi2json` 以 `warning: ` 前缀输出到 stderr）；
  - `track.name` 默认名仍满足 `validateProject` 非空约束；导入结果永远可以 `ProjectJson::loadFile` 读回；
  - 不实现转码策略（GBK→UTF-8 等）；不做 `FF 01`/`FF 05` 等其他文本的导入（它们本就不进入 `Project`）。
- 验收：
  - `tests/io/midi_importer_test.cpp` 新增：有效 UTF-8 轨道名（含中文）保留；GBK 字节（`D2 F4 C9 AB`）与 Shift-JIS 字节与截断多字节序列 → `Track.name == "Track <N>"`、`report.warnings` 恰好一条含该消息、`ProjectJson::serialize` 后再 `ProjectJson::read` 相等；`midi2json` CLI 测试（新增）同样输入退出码 0、stderr 有 warning、`show` 输出文件成功；多轨时仅非法名的那条替换，序号按源轨道序号。
  - 既有 `tests/io/roundtrip_test.cpp` 与 `testdata/midi/鸟之诗.mid`（track 名 `zhu`/`ban`/`ban2` 为 ASCII）不受影响。

### FR-4 `Editor` 历史栈分配失败时不留部分状态

- 依据：`core/include/daw/core/editor.hpp` 注释「Any command failure ... leaves project, version and both stacks untouched; redo history is cleared only after the whole batch succeeds」与 `docs/requirements.md` v0.2.0 FR-2 验收「失败事务后 `version` 不变、内容不变」、v0.7.0 NFR-6「整批无副作用」；当前 `executeBatch` 在命令执行成功后 `++version_; pushUndo(std::move(snapshot)); redo_.clear();`——`pushUndo` 的 `std::deque::push_back` 可能抛 `std::bad_alloc`（此时 `project_`、`version_` 已改）；`undo()` 已 `pop_back` 后再 `redo_.push_back` 可能抛（`project_`、`undo_` 已改）；`redo()` 的 `pushUndo` 同理（issue #128 第 4 项）。
- 规则（17.4）：三个入口都必须先完成可能抛出的历史存储（以拷贝方式把当前工程写入目标栈），再以不抛出的移动/标量赋值提交状态；任何抛出后 `project()`、`version()`、`undoDepth()`、`redoDepth()` 与调用前完全相同：
  - `executeBatch`：命令在局部 `Project result = project_` 上执行（执行失败丢弃 `result`，`project_` 不变，既有行为）；成功后若 `undoLimit_ > 0`，先把事务前的 `project_` 拷贝入 `undo_`（`undo_.push_back(project_)`，可能抛 `std::bad_alloc`；抛错时 `project_`、`version_`、两栈均未改）；入栈成功（或 `undoLimit_ == 0` 不入栈）后提交：`project_ = std::move(result)`、`++version_`、`redo_.clear()`（**无论 `undoLimit_` 是否为 0，成功事务都清空 `redo_`**，v0.2.0 FR-2）、按 `undoLimit_` 裁剪 `undo_`（`pop_front` 不抛）；提交段全部不抛。
  - `undo`：若 `undo_` 为空返回 false；先把当前 `project_` 拷贝入 `redo_`（`redo_.push_back(project_)`，可能抛 `std::bad_alloc`；抛错时 `project_`、`version_`、两栈均未改）；入栈成功后提交：先算 `nextId = std::max(undo_.back().nextId, project_.nextId)`（恢复目标与当前工程的较大值，`project_` 此时仍是 pre-undo），再 `project_ = std::move(undo_.back())`、`undo_.pop_back()`、`project_.nextId = nextId`、`++version_`（全部不抛）。
  - `redo`：若 `redo_` 为空返回 false；读旧 `nextId = std::max(project_.nextId, redo_.back().nextId)`；若 `undoLimit_ > 0` 先把当前 `project_` 拷贝入 `undo_`（可能抛；`undoLimit_ == 0` 时不入栈、不分配）；入栈成功后提交：`project_ = std::move(redo_.back())`、`redo_.pop_back()`、`project_.nextId = nextId`、`++version_`（全部不抛）。
  - 不改变成功路径的语义：版本加 1、栈内容与 `nextId` 规则、`undoLimit` 裁剪、`undoLimit_ == 0` 时 `executeBatch` 仍清空 `redo_`；`setUndoLimit` 不抛。
- 验收（`tests/core/editor_test.cpp` 新增，使用 `tests/allocation_hook.hpp` 的 `failAllocationsAfter`）：
  - 逐分配点注入：对含 1 轨 1 clip 1 音符的工程分别构造 `Editor`（先做 0–6 次改名事务），记录 `project()`/`version()`/`undoDepth()`/`redoDepth()`；对 `executeBatch`（改名、分配新 ID 的命令）、`undo`、`redo` 分别以 `allowed = 0,1,2,...` 注入直到成功；每次捕获 `std::bad_alloc` 后调用 `clearAllocationFailure()` 并断言四个值与调用前完全相等（`project() == 原工程`，`Project::operator==` 覆盖全部字段）；循环以成功结束；失败后继续正常编辑/undo/redo 仍工作且结果与无注入时一致。
  - 既有 `editor_test.cpp` 全部断言不变。

### FR-5 `nextId` 上限：`allocateId` 在达到 `kMaxIdSequence` 时拒绝分配

- 依据：data-models 8.3「`nextId` 上限 `0xFFFFFFFF`（序号耗尽时分配失败）」与 8.4「`nextId` 在 `1..0xFFFFFFFF`，且大于所有已分配 ID 的序号」；`allocateId` 检查 `nextId > kMaxIdSequence`，当 `nextId == 0xFFFFFFFF` 时仍分配并把 `nextId` 变成 `0x100000000`（`Project.nextId` 为 `uint64_t`），随后 `validateProject` 报 `nextId must not exceed the maximum ID sequence (4294967295)`，保存失败且撤销后 `nextId = max(...)` 保留越界值（issue #128 第 5 项）。
- 规则（17.5）：`allocateId` 仅在 `1 <= nextId < kMaxIdSequence` 时分配 `formatId(kind, nextId++)`；`nextId >= kMaxIdSequence`（即 `nextId == 0xFFFFFFFF`）时抛 `std::out_of_range("ID sequence exhausted")`，不修改 `nextId`。因此最大可分配序号为 `0xFFFFFFFE`，分配后 `nextId == 0xFFFFFFFF`（合法、可通过校验）；再分配失败。`Validator` 的 `nextId <= 0xFFFFFFFF` 与「下一序号大于最大已用序号」规则不变；`nextId == 0xFFFFFFFF` 且最大已用序号为 `0xFFFFFFFE` 的工程合法。既有测试 `tests/io/project_json_test.cpp` 的 `allocateId(project.nextId = kMaxIdSequence) == "t4294967295"` 按此更新为抛 `std::out_of_range`（测试断言按 FR-5 修改，这是规格补全导致的既有测试更新，列入「既有断言更新清单」）。
- 验收：
  - `tests/core/document_test.cpp` 与 `tests/io/project_json_test.cpp` 更新/新增：`nextId = kMaxIdSequence - 1` 分配成功得 `t4294967294`、`nextId == kMaxIdSequence` 且 `validateProject` 为空；`nextId = kMaxIdSequence` 分配抛 `std::out_of_range`、`nextId` 不变；`Editor::executeBatch` 在 `nextId == kMaxIdSequence` 时 `add_track` 抛异常、整批回滚（工程、版本、历史不变）、之后 `ProjectJson::serialize(editor.project())` 成功；同批多对象分配跨越上限（`nextId = kMaxIdSequence - 1`，`add_track` + `add_clip`）失败回滚。
  - 既有 `tests/core/marker_test.cpp`/`effect_test.cpp` 的 `nextId == kMaxIdSequence` 校验断言不变。

### FR-6 JSON 入口拒绝原始 NUL 字节及其后的内容

- 依据：JSON（RFC 8259）中控制字符 U+0000..U+001F 不能以原始形式出现在字符串外或字符串内（字符串内的控制字符必须转义）；当前三处解析入口直接调用 `nlohmann::ordered_json::parse(begin, end)`，该库把原始 `0x00` 当作文档结束（`lexer.hpp` 的 `'\0'` 处理），于是 `src + "\0garbage"` 被当作完整合法文档解析成功（issue #128 第 6 项）。冻结契约：FR-3「必填字段缺失或类型错误抛错」「format/version/ppq 校验」；命令 JSON「非法 JSON」报 `Command JSON: invalid JSON: ...`；查询 JSON 同。
- 规则（17.6）：三个入口在调用 nlohmann 之前扫描整个输入（`std::string_view`）：若存在字节 `0x00`，不再解析，直接按各层既有「invalid JSON」错误路径抛错：`ProjectJsonError("Project JSON: invalid JSON: raw NUL byte in input")`、`CommandJsonError("Command JSON: invalid JSON: raw NUL byte in input")`、`QueryJsonError("Query JSON: invalid JSON: raw NUL byte in input")`（消息以各层既有前缀 + `invalid JSON: ` 开头，`cli` 顶层输出 `error: ...`、`edit` 不执行命令不写输出、`show`/`query` 退出码 1）。合法 JSON 字符串内的 `\u0000` 转义（6 个 ASCII 字符，不含原始 `0x00`）与文档末尾的正常空白继续合法。不改第三方库源码。`ProjectJson::deserialize`（内部用 `read`）与 CLI `runQueryFile` 读到的文本路径同样生效（它们都调用这三个入口）。
- 验收：
  - `tests/io/project_json_test.cpp`、`tests/io/command_json_test.cpp`、`tests/io/query_json_test.cpp` 各新增：合法 JSON 文本后追加原始 `\0` 与 `\0garbage` 均抛对应异常、消息为 `<前缀> invalid JSON: raw NUL byte in input`；仅普通 `garbage` 仍走 nlohmann 的既有 `invalid JSON:` 消息（不变）；含 `\u0000` 字符串的工程/命令/查询仍正常解析；文档末尾 `\n`/空格仍合法。
  - `tests/cli_test.cpp` 新增：含原始 `\0` 尾随的工程/命令文件 → `show` 退出码 1、stderr 以 `error: Project JSON: invalid JSON:` 开头；`edit` 不执行命令不写输出；`query` 退出码 1。

### FR-7 `eq` 效果按采样率校验频段频率

- 依据：data-models 15.3 `eq` 三段的 `w0 = 2π·f/Fs`、RBJ 系数公式在 `f >= Fs/2` 时处于不稳定区（`c = cos(w0)` 折叠、极点落在单位圆外）；15.2 参数表范围是静态表（`lowFreqHz` 20..2000、`midFreqHz` 100..10000、`highFreqHz` 1000..16000），未与 `Fs/2` 关联，`EffectProcessor::prepare` 只校验表范围；`Renderer::prepare` 的 `sampleRate <= 0` 只查正数（issue #128 第 7 项：16 kHz 下 `highFreqHz = 12000` 第 829 样本非有限值）。本版补规格 17.7。
- 规则：
  - 在 `EffectProcessor::prepare`（`engine/src/effects.cpp`）对 `eq` 的最终系数计算处增加检查：对每个**非恒等**频段（对应 `lowGainDb`/`midGainDb`/`highGainDb` 不为 0；恒等段按 15.3 不计算递推，不受 `f` 影响），若 `freqHz >= sampleRate / 2.0`（等价 `2.0 * freqHz >= sampleRate`，避免浮点除法误差），抛 `std::invalid_argument(prefix + "effect '" + effect.id + "' parameter '<name>' is out of range for sampleRate")`，`<name>` 为该频段频率参数名（`lowFreqHz`/`midFreqHz`/`highFreqHz`）；检查顺序 low → mid → high（与系数计算顺序一致），在任何系数写入 `temp` 之前或之后均可（`temp` 为局部对象，失败不提交）。
  - 恒等段（gain 为 0）不检查（即使 `freqHz >= Fs/2` 也仍旁通，保证 15.3「恒等段精确旁通」在低采样率下成立）；`eq` 三个 gain 全为 0 时任何合法频率参数都通过。
  - `validateEffectParameters`/`validateProject`/`buildRenderSnapshot` 不依赖采样率，不新增检查（15.2 参数表范围不变）；`Renderer::prepare` 的调用顺序（先 `validateEffect(effect, "RenderSnapshot: ")`、再 `EffectProcessor::prepare(effect, config.sampleRate, "RenderSnapshot: ")`；后者内部也会先调一次 `validateEffect`，静态表范围错误因此总在采样率检查之前）不变，只在其后增加按采样率的频段校验；错误前缀与既有 `RenderSnapshot: effect '<id>' parameter '<name>' is out of range` 区分（新增 `... is out of range for sampleRate`）。
  - `prepare` 失败保留旧 prepared 状态（v0.9.1 FR-2 规则）不变。
- 验收（`tests/engine/renderer_effects_test.cpp` 或 `tests/engine/render_snapshot_effects_test.cpp` 新增）：
  - `EffectProcessor::prepare`：16 kHz 下 `highFreqHz = 12000, highGainDb = 6` 抛 `std::invalid_argument`，消息 `RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate`（用 `Renderer::prepare` 或直接 `EffectProcessor::prepare` 带 `RenderSnapshot: ` 前缀）；`highFreqHz = 8000`（恰为 `Fs/2`）、`8001` 拒绝；`7999` 通过；48 kHz 下 `highFreqHz = 16000` 通过；`lowFreqHz`/`midFreqHz` 同类边界（16 kHz 下 `midFreqHz = 8000` 拒绝、`lowFreqHz = 2000` 通过）；恒等段（`highGainDb = 0`, `highFreqHz = 12000`）通过；三个 gain 全 0 且频率均超 `Fs/2` 通过。
  - 脉冲响应回归：16 kHz 下合法 `eq`（`highFreqHz = 7000, highGainDb = 6`）单位脉冲 4096 帧全部 `std::isfinite` 且峰值有界（< 10）；`Renderer::prepare` 拒绝后保留旧 prepared 状态（输出与旧状态一致）。
  - 既有 48 kHz 测试与 `renderer_effects_test` 全部保持通过。

### FR-8 导入 clip 长度覆盖最后一条控制事件

- 依据：data-models 8.6「导入器生成单 Clip……`lengthTicks` 取内容跨度（最大结束 tick − `startTick`）」与 12.1 半开窗口 `[clip.startTick, clip.startTick + clip.lengthTicks)` 的组合会丢弃位于右端点上的最后一条控制事件（issue #128 第 8 项：末尾 CC64 松踏板在 tick 960、音符到 240、clip 长度 960 → 控制事件被跳过）。13.5/8.6 未规定「内容含控制事件时右端点」的归属；本版修订 8.6（17.8）：控制事件需要独占一个 tick 位置。
- 规则：
  - `importSmf`（`io/src/midi_importer.cpp`）：`clipContentLength(clip)` 计算改为 `max(所有 note.startTick + durationTicks, 所有 control.tick + 1)`（每个控制事件占 `[tick, tick+1)`）；空事件集合返回 0；`clip.lengthTicks = min(clipContentLength(clip), kMaxTick - clipStart)` 不变（上限截断规则保留；若截断后最后控制事件在端点之外，为上限的自然结果）。
  - `ProjectJson` 的 v1 迁移（`migrateV1`，`io/src/project_json.cpp` 8.5 节规则）同步改为同一公式：`lengthTicks = max(max(note.startTick + durationTicks), max(control.tick + 1)) - clipStart`，零跨度仍取 1、上限 `kMaxTick - clipStart` 不变，与导入保持一致（v1 迁移原先 `max(control.tick)` 的口径相同缺陷）。`docs/data-models.md` 8.5 与 8.6 原文保留，由 17.8 覆盖。
  - 用户显式 `resize_clip` 缩短或手工构造的工程仍按半开窗口语义过滤（文档中 14.x/12.1 的窗口语义不变）；本 FR 只改导入器与 v1 迁移生成的 `lengthTicks`。
  - `midi2json` 输出、`render` 总帧数随之变化（末尾松踏板不再被丢弃）；`midi → JSON → MIDI → JSON` 语义往返仍成立：导入器两次都用同一公式重算（导出不写 clip 长度），第二次导入的 `lengthTicks` 与第一次相同，`tests/io/roundtrip_test.cpp` 的 `second.project == first.project` 不变；v1 迁移→导出→再导入（`tests/io/roundtrip_migration_test.cpp`）同理（`migrateV1` 与 `importSmf` 用同一公式）。既有 `tests/cli_test.cpp` 的 `cliMidiToJsonToMidiRoundTrips` 夹具无控制事件，不受影响。
- 验收：
  - `tests/io/midi_importer_test.cpp` 新增：issue #128 的 `pedal.mid` 字节（960 PPQ、120 BPM、tick 0 踏板+音符、240 松键、960 松踏板）→ `clip.lengthTicks == 961`、控制事件相对 tick 960 在窗口内、`buildRenderSnapshot`/`renderOffline` 得到 26400 帧（960 tick 延音到 960 + release 2400 帧 = 26400；48000 Hz、500000 us/quarter 下 1 tick = 25 帧：控制事件 960 在窗口内）；仅含单一控制事件 tick 0 的轨道 → `lengthTicks == 1`；只有控制事件且 tick 100 → `lengthTicks == 101`；音符结束晚于控制事件 → 仍取音符结束（例如 `midi_importer_test` 中 `importerCreatesSingleClipStartingAtEarliestEvent`：CC 在 480（相对 480）、音符结束 960 → 长度仍是 960，不变）；v1 迁移 `project_json_test` 的 `control tick 1500` 例子：原断言 `lengthTicks == 600` 更新为 `601`（列入既有断言更新清单），`controlEvents[1].tick == 600` 不变。
  - `tests/acceptance/acceptance_test.cpp` 中依赖 `lengthTicks` 的导入用例：`controls-only clip length is 0 when span is 0` 改为 `1`（`testPitchBendCombinationExhaustive`，全部控制事件在 tick 0）；`control-only clip length 400`（v1 迁移控制事件 200 与 600，start 200）更新为 `401`；`zero-span length 0 -> 1`（v1 迁移只有零时长音符、无控制事件）不变；`testAllControlEventsMapping` 的 `clip length 1020`（最后控制事件 1020 与音符结束 0 同轨）改为 `1021`（`max(0, 1020 + 1)`）；`testJsonShape` 的 `clip lengthTicks` `960` 改为 `961`（CC64 在 tick 960 与 NoteOff 同 tick：`max(960, 960 + 1)`）；`testImportIdAssignmentOrder` 的 `clip length 200`（音符结束 200、控制事件 0）不变；`testImportIdAssignmentOrder` 外的 `late clip length 400`（控制 200、音符结束 600）、`846/816` 等仅音符用例不变；其余逐条核对（只有控制事件在右端点或超出音符结束的用例会变）。

### FR-9 `session` 在设备线程退出后自动清理播放状态

- 依据：10.2 定义 `running()`「设备线程因错误退出后为 false」；11.5 定义「`active` 是会话层标记（持有非空 `PlaybackSession` 且 `device->start` 已被调用，不用 `PlaybackSession::playing()`）」与 `play` 规则「`active` 且未 `finished()` → `error: already playing`」；但 11.5 未规定设备线程先退出后的行为，实现按字面保持一致（issue #128 第 9 项）。本版补规格 17.9。
- 规则：
  - `runSession` 在每条**非空**命令行处理之前（`parseSessionLine` 返回 true 之后、命令分派之前，含 `quit`/`exit` 行）检查：若 `playback.isActive()` 且 `playback.device->running() == false`，执行 `playback.stopPlayback()` 风格的清理（`device->stop()`、销毁会话与设备、`active = false`；不输出 `stopped`，不输出任何错误），`SessionPlaybackConfig`（`loop`/`metronome` 会话配置）保留；之后该行命令按 `inactive` 语义处理（`status` 显示 `inactive`；`play` 走正常启动流程并重新调用 `deviceFactory()`；`stop` 输出 `not playing`；`batch`/`undo`/`redo` 不输出 `snapshot: updated`；`loop`/`metronome` 只更新配置不调用 `PlaybackSession`）。
  - 该检查不改变设备正常运行时的行为（`running()` 为 true 不变）；`play` 命令启动成功后设备随后退出：下一次任意命令（含 `status`/`play`/`stop`/`quit`）触发清理；`quit`/EOF 的收尾仍先 `stopPlayback()`。
  - 不在 `PlaybackSession` 增加 API；不改 `startPlayback` 的启动顺序（先建设备再读 WAV 的 v0.8.0 冻结顺序不变）。
- 验收（`tests/cli_test.cpp` 新增）：
  - 自定义设备（继承 `AudioDevice`，`start` 成功后 `running()` 立即为 false、不调用回调；参考 v0.9.1 测试的 `ExitingTestDevice`）：工程可渲染、`info = {48000,2,512}`；脚本 `loop 0 1920`、`metronome on`、`play`、`status`、`play`、`stop`、`play`、`quit`（或同类脚本）：第一次 `play` 输出 `playing: frames=<n> sampleRate=48000`；`status` 显示 `playback: inactive loop=on 0..1920 metronome=on`（清理不输出 `stopped`）；第二次 `play` 成功再次调用工厂（`factory.calls == 2`）并输出 `playing:`、loop/metronome 配置保留应用到新会话；`stop` 输出 `not playing`（已清理）；全部行无多余输出，`err` 为空。
  - 设备正常运行的既有 `cliSession*` 测试（含 `FakeDevice` `pump`）全部不变通过。

### FR-10 `TempoMap` 精确累计：等价分段不改变结果

- 依据：v0.2.0 FR-6「多段 tempo：跨段换算精确」；`docs/data-models.md` 9.5（tick → sample）与 17.10。当前 `TempoMap` 用 `long double` 累加每段起点秒数（`secondsPerTick(us)` 先除后乘），再乘以 `tick` 数，浮点舍入误差使「在 tick 960 插入一个与原速度相同的 tempo 事件」改变 3082 tick 处的帧数（96312.5 恰为半帧：单段 `long double` 略低 → 96312，分段略高 → 96313，issue #128 第 10 项）。v0.2.0 之前既有测试只检查了 333333 等样本，未覆盖半帧恰值。
- 规则（17.10）：`TempoMap` 内部改为精确整数累计（只用 64 位整数，不使用 GCC 专用扩展）：
  - 每段从 tick 0 起的经过时间用「微秒·tick 单位」整数 `U` 表示：`U(tick) = startU[s] + (tick − s.tick) × s.us`，`startU[s] = Σ_{i<s} (next(i).tick − i.tick) × i.us` 在构造函数里对事件数组逐段累加（`next(i).tick` 为下一段起点）。`tick` 先夹取：`tick < 0` → 0（既有规则），`tick > kMaxTick` → `kMaxTick`（新增规则，保证 `U` 不溢出）。
  - 溢出边界（`kMaxTick = 0x0FFFFFFF`、`us ≤ 0xFFFFFF`）：`U ≤ kMaxTick × 0xFFFFFF ≈ 4.50e15 < 2^52`，`uint64_t` 放得下；`D = ppq × 1e6 = 960 000 000`；`q = U / D ≤ 4.7e6`（23 位），`r = U % D < D`（30 位）。
  - `framesForTick(tick, sampleRate)`：对精确有理数 `U × sampleRate / D` 做 `llround` 半离零，只经 64 位整数：`U = q·D + r`；`whole = q × sampleRate`（`≤ 4.7e6 × (2^31−1) ≈ 1.0e16 < 2^54`，`uint64_t` 安全）；舍入项 `round = (2·r·sampleRate + D) / (2·D)` 的整数除法（`2·r·sampleRate + D < 2·9.6e8·2.1e9 + 9.6e8 ≈ 4.2e18 < 2^62`，`uint64_t` 安全；`D` 为偶数，该式与对 `r·sampleRate/D` 的 `llround` 半离零等价，恰半帧时向上）；结果 `whole + round`（`< 2^55`，不溢出、无饱和规则）。
  - `secondsForTick` 返回精确值 `U / D` 的正确舍入 `double`（把 `U` 以 `long double` 或 `double(U)` 除 `D` 得到，误差 ≤ 1 ULP）；`tickForSeconds` 契约不变（负/NaN → 0，有限正数按分段线性外推，`llround` 半离零）；`framesPerTick` 保持每段 `sampleRate × us / (ppq × 1e6)` 的 `double` 值（既有 `near` 断言不变）。
  - **等价分段不变性**：在任意 tick 插入一个 `microsecondsPerQuarter` 与所在段相同的事件不改变任何 tick 的 `U`（同一 `tick` 的精确值相同），从而 `secondsForTick`/`framesForTick`/`framesPerTick` 对所有 tick 结果与插入前完全一致。
  - 既有 9.5 文字「内部按 long double 精确秒数 llround」由 17.10 覆盖为「精确整数有理数后 llround 半离零」。
- 验收（`tests/core/tempo_map_test.cpp` 新增/更新）：
  - 单段 `{0, 625000}`、96 BPM、48000 Hz：`framesForTick(3082, 48000) == 96313`；在 960 与 1440 插入同速 625000 事件后 `framesForTick(3082, 48000)` 仍为 96313；`framesForTick(3072, 48000) == 96000`（无半帧）；对 1..9600 的所有 tick 与 7 个采样率、9 组速度的对照：单段与多插同速分段结果逐 tick 相等；与精确有理数基准（测试内用未经 q/r 分解的直接公式 `(2·(U·sampleRate) + D) / (2·D)` 计算，`U ≤ 9600 × 0xFFFFFF`、`sampleRate ≤ 192000` 时分子 `< 2^64`；不调用被测实现）在全部点上一致（含半帧边界）；`tick > kMaxTick` 按夹取到 `kMaxTick` 断言（`framesForTick(kMaxTick + 100, 48000) == framesForTick(kMaxTick, 48000)`）。
  - 既有 `tempoMapFramesForTickRoundsHalfAwayFromZero`、`tempoMapFramesForTickDoesNotAccumulateSegmentRounding`、`tempoMapMultiSegmentSecondsAndFrames`、`tempoMapRoundTripWithinOneTick` 等断言全部保持通过；`near(map.framesPerTick(...), ...)` 不变。
  - 使用 `TempoMap` 的渲染/自动化/音频 clip 测试若有半帧边界结果会变化：以现有测试逐一核对（若某既有断言因修正舍入而改变，列入既有断言更新清单并在 PR 说明）。

### FR-11 旁路（`enabled == false`）效果不参与 `locate` 的重置开销

- 依据：15.3「旁路与链：`enabled == false` 的效果不调用上述步骤、不更新其状态，输入原样传给下一个效果」；`Renderer::locate` 对全部效果 `processor.reset()`，`EffectProcessor::reset` 把 delay 的 `maxFrames = ceil(2.0·Fs)` 全 0、reverb 各 comb/allpass 缓冲全 0——旁路效果的状态从未被写过（`process` 直接返回），这些清零是空操作，且在极短循环（每次回调约 20 次回绕）下 8 个旁路 delay 即让 512 帧回调超出 10.67 ms 预算（issue #128 第 11 项）。实时路径预算属 NFR-1「实时线程纪律」的性能要求。
- 规则（17.11）：
  - `EffectProcessor::reset()`：`bypassed_ == true` 时直接返回（状态恒为初值：旁路效果从不更新状态，`prepare` 后即为初值，故等价）；`bypassed_ == false` 保持既有清零语义不变。
  - `EffectProcessor::process`：旁路路径不变（直接返回）。
  - 不改变任何输出（模型 == 视图：旁路效果对输入/输出/总帧数无影响；`locate(0)` 后从 0 渲染与从头渲染仍逐字节一致）；不改变 `prepare` 的校验与分配（旁路效果仍校验参数、仍预分配缓冲，见 v0.9.0 15.5）；不改变 `Renderer::locate` 对其他状态（voice、通道状态、automation 游标）的复位。
  - 仅此一处优化；不引入「有效长度」等其他优化（避免扩大范围）；`reset` 仍 `noexcept`、零分配。
- 验收（`tests/engine/renderer_locate_test.cpp` 与/或 `renderer_effects_test.cpp` 新增）：
  - 旁路 delay/reverb 在 `locate` 后输出与无该效果完全相同（`enabled: false` 的 delay 与空链输出逐字节相等，`locate(0)`/`locate(f)`/循环回绕后同样）；
  - 用分配计数钩子断言 `locate` 零分配（既有断言不变）；旁路效果 `reset()` 为 no-op 可通过「8 个旁路 delay 的 `locate` 连续 1000 次耗时上界」与「`enabled: true` 的 delay 仍复位（既有 `locate` 后输出与从头渲染一致」间接验证；
  - 性能回归（`tests/engine/playback_loop_switch_test.cpp` 或 `renderer_locate_test.cpp` 新增，仅作宽松上界断言）：重复 `locate` 对 8 条各含一个旁路 delay 的链不随延迟缓冲长度显著增长——测试断言 `locate` 调用 1000 次且 8 个旁路 delay（48000 Hz）耗时在宽松界内（如 < 50 ms，Debug 构建下），或直接断言旁路 `reset` 不写缓冲（通过相邻两次 `locate` 后 `renderBlock` 输出的确定性间接验证 + 计时上界）。计时断言用宽松上界避免 CI 抖动。
  - 既有 `renderer_effects_test.cpp` 的 `enabled == false` 跳过与状态不变用例、`renderer_locate_test.cpp` 的效果复位用例全部保持通过。

### FR-12 `SmfReader` 校验通道消息数据字节的 7 位范围

- 依据：`docs/data-models.md` 1.4 数据字节 `data1`/`data2` 范围 `0..127`、1.3「弯音在这里还是两个 7 位字节」；当前 `SmfReader` 用 `reader.u8(end)` 直接读取数据字节，不检查高位，`0xE0 0x80 0x00` 被接受并合成 `value = 128`；MIDI 规范中数据字节最高位必须为 0（高位为 1 是状态字节）。v0.1.0 FR-1「截断、头部缺失、长度越界、未知通道状态报错（`SmfParseError`）」未写明非法数据字节，本版补规格 17.12。
- 规则：
  - `SmfReader` 读取通道消息的数据字节（`data1`、`data2`，以及单字节消息的 `data1`；对显式状态与 running status 共用同一路径）时，若读到的字节 `>= 0x80`，抛 `SmfParseError("SMF: data byte out of range: 0xNN")`，`0xNN` 为两位小写十六进制（如 `0x80`、`0xff`），发生在该事件的任何状态更新之前（解析失败，整个 `parse`/`readFile` 失败）；`reader.pendingDataByte` 统一封装。
  - 不套用于：元事件数据与长度、SysEx 数据与长度、系统消息数据（`0xF1`/`0xF2`/`0xF3` 的跳过路径不检查）、VLQ delta time（VLQ 每字节高位是延续位，按既有 `vlq` 解析）。
  - running status：`data byte without running status`（既有）判断在数据字节范围检查之前；状态字节本身（`>= 0x80`）按既有状态分派（未知状态报既有 `unsupported channel status`/`unsupported system status`）。
- 验收（`tests/io/smf_reader_test.cpp` 新增）：
  - `0xE0 0x80 0x00`（低字节非法）与 `0xE0 0x00 0x80`（高字节非法）与 `0x90 0x80 0x64`（NoteOn 数据非法）与 `0xC0 0x80`（单字节消息数据非法）分别抛 `SmfParseError`，消息为 `SMF: data byte out of range: 0x80` 等；running status 下的两字节与单字节消息数据字节 `>= 0x80` 同样报错（此时状态取 running status）；`0xFF`/`0xF0` 等元/SysEx 的 payload 含 `0x80` 字节仍合法（如轨道名含 UTF-8 字节）；`0xF2` 系统消息数据含 `0x80` 不报错（既有跳过路径）；合法数据字节 `0x7F` 与 `0x00` 正常。
  - 既有 `tests/io/smf_reader_test.cpp` 与 `roundtrip_test` 的 SMF 字节夹具全部保持通过（不会构造非法数据字节）。

## 对 issue #128 各条的回应

下表逐条回应 GitHub issue #128 的 16 项（编号沿用 issue 内的小节顺序）。结论类别：**已修复**（v0.9.2 实现修复，含「先补规格再同步实现」）、**设计**（冻结文档已明确规定的取舍，非 bug，不改）、**规格缺口**（v0.9.2 补文档约束但不改算法，或留待后续设计决策）。

| issue #128 条目 | 结论 | 依据 / 处理 |
|---|---|---|
| 1 保存/导出覆盖已有的同名 `.tmp`、失败也能复现、替换先删目标 | 已修复（FR-1） | v0.1.0 FR-3「临时文件加原子替换」、3.3「写到一半失败不会留下损坏的 JSON」、NFR-6「不留半成品」；当前固定 `path + ".tmp"` 与 `remove(path)` 重试违背原意。FR-1 改为独占创建唯一临时文件、只清理自己的文件、替换不先删旧目标；16.4 的目录检查统一到三处入口创建临时文件之前（17.1） |
| 2 跨目录另存无提示改用另一份同名 WAV | 已修复（补规格 + 实现）（FR-2） | 14.3「相对路径相对工程 JSON 文件目录解析」未规定另存到新目录时 `audioSources[].path` 的基准；本版在 17.2 补规则（跨目录另存重算为相对新目录的路径，绝对路径不变，同目录不改），`edit` 与 `session save` 同步实现 |
| 3 GBK/Shift-JIS 轨道名导入成功但工程 JSON 打不开 | 已修复（补规格 + 实现）（FR-3） | 1.5 `FF 03` 未规定编码，`quoteString` 输出原始字节使 JSON 非法 UTF-8，违背「导入产物可被 `ProjectJson` 读回」；17.3 补规则：非 UTF-8 轨道名以警告替换为默认名 `Track <N>`，不转码 |
| 4 历史栈分配失败时 `executeBatch`/`undo`/`redo` 部分生效 | 已修复（FR-4） | `editor.hpp` 注释契约「leaves project, version and both stacks untouched」与 v0.2.0 FR-2 验收「失败事务后 `version` 不变、内容不变」、v0.7.0 NFR-6「整批无副作用」；FR-4 改为先完成可抛的历史存储再提交状态；分配失败注入逐点测试 |
| 5 `nextId` 达上限后新增对象、撤销也无法恢复可保存状态 | 已修复（FR-5） | 8.3「上限 `0xFFFFFFFF`（序号耗尽时分配失败）」与 8.4「`nextId` 在 `1..0xFFFFFFFF` 且大于所有已有序号」；`allocateId` 差一导致 `nextId` 可越界。FR-5 在 `nextId == kMaxIdSequence` 时拒绝分配；最大可分配序号 `0xFFFFFFFE`，`0xFFFFFFFF` 是合法的下一序号且校验/保存通过（17.5） |
| 6 三种 JSON 入口忽略原始 NUL 字节及其后内容 | 已修复（FR-6） | JSON 语法不允许未转义控制字符；当前 nlohmann 把原始 `0x00` 当文档结束。FR-6 三入口先扫描并报各层既有 `invalid JSON: raw NUL byte in input`；`\u0000` 转义与末尾空白仍合法（17.6） |
| 7 16 kHz 下 EQ 接受 12 kHz 高架频率、脉冲响应发散 | 已修复（补规格 + 实现）（FR-7） | 15.2 静态参数表未与 `Fs/2` 关联，15.3 的 RBJ 公式在 `f >= Fs/2` 不稳定；17.7 补规格：`EffectProcessor::prepare` 对非恒等频段检查 `freqHz < Fs/2`，超出抛 `... parameter '<name>' is out of range for sampleRate`；恒等段不受影响 |
| 8 导入片段末尾 CC64 松踏板被窗口排除、示例少 375 ms | 已修复（修订 8.6 + 实现）（FR-8） | 8.6「内容跨度」与 12.1 半开窗口的组合丢弃位于右端点的最后控制事件；17.8 修订为控制事件占 `[tick, tick+1)`：`lengthTicks` 取 `max(音符结束跨度, 最后控制事件相对 tick + 1)`（上限截断不变），导入器与 v1 迁移同步 |
| 9 `session` 设备线程退出后仍 active、再次 `play` 被拒 | 已修复（补规格 + 实现）（FR-9） | 11.5 只定义 `active` 标记与 `play`/`stop` 规则，未规定设备先退出；10.2 已定义 `running()` 变 false。17.9 补：每条命令前检查 `device->running()`，退出则清理为 inactive（不输出 `stopped`）、保留 loop/metronome 配置，之后 `play` 可重新启动 |
| 10 插入同速 tempo 事件使渲染总长变一帧 | 已修复（FR-10） | v0.2.0 FR-6「跨段换算精确」、9.5；`long double` 累加误差在半帧恰值改变舍入。FR-10 改为精确整数/有理数累计并做半离零 `llround`，等价分段对所有 tick 结果完全一致（17.10） |
| 11 极短循环反复清空已关闭的 delay 缓冲、回调超时 | 已修复（FR-11） | 15.3「`enabled == false` 不更新其状态」本即说明旁路效果状态恒为初值，`locate` 仍清零长缓冲是可观测的实时性能缺陷（NFR-1 实时线程纪律预算）；FR-11 `reset()` 对旁路效果直接返回（17.11），不引入其他优化 |
| 12 弯音数据字节 `0x80` 被当成合法值 | 已修复（补规格 + 实现）（FR-12） | 1.4 数据字节范围 `0..127`、1.3 两 7 位字节；MIDI 规范数据字节最高位为 0。17.12 补：读数据字节时 `>= 0x80` 抛 `SMF: data byte out of range: 0xNN`（元/SysEx/系统消息/VLQ 不套用） |
| 13 静音轨占满 64 声部后可听轨无声 | 设计 | 9.5 冻结规则「`NoteOn` 找空闲 `Voice`（满 64 时忽略新音符并计数）」与 9.3「`audible` 先算好放进 `RenderTrack`」：声部分配按事件顺序先到先得、`audible` 在混音阶段生效，实现与文档一致；「`audible == false` 的轨道不分配 voice」会改变 `ignoredNoteOns` 与抢占语义，属后续规格改进（ADR-0010 决策 1 记录为后续改进候选） |
| 14 同 tick 同控制器按数值重排 | 设计 | 8.2 冻结 `controlEvents` 规范顺序（`tick → type → channel → number → value → program` 升序），v0.6.0 起快照稳定排序保持该顺序；保留事件写入先后需引入顺序字段并改排序校验/旧工程兼容/导出，属规格修订（ADR-0010 决策 1） |
| 15 同通道同音高嵌套音符 SMF 往返歧义 | 规格缺口（补文档约束） | v0.1.0 FR-6「JSON → MIDI → JSON 对满足约束的 `Project` 逐字段相等」未写明约束；SMF 普通 NoteOff 不带实例 ID，同通道同音高嵌套无法无损表达。v0.9.2 在 `docs/requirements.md` v0.1.0 FR-6 之后的 17.13 与 README 写明往返保证范围（同一通道同一音高不得嵌套/重叠才保证无损）；不改导出算法、不加 `ExportReport` 字段（ADR-0010 决策 6） |
| 16 合并普通 MIDI 片段恢复被裁掉的音符 | 设计 | 13.5 冻结 `merge_clips`：`lengthTicks = first + second`，second 的事件按相对位置移入 first；「窗口外内容保留但隐藏」是 `docs/data-models.md` 8.2 与 `docs/requirements.md` v0.6.0 FR-1（12.1 展开规则）的冻结模型——合并扩大窗口后旧内容可见是该模型的直接结果，实现与文档一致；改变需「保持原听感」新模式，属后续规格变更（ADR-0010 决策 1） |

## 非功能需求

- NFR-1 确定性：除 FR-2（另存路径重算）、FR-8（导入 clip 长度）、FR-10（半帧舍入修正）外，正常输入下的渲染、JSON、命令/查询与 CLI 输出与 v0.9.1 逐字节一致；`TempoMap` 精确化后等价输入结果稳定。FR-11 不改变旁路效果输出；实时路径仍零分配、无锁、无 IO、不抛异常（`reset` 保持 `noexcept`）。
- NFR-2 跨平台：Linux CI 与 Windows MinGW 均构建通过；独占创建在 Windows 用 `_wfopen(..., L"wbx")`、其他平台 `std::fopen(..., "wbx")`（`"wbx"` 为 C11 模式），`std::filesystem::rename` 在两平台一致（Windows `MOVEFILE_REPLACE_EXISTING` 直接替换普通文件）；`TempoMap` 精确算法只用 64 位整数（不用 `__int128`，Clang/NDK 可编译）。FR-2 的路径重算用 `std::filesystem::path::lexically_relative`（不访问文件系统）。
- NFR-3 测试：FR-1..FR-12 均有自动化测试；FR-4 用 `tests/allocation_hook.hpp` 逐分配点注入；FR-7/11 有边界与性能回归；独立黑盒验收套件追加 v0.9.2 可见行为检查（非 UTF-8 轨道名导入警告、末尾 CC64 渲染帧数、原始 NUL 拒绝、`edit` 跨目录另存同源等）。
- NFR-4 依赖：不新增第三方依赖；`core`/`engine` 不依赖平台 API；`engine` 不碰文件系统。
- NFR-5 性能：FR-11 保证极短循环下旁路效果 `locate` 不随缓冲长度增长（测试给宽松上界）；其余性能项（逐字节读、按 ID 线性查）不在本版。
- NFR-6 错误处理：新增错误均为既有异常类型（`ProjectJsonError`/`CommandJsonError`/`QueryJsonError`/`SmfParseError`/`std::invalid_argument`/`std::out_of_range`/CLI `error:`）；任何失败不留下半成品文件、不留下本次临时文件；`edit` 失败不执行命令不写输出。

## 约束与假设

- 只改本文件的 FR-1..FR-12 与第 17 节规格；issue #128 的第 13/14/15/16 项按回应表不改算法。
- `daw.project` 仍为 schema v5；命令 JSON 仍 47 个 op；查询 op 仍 10 个；新增错误消息只有 FR-3 的 warning、FR-6 的 `invalid JSON: raw NUL byte in input`、FR-7 的 `is out of range for sampleRate`、FR-12 的 `data byte out of range: 0xNN`。
- 既有断言更新清单（规格修订导致的既有测试更新，其他既有断言不改）：`tests/io/project_json_test.cpp` 的 `allocateId(project.nextId = kMaxIdSequence)` 断言改为抛 `std::out_of_range`（FR-5）、`v1MigrationShiftsRelativeTicksAndClampsLength` 的 `lengthTicks == 600` → `601`（FR-8）；`tests/acceptance/acceptance_test.cpp` 的 `testPitchBendCombinationExhaustive` 的 `controls-only clip length is 0 when span is 0` → `1`、`testV1MigrationEdgeCases` 的 `control-only clip length 400` → `401`、`testAllControlEventsMapping` 的 `clip length 1020` → `1021`、`testJsonShape` 的 `clip lengthTicks` `960` → `961`（FR-8）；任何因 `TempoMap` 半帧舍入修正而变化的既有 `framesForTick` 断言（FR-10，实现时逐一核对后列入 PR 描述）。`tests/io/roundtrip_test.cpp`、`roundtrip_migration_test.cpp`、`tests/cli_test.cpp` 的既有断言不变。
- FR-2 的旧基准目录：`edit` 取输入工程文件目录；`session` 取创建会话时的 `session <project.json>` 参数目录（`runSession` 公开签名不变，内部上下文传递）；直接调用公开 `runSession`（无工程路径）时跳过重算、不改任何 `path`（v0.8.0 FR-5 的会话相对路径按 CWD 解析不变）。
- 不处理 `split_clip`/`merge_clips` 与循环 MIDI clip 的组合（v0.9.1 已列为规格缺口，v0.9.2 不变）；SMF 同 tick 导出顺序与窗口/循环处理不变；`session` 相对路径按 CWD（v0.8.0 FR-5）不变。
- FR-10 的精确算术实现：`U`（`≤ 4.5e15`）、`q`、`whole = q × sampleRate`（`< 2^54`）、`2·r·sampleRate + D`（`< 2^62`）全部在 `uint64_t` 内，无 128 位、无饱和规则；实现只用 64 位整数（不依赖 GCC 专用扩展）；结果必须与精确有理数一致。

---

# 需求文档：Android 音频后端（v0.10.0）

- 状态：已实现并发布（v0.10.0，2027-01-01）；设计已确认（2027-01-01 冻结）
- 日期：2027-01-01
- 设计依据：`docs/decisions/0011-android-audio-decisions.md`、`docs/data-models.md` 第 18 节。
- 来源：`docs/roadmap.md` 第 4 节阶段 8「Android 音频后端」（Oboe/AAudio 后端、后台播放、生命周期适配；自动保存与崩溃恢复；CI 加 Android NDK 交叉编译）。本版本在 `daw-core` 仓库边界（不含 Android 应用壳、UI、Gradle/Kotlin、权限、生命周期代码）内做库级部分，范围收窄为：`platform` 的 AAudio 后端、`io` 的自动保存槽与字节入口、库级生命周期约定、Android NDK 交叉编译 preset。

本节术语：自动保存槽（autosave slot，磁盘上一个独立的自动保存文件，内含代际号与一份完整 `daw.project` 文本）、代际号（generation，每次成功写入自增 1 的正整数）、AAudio 函数表（`AaudioApi`，把 AAudio C API 的函数指针抽成可注入的表，使设备实现能在非 Android 平台上用假实现测试）、生命周期约定（库对 Android 壳在音频焦点变化、设备热插拔、前后台切换时调用哪些接口的书面约定；壳不在本仓库）。

## 目标

在仓库边界内完成阶段 8 的库级部分：

1. `platform` 提供 Android 的 AAudio 音频后端（API 26+、共享模式、float32 双声道、数据回调与错误回调；`running()` 在设备断连或错误后为 false；设备可以重新创建），并把 AAudio 调用抽象为可注入的函数表，使核心逻辑可在开发机（Windows/Linux）用假 AAudio 实现做单元测试；
2. `io` 提供自动保存槽（`AutoSave::write`/`read`/`exists`/`remove`）与 `ProjectJson` 的字节数组读写入口（供 Android 存储访问框架 SAF 等在壳层以字节流读写工程），恢复入口只接受完整有效的工程文档，写入沿用 17.1 的原子写规则；
3. CLI 增加 `autosave save` / `autosave recover` 两个黑盒入口，使自动保存与恢复能被独立黑盒验收套件验证；
4. 写明库级生命周期约定（焦点丢失、设备断连、前后台切换时壳应调用什么；库不自动暂停/恢复）；
5. 增加 `android-arm64` 交叉编译 preset（NDK Clang），交叉编译 `core`、`io`、`engine`、`platform` 四个静态库通过。

不改 `daw.project` schema（仍 v5）、命令 JSON（仍 47 个 op）、查询 op（仍 10 个）、正常输入下的渲染/JSON/CLI 输出与既有测试断言（新增命令与新增 API 除外）。

## 范围

### 做（v0.10.0）

- `platform`（FR-1）：新头文件 `platform/include/daw/platform/aaudio_device.hpp`（`AaudioApi` 函数表、AAudio 常量、`createAaudioAudioDevice(const AaudioApi&)`）；`platform/src/aaudio_device.cpp`（平台无关的 `AaudioDevice` 实现，使用函数表，所有平台编译）；`platform/src/audio_device_aaudio.cpp`（仅 `ANDROID` 编译：把真实 AAudio C API 包装为 `AaudioApi`，`createDefaultAudioDevice()` 返回 `createAaudioAudioDevice(realAaudioApi())`）；`platform/CMakeLists.txt` 的 `ANDROID` 分支（链接 `aaudio`）。
- `io`（FR-2）：`io::AutoSave`（`io/include/daw/io/autosave.hpp`、`io/src/autosave.cpp`，加入 `daw_io`）：自动保存槽的写/读/存在/删除；`ProjectJson::toBytes` / `ProjectJson::fromBytes` 字节入口。
- `cli`（FR-3）：`daw_cli autosave save <project.json> <slot>` 与 `daw_cli autosave recover <slot> <out.json>`；`printUsage` 增加两行。
- `platform`/文档（FR-4）：库级生命周期约定写入 `docs/data-models.md` 18.5 与 `audio_device.hpp`/`aaudio_device.hpp` 注释；测试用假 AAudio 函数表验证错误回调后 `running()` 为 false、可重新创建新设备。
- CMake（FR-5）：`CMakePresets.json` 增加 `android-arm64` configure/build preset；顶层 `CMakeLists.txt` 在 `ANDROID` 时跳过 `cli/` 与 `tests/`；`platform/CMakeLists.txt` 增加 `ANDROID` 分支。
- 测试：新增 `tests/platform/aaudio_device_test.cpp`（假 AAudio 函数表 + `createAaudioAudioDevice`）、`tests/io/autosave_test.cpp`、`tests/io/project_json_test.cpp` 追加字节入口用例、`tests/cli_test.cpp` 追加 `autosave save/recover` 用例；独立黑盒验收套件追加 `autosave save`/`autosave recover` 检查（`tests/acceptance/acceptance_test.cpp`）。
- 文档：`docs/data-models.md` 第 18 节、`docs/decisions/0011-android-audio-decisions.md`、`docs/backlog.md` 表 A-1..A-5、`docs/roadmap.md`、`CLAUDE.md`、`README.md` 同步。

### 不做（v0.10.0 非目标）

- 不引入 Oboe（新第三方依赖）或其他新依赖；`platform` 只用 NDK 自带的 `aaudio` C API（API 26 起）。
- 不改 CI（`.github/workflows/ci.yml` 保持只跑 `ubuntu-latest` 的 `dev` preset；NDK 交叉编译由开发机 `android-arm64` preset 验证，是否加入 CI 另行立项）。
- 不在本仓库创建 Android 应用壳、Gradle/Kotlin 工程、JNI 绑定、权限/前台服务、SAF 的 URI 解析；`AutoSave` 与字节入口只处理字节与本地文件路径。
- 不实现真机播放验证、不安装 Android 模拟器（本机无模拟器/真机）；真机播放与前后台切换由未来的 Android 壳验收，本版本的退出标准只覆盖库级可验证部分（见下文「退出标准说明」）。
- 不做发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象（阶段 7 推迟项，另立后续版本）；不做阶段 6 推迟的流式磁盘读取、时间拉伸/变调；不做撤销历史的持久化（roadmap §2.1 已定只做自动保存槽与恢复入口，undo 历史仍只在内存）。
- 不改 `PlaybackSession`/`Renderer`/`ClickTrack`/`core` 的现有行为与任何既有测试断言；`project_json`/`wav_writer`/CLI 原子写实现不改（`AutoSave` 按 17.1 规则自行实现，不重构为公共 helper）。
- 不自动在后台停顿/恢复播放、不自动触发自动保存（由壳或 CLI 调用方决定时机；库只提供 API 与约定）。

## 退出标准说明（范围界定）

`docs/roadmap.md` 阶段 8 原退出标准为「真机播放；NDK 交叉编译通过；切后台/回前台状态正确；恢复后工程可继续编辑」。其中：

- **NDK 交叉编译通过**：本版本直接用 `android-arm64` preset 在开发机验证（NDK 28.2.13676358）。
- **恢复后工程可继续编辑**：由 `AutoSave` 单元测试（读取槽 → 构造 `Editor` → 继续 `executeBatch` → 序列化）与 CLI/验收套件 `autosave save`/`recover` 验证。
- **真机播放、切后台/回前台状态正确**：本仓库不含 Android 壳，本机也没有模拟器或真机，**本版本不在本机验证**。库级可验证部分改为：假 AAudio 函数表上验证「错误回调/断连后 `running()` 变为 false、`stop()` 安全幂等、可用同一函数表重新创建新设备」；真机播放与前后台切换留待未来的 Android 壳验收。这是有意的范围界定（ADR-0011 决策 1），不是遗漏。

## 功能需求

### FR-1 Android AAudio 音频后端（`platform`）

- 依据：`docs/data-models.md` 10.2（`AudioDevice` 抽象：`info`/`running`/`start`/`stop`、`AudioDeviceInfo`、`AudioRenderCallback`）、`docs/roadmap.md` 阶段 8、`docs/roadmap.md` §2.1；`docs/data-models.md` 18.1–18.2。
- 新头文件 `platform/include/daw/platform/aaudio_device.hpp`（公开 API，所有平台可用）：
  - 类型：`using AaudioBuilderHandle = void*; using AaudioStreamHandle = void*; using AaudioResult = std::int32_t; using AaudioDataCallbackResult = std::int32_t; using AaudioStreamState = std::int32_t;`
  - 回调类型（与 AAudio 一致）：`using AaudioDataCallback = AaudioDataCallbackResult (*)(AaudioStreamHandle stream, void* userData, void* audioData, std::int32_t numFrames);`、`using AaudioErrorCallback = void (*)(AaudioStreamHandle stream, void* userData, AaudioResult error);`
  - `struct AaudioApi`：函数指针表，字段覆盖 `createStreamBuilder`、`builderDelete`、`setDirection`、`setSharingMode`、`setFormat`、`setChannelCount`、`setSampleRate`、`setPerformanceMode`、`setDataCallback`、`setErrorCallback`、`openStream`、`streamClose`、`requestStart`、`requestStop`、`waitForStateChange`、`getState`、`getSampleRate`、`getChannelCount`、`getFormat`、`getBufferSizeInFrames`、`convertResultToText`（函数签名见 18.1；每个字段都是裸函数指针，可注入假实现）。
  - 常量（与 NDK `<aaudio/AAudio.h>` 数值一致，见 18.1）：`kAaudioOk = 0`、`kAaudioErrorBase = -900`、方向 `kAaudioDirectionOutput = 0`、格式 `kAaudioFormatPcmFloat = 2`、共享模式 `kAaudioSharingModeShared = 1`、性能模式 `kAaudioPerformanceModeLowLatency = 12`、流状态 `kAaudioStateOpen = 2`、`kAaudioStateStarting = 3`、`kAaudioStateStarted = 4`、`kAaudioStateStopping = 9`、`kAaudioStateStopped = 10`、`kAaudioStateClosing = 11`、`kAaudioStateClosed = 12`、回调结果 `kAaudioCallbackContinue = 0`、`kAaudioCallbackStop = 1`、`kAaudioUnspecified = 0`。
  - `std::unique_ptr<AudioDevice> createAaudioAudioDevice(const AaudioApi& api);`（工厂；在 API 表中任一必填函数指针为空时抛 `std::invalid_argument("aaudio: API function table is incomplete")`）。
- `platform/src/aaudio_device.cpp`（所有平台编译，无 AAudio 头文件依赖）：`AaudioDevice final : public AudioDevice`，按 `docs/data-models.md` 18.2 的规则：
  - **构造（工厂）**：`createStreamBuilder` → 设置 direction=OUTPUT、sharing=SHARED、format=PCM_FLOAT、channelCount=2、sampleRate=AAUDIO_UNSPECIFIED、performanceMode=LOW_LATENCY → `setDataCallback` 与 `setErrorCallback`（`userData` 指向设备对象；两函数均为必填）→ `openStream` → `builderDelete`（无论成败都要删 builder）→ 读 `getSampleRate`（必须 `> 0`）、`getChannelCount`（必须 `== 2`）、`getFormat`（必须 `== PCM_FLOAT`），不满足时关闭流并抛 `std::runtime_error("aaudio: device format is not float32 stereo")`；否则 `info = {sampleRate, 2, max(1, llround(0.02 × sampleRate))}`，同时把该值初始化为 `bufferFrames_`（启动前 `bufferFrames` 为 20 毫秒请求值、恒 ≥ 1，与 WASAPI 同口径）。任何 AAudio 调用失败抛 `std::runtime_error("aaudio: <operation> failed: <convertResultToText(result)>")`：`<operation>` 只取检查返回值并抛错的 `createStreamBuilder`/`openStream`/`requestStart`；文本取 `convertResultToText(result)`，函数表该项为空或其返回为空指针/空串时消息省略 `: <text>`，即 `aaudio: <operation> failed`；`requestStop`/`streamClose` 的返回值在 `stop()` 中忽略。
  - **`start(callback, context)`**：每个设备实例只能尝试 `start` 一次（与 WASAPI `startedOnce_` 同序：先判 once-only 标记并置位，再查空回调）；已尝试过（无论前次成功、失败、空回调或已 `stop`）→ `std::runtime_error("aaudio: device can only be started once")`；`callback == nullptr` → `std::runtime_error("aaudio: callback must not be null")`（同样消耗唯一机会）；在 `requestStart` 之前读取 `getBufferSizeInFrames(stream)`，`> 0` 取该值、否则取 20 毫秒请求值（`max(1, …)`），写入 `bufferFrames_` 与 `info().bufferFrames`（此后不变）；`requestStart` 失败 → 抛 `aaudio: requestStart failed: ...`、`running()` 保持 false（once-only 标记保持置位）；成功后 `running()` 为 true。`info().bufferFrames` 取 `getBufferSizeInFrames` 作为 10.2 契约里的实际缓冲帧数（不使用 `getFramesPerDataCallback`）。
  - **数据回调**：若回调已禁用（`stop` 开始后）或错误已发生，向 `audioData` 填零（`numFrames × 2` 个 float）并返回 `kAaudioCallbackStop`，不调用宿主回调；否则按 `bufferFrames_` 分块依次调用宿主回调（不变量 `bufferFrames_ >= 1`，每块 `1 <= chunk <= bufferFrames_`；`numFrames <= bufferFrames_` 时一次调用），返回 `kAaudioCallbackContinue`。数据回调线程上不分配、不加锁、不做 IO、不抛异常（红线 3）；只使用原子量与固定成员。
  - **错误回调**：只记录错误码并把 `running` 置 false（`std::atomic`）；不调用任何 AAudio 控制函数（AAudio 文档禁止在错误回调里 `requestStop`/`close`/`waitForStateChange`）。
  - **`running()`**：`start` 成功且未 `stop` 且未发生错误回调时为 true；`start` 之前、`stop` 之后、错误回调之后为 false。
  - **`stop()`**：`noexcept`、幂等；未 `start` 过也可调用（关闭流）。按 `docs/data-models.md` 18.2 的步骤 1–5 执行（置回调禁用（数据回调此后只补零并返回 STOP） → `requestStop`（忽略失败）→ 轮询 `getState`/`waitForStateChange` 至 `STOPPED`/`CLOSED`/`STOPPING`（单次等待 100 ms、至多 50 次）→ 等待在飞回调计数归零（数据回调入口递增、出口递减原子计数；控制线程 `while (inCallback_.load(acquire) != 0) yield`，**无上界**——不能超时后继续 `streamClose`，否则 `stop()` 返回后回调仍可能访问已销毁的宿主会话，违反 10.2 与 10.6）→ `streamClose`（忽略返回值并置空流指针，此后不再调用该流的任何函数，**不在 `streamClose` 之后再 `getState`**））→ `running` 置 false。`stop()` 返回后不再调用宿主回调（与 10.2 既有契约一致）。析构时若未 `stop` 则自动调用 `stop()`。
  - **设备断连/重建**：错误回调后 `running()` 为 false；调用方按 10.6 的对象生命周期约束停止并销毁：`device->stop()` 必须返回后才能销毁 `PlaybackSession` 与设备（`session->stop()` 可选，在 `device->stop()` 之前或之后皆可，如 CLI 的 `play` 为 `session.stop()` 再 `device->stop()`、`session` 的 `stopPlayback()` 为先 `device->stop()` 再销毁会话），由调用方决定是否重建；再次调用 `createDefaultAudioDevice()`（或 `createAaudioAudioDevice(api)`）得到新的设备实例；旧设备 `stop()`/析构安全（幂等）。
- `platform/src/audio_device_aaudio.cpp`（仅 `ANDROID` 编译）：把 NDK `<aaudio/AAudio.h>` 的 C 函数包装为 `AaudioApi`（每个函数一个薄适配层；回调指针类型直接兼容），实现 `std::unique_ptr<AudioDevice> createDefaultAudioDevice() { return createAaudioAudioDevice(realAaudioApi()); }`；`realAaudioApi()` 中全部必填函数非空（编译期由 `aaudio` 库提供，API 26 起）。
- `platform/CMakeLists.txt`：`if(ANDROID)` → 源码 `src/aaudio_device.cpp`、`src/audio_device_aaudio.cpp`，`target_link_libraries(daw_platform PRIVATE aaudio)`；`elseif(WIN32)` → 既有 WASAPI 分支 + `src/aaudio_device.cpp`；`else()` → 既有 `src/audio_device.cpp`（抛错桩）+ `src/aaudio_device.cpp`。`audio_device.cpp` 不在 `ANDROID` 编译。
- 不改 `AudioDevice` 接口（10.2）与 `AudioDeviceInfo`/`AudioRenderCallback`；Windows WASAPI 行为不变；Linux 上 `createDefaultAudioDevice()` 仍抛 `std::runtime_error`。
- 验收（新 `tests/platform/aaudio_device_test.cpp`，加入 `tests/CMakeLists.txt`；使用测试内假 AAudio 函数表 `tests/platform/fake_aaudio_api.hpp`）：
  - 构造：假函数表记录 builder 调用：direction=OUTPUT、sharing=SHARED、format=PCM_FLOAT、channelCount=2、sampleRate=AAUDIO_UNSPECIFIED、performanceMode=LOW_LATENCY；`builderDelete` 被调用；`info()` 为 `{fakeSampleRate, 2, max(1, llround(0.02 × fakeSampleRate))}`（假采样率取使 `llround(0.02 × sampleRate) >= 1` 的值）；格式不是 float32 或声道数不是 2 → 工厂抛 `aaudio: device format is not float32 stereo` 且流被关闭；`createStreamBuilder`/`openStream` 返回错误 → 抛 `aaudio: <op> failed: <text>`（`convertResultToText` 返回固定文本的假实现）；API 表函数指针为空 → `std::invalid_argument("aaudio: API function table is incomplete")`。
  - `start`：空回调抛 `aaudio: callback must not be null`；成功后 `running() == true`、`info().bufferFrames == getBufferSizeInFrames` 假值（且 `getBufferSizeInFrames` 在 `requestStart` 之前被调用——假实现记录调用顺序）；再次 `start`（以及空回调报错后或 `stop` 后再 `start`）抛 `aaudio: device can only be started once`；`requestStart` 失败 → 抛 `aaudio: requestStart failed: ...` 且 `running() == false`，之后再次 `start` 抛 `aaudio: device can only be started once`；`getBufferSizeInFrames` 返回 `<= 0` 时 `info().bufferFrames` 保持 20 毫秒请求值（恒 ≥ 1）。
  - 数据回调：假实现调用 `dataCallback(stream, userData, buffer, numFrames)`：`numFrames <= bufferFrames` 时宿主回调调用一次且收到相同指针/帧数；`numFrames = 1000, bufferFrames = 480` 时宿主回调依次收到 `480, 480, 40` 帧且写出的样本连续；结束后返回 `kAaudioCallbackContinue`。
  - 错误回调：调用 `errorCallback(stream, userData, -899)`（`AAUDIO_ERROR_DISCONNECTED` 的数值）后 `running() == false`；此后数据回调返回 `kAaudioCallbackStop`、缓冲被填零、不调用宿主回调；`stop()` 幂等且不抛；用同一假函数表再次 `createAaudioAudioDevice` 得到新设备并可 `start`。
  - `stop`：`stop()` 调用 `requestStop`、等待状态（等 `STOPPED`/`CLOSED`/`STOPPING`）、`streamClose`（假实现记录顺序：`requestStop` 在 `streamClose` 之前）；假实现内部记录 `streamClose` 被调用时的流状态为 `STOPPED`（关闭后不再调用 `getState`，假实现断言 `streamClose` 后对该流零调用）；析构未 `stop` 时自动 `stop`；`stop()` 返回后宿主回调不再被调用（用原子计数断言）；在飞回调阻塞时另一线程 `stop()` 等待该回调退出后才返回（假实现的回调阻塞在条件变量上，测试释放后断言顺序；`stop()` 的等待无超时，测试不做时间上界断言）。
  - 既有 `tests/platform/audio_device_test.cpp` 全部通过；非 Android 平台不包含 `<aaudio/AAudio.h>`（用 grep/编译验证）。

### FR-2 `io::AutoSave` 自动保存槽与 `ProjectJson` 字节入口

- 依据：`docs/roadmap.md` §2.1「进程可能随时被终止：文档状态应可序列化，并有自动保存/恢复入口…保存接口不假设只能用本地文件路径（预留流/字节串入口），供 Android 存储访问框架（SAF）使用」；`docs/data-models.md` 18.3–18.4。
- `io/include/daw/io/autosave.hpp`（加入 `daw_io`，`io/src/autosave.cpp`）：
  - `class AutoSaveError : public std::runtime_error`（消息以 `AutoSave: ` 开头）。
  - `struct AutoSaveInfo { std::uint64_t generation = 0; std::int64_t savedAtEpochSeconds = 0; bool operator==(const AutoSaveInfo&) const = default; };`
  - `struct AutoSaveLoad { AutoSaveInfo info; core::Project project; };`
  - `class AutoSave { public: static constexpr int kVersion = 1; static AutoSaveInfo write(const std::filesystem::path& slotPath, const core::Project& project); static AutoSaveLoad read(const std::filesystem::path& slotPath); static bool exists(const std::filesystem::path& slotPath) noexcept; static void remove(const std::filesystem::path& slotPath) noexcept; };`
- 槽文件格式（18.3，UTF-8 JSON，顶层键序固定 `format`、`version`、`generation`、`savedAtEpochSeconds`、`project`）：
  `{"format": "daw.autosave", "version": 1, "generation": <正整数>, "savedAtEpochSeconds": <非负整数>, "project": "<ProjectJson::serialize(project) 的完整文本作为 JSON 字符串>"}`（实际排版用 `format` 风格的缩进 JSON；读取时不依赖空白）。
- `write(slotPath, project)`：
  - 先用 `ProjectJson::serialize(project)` 校验并序列化（非法工程抛既有 `ProjectJsonError`，此时不读写槽文件）；
  - 代际号：若 `slotPath` 存在且可被 `read` 成功读取则 `generation = 旧 generation + 1`（旧代际号已为 `UINT64_MAX` 时抛 `AutoSaveError("AutoSave: generation overflow")`）；否则（不存在、目录、读失败/损坏）`generation = 1`（损坏的旧槽被覆盖）；
  - `savedAtEpochSeconds` = `std::max<std::int64_t>(0, std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count())`（向下取整并夹到 0，恒非负）；
  - 写入沿用 `docs/data-models.md` 17.1 的原子写规则（本函数自行实现同一规则：写前目录检查、独占创建 `<目标文件名>.<N>.tmp`（N 1..32，Windows `_wfopen(..., L"wbx")`，其他平台 `fopen(..., "wbx")`）、写失败只删本次临时文件、`rename` 任何失败不 `remove(slotPath)`）：`AutoSave: output path is a directory: <path>` / `AutoSave: cannot open output file: <tempPath>` / `AutoSave: failed to write output file: <tempPath>` / `AutoSave: failed to replace output file: <path>`；
  - 返回 `AutoSaveInfo{generation, savedAtEpochSeconds}`。
- `read(slotPath)`：
  - 目录检查与打开沿用 16.4/17.1 读侧规则：目录或打不开 → `AutoSaveError("AutoSave: cannot open file: <path>")`；
  - 其余全部校验与错误消息按 `docs/data-models.md` 18.3 的「`read` 的校验顺序与错误消息」唯一目录执行（原始 `0x00` 拒绝 → JSON 解析 → 顶层对象 → 按 `format`/`version`/`generation`/`savedAtEpochSeconds`/`project` 顺序检查缺失、类型、值域 → `project` 文本经 `ProjectJson::read` 解析，失败为 `AutoSave: invalid project: <ProjectJsonError 的完整消息>`）；消息逐条精确（例如缺 `format` 为 `AutoSave: format is required at /format`，`generation` 为 0 或 `1.5` 分别为 `AutoSave: generation must be at least 1 at /generation` 与 `AutoSave: generation must be an integer at /generation`，`savedAtEpochSeconds` 为负为 `AutoSave: savedAtEpochSeconds must not be negative at /savedAtEpochSeconds`，`project` 非字符串为 `AutoSave: project must be a string at /project`）；
  - 成功返回 `AutoSaveLoad{info, project}`。
- `exists(slotPath)`：`std::filesystem::exists(slotPath, ec)`（不抛）；`remove(slotPath)`：仅当 `slotPath` 是普通文件时调用 `std::filesystem::remove(slotPath, ec)`（`std::filesystem::is_regular_file` 判断；不抛，幂等；跟随符号链接：指向普通文件的符号链接视为普通文件并删除该链接本身；目录与悬空链接不删除）。
- `ProjectJson` 字节入口（`io/include/daw/io/project_json.hpp`）：`static std::vector<std::uint8_t> toBytes(const core::Project& project);`（等价于 `serialize` 文本的字节数组，逐字节相同）；`static core::Project fromBytes(std::span<const std::uint8_t> bytes);`（按 `read` 的同一规则解析与报错；空字节数组与非法 UTF-8 等按既有 JSON 错误处理）。
- 测试（新 `tests/io/autosave_test.cpp`；`tests/io/project_json_test.cpp` 追加）：
  - `write` + `read` 往返：`project == loaded.project`、`info.generation == 1`、`savedAtEpochSeconds` 在 [`now-2`, `now+2`] 内；连续三次 `write` 同一槽 `generation` 为 1、2、3；槽文本顶层键序 `format`、`version`、`generation`、`savedAtEpochSeconds`、`project`；`project` 字段内容等于 `ProjectJson::serialize(project)`；
  - 损坏槽：按 18.3 错误目录逐条构造并精确断言 `AutoSaveError` 消息——手写坏 JSON（`AutoSave: invalid JSON: ...`）、顶层非对象（`AutoSave: root must be an object`）、缺 `format`（`AutoSave: format is required at /format`）、`format` 为字符串但值错（`AutoSave: unsupported format`）、`format` 非字符串（`AutoSave: format must be a string at /format`）、`version` 2（`AutoSave: unsupported version 2`）、`version` 为 `1.5`（`AutoSave: version must be an integer at /version`）、`generation` 0（`AutoSave: generation must be at least 1 at /generation`）、`generation` 为 `1.5`（`AutoSave: generation must be an integer at /generation`）、`generation` 超过 `UINT64_MAX` 的 JSON 数（解析器存为 double → `AutoSave: generation must be an integer at /generation`）、负数 `savedAtEpochSeconds`（`AutoSave: savedAtEpochSeconds must not be negative at /savedAtEpochSeconds`）、`savedAtEpochSeconds` 大于 `INT64_MAX`（`AutoSave: savedAtEpochSeconds is out of range at /savedAtEpochSeconds`）、`project` 非字符串（`AutoSave: project must be a string at /project`）、`project` 内部是非法工程（`AutoSave: invalid project: Project JSON: ...`）、槽含原始 NUL（`AutoSave: invalid JSON: raw NUL byte in input`）；随后 `write` 覆盖损坏槽得 `generation == 1`；旧槽 `generation == UINT64_MAX` 时 `write` 抛 `AutoSave: generation overflow` 且不改槽；
  - 目录槽：`read(dir)` 抛 `AutoSave: cannot open file: <dir>`；`write(project, dir)` 抛 `AutoSave: output path is a directory: <dir>` 且目录保留、无临时文件；
  - 原子写：目标旁预置 `<slot>.tmp` 与 `<slot>.1.tmp` 内容在成功写入后不变、无编号临时文件残留；父目录不存在 → `AutoSave: cannot open output file: <path>.32.tmp`；
  - `remove` 幂等（文件删后 `exists` false、再 `remove` 不抛）、`exists` 反映状态；`remove(dir)` 不删除目录且不抛；非法工程 `write` 抛 `ProjectJsonError` 且不改槽文件；
  - 恢复后继续编辑：`read` 得工程 → `Editor(project)` → `executeBatch` 成功 → `ProjectJson::serialize` 成功；
  - `toBytes`/`fromBytes`：与 `serialize` 文本字节相同；`fromBytes(toBytes(p)) == p`；`fromBytes` 含非法 JSON、原始 NUL、空数组 → 与 `read` 相同错误消息；
  - 既有 `tests/io/project_json_test.cpp` 断言不变并通过。

### FR-3 CLI `autosave save` / `autosave recover` 与独立黑盒验收

- 依据：`docs/data-models.md` 18.6；`docs/requirements.md` v0.10.0 FR-3。
- `cli/cli_app.cpp`：新增命令 `autosave`，`argv[2]` 为子命令：
  - `daw_cli autosave save <project.json> <slot>`（`argv` 个数必须恰好 5，否则退出码 2 + usage）：`loadProject`（含迁移提示）→ `AutoSave::write(slot, project)` → stdout 一行 `autosave: generation=<g>`（`<g>` 为 `AutoSaveInfo.generation`）；失败 `error: <message>`、退出码 1（含工程不存在/非法、槽为目录、槽不可写）。
  - `daw_cli autosave recover <slot> <out.json>`（`argv` 个数必须恰好 5，否则退出码 2 + usage）：`AutoSave::read(slot)` → `ProjectJson::save(project, outPath)`（原子写与目录规则同 `edit`）→ stdout 一行 `recovered: generation=<g> tracks=<t> notes=<n> controlEvents=<e>`（`<g>` 为槽代际号，计数取 `core::summarizeProject`）；失败 `error: <message>`、退出码 1（槽不存在、目录、损坏、工程无效、输出为目录等），不写输出。
  - `printUsage` 增加两行：`daw_cli autosave save <project.json> <slot>`、`daw_cli autosave recover <slot> <out.json>`；`autosave` 的命令行解析顺序与 18.6 一致：`args.size() < 3`（裸 `daw_cli autosave`）→ stderr usage、退出码 2；`argv[2]` 不是 `save`/`recover` → 与顶层未知命令一致：stderr 打印 `unknown command: <sub>` 与 usage，退出码 2；再检查 `args.size() != 5` → stderr usage、退出码 2；全部通过才执行 `loadProject`/`AutoSave::read`。均在 `run()` 顶层命令分派中按 `autosave` 单独处理（不落入通用的参数个数检查）。
  - 既有命令与 `printUsage` 既有文本不变（仅追加两行；核查过 `tests/cli_test.cpp` 与验收套件没有对 usage 全文的断言，只有 `stderr` 非空/退出码 2 的断言，无需改既有断言）。
  - `autosave recover` 不按 17.2 重算（槽内不含原工程目录）：输出工程中的相对 `audioSources[].path` 原样保留，按 `out.json` 所在目录解析。
- 独立黑盒验收套件 `tests/acceptance/acceptance_test.cpp` 追加 `testV010`（分组名 `"v0.10.0 android audio and autosave"`）：`autosave save <valid-project> <slot>` 退出码 0、stdout 恰为 `autosave: generation=1\n`、stderr 为空；对旧工程文本修改后再次 `autosave save` → `generation=2`；`autosave recover <slot> <out.json>` 退出码 0、stdout `recovered: generation=2 tracks=... notes=... controlEvents=...`（按夹具计数）、`out.json` 可 `show` 且文本等于当前工程；损坏槽（手写坏 JSON）`autosave recover` 退出码 1、stderr 以 `error: AutoSave: ` 开头、不写输出；槽不存在 `error: AutoSave: cannot open file: <slot>\n`；`autosave save` 槽为目录 → `error: AutoSave: output path is a directory: <dir>\n`；参数个数错（`autosave save a` 即 4 个、`autosave save a b c` 即 6 个）退出码 2；裸 `autosave`（2 个）退出码 2 且 stderr 含 usage；`autosave bogus a b` 退出码 2 且 stderr 以 `unknown command: bogus` 开头。
- 测试（`tests/cli_test.cpp` 追加）：同上各路径，另含 `autosave save` 对非法工程 → `error: Project JSON: ...`（或校验消息）退出码 1、槽不创建；`autosave recover` 恢复后可 `show`、可 `edit`。

### FR-4 库级生命周期约定

- 依据：`docs/data-models.md` 18.5；`docs/roadmap.md` 阶段 8「后台播放、生命周期适配」；`docs/data-models.md` 10.2/16.6/17.9 的既有规则。
- 约定内容（写入 `docs/data-models.md` 18.5，并在 `audio_device.hpp`、`aaudio_device.hpp` 注释引用）：
  1. **设备错误/断连**（AAudio 错误回调，如 `AAUDIO_ERROR_DISCONNECTED`）：设备自身只把 `running()` 置 false，不停止/关闭流（AAudio 禁止在错误回调内控制流）；壳观察到 `running()` 为 false 后，按 10.6 的对象生命周期约束停止并销毁：`device->stop()`（等待回调退出、关闭流，幂等）必须返回后才能销毁 `PlaybackSession` 与设备（因为设备回调的 `context` 指向会话）；`session->stop()` 可选，在 `device->stop()` 之前或之后皆可；恢复播放时重新 `createDefaultAudioDevice()` 得到新设备，重新构造 `PlaybackSession`（位置可先用 `locateFrame` 恢复）；库不自动重建。CLI 的 `play` 等待循环观察 `device->running()`，`session` 在每条命令前清理已退出设备（17.9），不主动重建。
  2. **音频焦点丢失（transient）/电话打断**：AAudio 可能使流暂停/断开并触发错误回调；壳应先记录当前 `positionFrames()`，再按 (1) 的对象生命周期约束停止并销毁（`device->stop()` 必须返回后才能销毁会话与设备；`session->stop()` 可选，在其前后皆可）；焦点恢复后重建设备与会话并 `locateFrame` 到记录位置再 `play()`。若库处于「焦点丢失但流仍 `running()`」的中间状态，壳应主动 `stop()`（库不依赖 `running()` 自动变 false）。
  3. **前后台切换**：库不感知前后台、不自动暂停或恢复；后台继续播放由壳决定（Android 上需要壳启动前台服务并持有 `PARTIAL_WAKE_LOCK`）；壳切到后台时若选择暂停，按 (2) 的方式停止设备与会话；切回前台时按 (2) 恢复。
  4. **进程被杀与恢复**：壳在每次成功编辑（`Editor::version()` 递增）后调用 `AutoSave::write(slot, editor.project())`（槽路径由壳选择，约定为 `<project>.autosave` 或壳自己的存储位置；SAF 场景由壳用 `ProjectJson::toBytes`/`fromBytes` 与自己的字节存储）；下次启动时若槽存在且 `AutoSave::read` 成功，壳向用户提供恢复；恢复后以槽内工程构造 `Editor` 继续编辑，`AutoSave::remove(slot)` 清除已恢复的槽。
  5. 以上均为壳必须遵守的调用约定（壳不在本仓库）；库侧保证：`stop()` 幂等且 `noexcept`、返回后宿主回调不再被调用、错误回调后 `stop()`/析构安全、`createAaudioAudioDevice(api)` 用同一函数表可重复调用得到彼此独立的设备实例（假函数表单测覆盖；Android 的 `createDefaultAudioDevice()` 适配层由 `android-arm64` 交叉编译验证，不要求真机运行）。
- 验收：假 AAudio 函数表测试覆盖 (1)（错误回调后 `running()` false、`stop()` 安全、同一函数表重新创建并 `start` 新设备——见 FR-1 验收）；`AutoSave` 测试覆盖 (4)（见 FR-2 验收）；约定文本写入 18.5 并由评审检查完整性。

### FR-5 Android NDK 交叉编译 preset

- 依据：`docs/roadmap.md` 第 34 行「阶段 8 起 CI 需要 Android NDK（Clang）交叉编译验证」、`docs/data-models.md` 18.7。
- `CMakePresets.json`（version 6）增加 configure preset `android-arm64`：`generator: "Ninja"`，`binaryDir: "${sourceDir}/build/android-arm64"`，`cacheVariables`：`"CMAKE_TOOLCHAIN_FILE": "$env{ANDROID_HOME}/ndk/28.2.13676358/build/cmake/android.toolchain.cmake"`、`"ANDROID_ABI": "arm64-v8a"`、`"ANDROID_PLATFORM": "android-26"`、`"ANDROID_STL": "c++_static"`、`"CMAKE_BUILD_TYPE": "Debug"`；build preset `android-arm64`（`configurePreset: "android-arm64"`）。依赖环境变量 `ANDROID_HOME`（本机为 `D:\dev\android-sdk`，CLAUDE.md 记录）。
- 顶层 `CMakeLists.txt`：`if(NOT ANDROID)` 才 `add_subdirectory(cli)` 与 `add_subdirectory(tests)`；`core`/`io`/`engine`/`platform` 始终加入。`MINGW` 静态链接选项不变。
- `platform/CMakeLists.txt` 的 `ANDROID` 分支见 FR-1。
- 不改 `.github/workflows/ci.yml`（CI 仍只跑 `ubuntu-latest` `dev` preset）。
- 验收：在设置了 `ANDROID_HOME` 的开发机上 `cmake --preset android-arm64 && cmake --build --preset android-arm64` 成功，产出 `build/android-arm64/lib/libdaw_core.a`、`libdaw_io.a`、`libdaw_engine.a`、`libdaw_platform.a`（`daw_platform` 含 `aaudio_device.cpp` 与 `audio_device_aaudio.cpp`、链接 `aaudio`）；`-Wall -Wextra -Wpedantic -Werror`（由 `daw_set_warnings` 施加）在 NDK Clang 下无警告；`cmake --preset dev && cmake --build --preset dev && ctest --preset dev` 在开发机上仍全绿（Windows MinGW）；`cli`/`tests` 不在 Android 构建中。

## 非功能需求

- NFR-1 实时线程纪律：AAudio 数据回调路径（`AaudioDevice` 的数据回调与宿主回调）不分配、不加锁、不做 IO、不抛异常；只使用原子量、固定成员与栈上局部变量（红线 3）。
- NFR-2 跨平台：Windows MinGW、Linux（CI）、Android NDK `arm64-v8a`（API 26）均可编译；`platform/src/aaudio_device.cpp` 与 `io/src/autosave.cpp` 无平台专有头文件（`_wfopen` 分支同 17.1）。
- NFR-3 测试：FR-1 用假 AAudio 函数表单测；FR-2 单元测试；FR-3 CLI 测试 + 独立黑盒验收套件新增 `testV010`；FR-5 由 `android-arm64` preset 构建验证（记录在 PR）；既有全部测试与验收断言不变并通过。
- NFR-4 依赖：不新增第三方依赖；`platform` 仅增加 NDK 自带 `aaudio` 库链接（Android 构建时）。
- NFR-5 性能：AAudio 数据回调只做一次宿主回调（或按 `bufferFrames_` 分块的少量调用），无额外缓冲拷贝（宿主回调直接写入 AAudio 提供的 `audioData` 缓冲，分块时传偏移指针）。
- NFR-6 错误处理：AAudio 失败抛 `std::runtime_error`（`aaudio: ` 前缀）；`AutoSave` 失败抛 `AutoSaveError`（`AutoSave: ` 前缀）或既有 `ProjectJsonError`；`stop()`/`exists`/`remove` 不抛；任何失败不留下本次临时文件、不破坏既有槽文件。

## 约束与假设

- 本版本只做阶段 8 的库级部分；Android 壳、真机播放、前后台切换验证不在本仓库、本机不可验证（本机无模拟器/真机），退出标准按上文「退出标准说明」界定（ADR-0011 决策 1）。
- `daw.project` 仍为 schema v5；命令 JSON 仍 47 个 op；查询 op 仍 10 个；新增 CLI 命令 `autosave save|recover` 不进入命令 JSON。
- 既有断言更新清单：无（`tests/cli_test.cpp` 与验收套件没有对 `printUsage` 全文的断言，只有 stderr 非空与退出码 2 的断言；核查后确认不必改既有断言）。
- `AaudioApi` 的常量数值以 NDK 28.2.13676358 的 `<aaudio/AAudio.h>` 为准（18.1 列出），实现与测试共用同一组常量；`platform/src/audio_device_aaudio.cpp` 的适配层用 `static_assert` 固定这些数值与 AAudio 枚举一致（Android 编译时检查）。
- `AutoSave` 的时间戳用系统时钟（测试只做范围断言）；不注入时钟。
- `AutoSave` 与字节入口不依赖 `core` 以外的模块；`platform` 的 `aaudio_device.cpp` 只依赖标准库与 `audio_device.hpp`（红线 9 不变）。
