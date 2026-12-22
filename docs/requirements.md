# 需求文档：MIDI ↔ JSON 双向转换（v0.1.0）

- 状态：已实现并发布（v0.1.0）
- 日期：2026-12-21
- 范围与路线见 `docs/roadmap.md`；v0.2.0（模型地基）的需求在确定后追加到本文档。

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
- 未配对 `NoteOff` 丢弃并计入 `unmatchedNoteOffs` 且写 warning；未配对 `NoteOn` 在该轨 `lastTick` 处闭合，计入 `unmatchedNoteOns` 且写 warning。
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

- 序列化字段名、类型、嵌套结构与 `docs/data-models.md` 第 3 节一致；字段顺序固定。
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
