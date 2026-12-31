# 数据模型说明

- 状态：v0.2.0 已确认（2026-12-23 冻结；第 8 节为 v0.2.0 权威模型）；第 9 节为 v0.3.0 离线引擎数据模型（2026-12-24 冻结）；第 10 节为 v0.4.0 实时播放数据模型（2026-12-25 冻结）；第 11 节为 v0.5.0 命令/查询入口完善模型（2026-12-26 冻结；已实现并发布 v0.5.0）；第 12 节为 v0.6.0 MIDI 语义补全模型（2026-12-26 冻结；已实现并发布 v0.6.0）；第 13 节为 v0.7.0 编辑增强模型（2026-12-27 冻结；已实现并发布 v0.7.0）；第 14 节为 v0.8.0 音频能力模型（2026-12-28 冻结；已实现并发布 v0.8.0）；第 15 节为 v0.9.0 效果与插件模型（2026-12-29 冻结；已实现并发布 v0.9.0）；第 16 节为 v0.9.1 审计修复模型（2026-12-30 冻结；已实现并发布 v0.9.1）；第 17 节为 v0.9.2 测试反馈修复模型（2026-12-31 冻结；已实现并发布 v0.9.2）；第 18 节为 v0.10.0 Android 音频后端与自动保存模型（2027-01-01 冻结；已实现并发布 v0.10.0）
- 日期：2026-12-22（第 9 节 2026-12-24；第 10 节 2026-12-25；第 11 节 2026-12-26；第 12 节 2026-12-26；第 13 节 2026-12-27；第 14 节 2026-12-28；第 15 节 2026-12-29；第 16 节 2026-12-30；第 17 节 2026-12-31；第 18 节 2027-01-01）
- 说明：v0.2.0 的模型与 JSON 见第 8 节；v0.3.0 离线引擎的模型见第 9 节；v0.4.0 实时播放的模型见第 10 节；v0.5.0 命令/查询入口的请求/响应模型见第 11 节；v0.8.0 音频能力的模型见第 14 节；v0.9.0 效果与插件的模型见第 15 节；v0.9.1 审计修复的模型见第 16 节；v0.9.2 测试反馈修复的模型见第 17 节；v0.10.0 Android 音频后端与自动保存的模型见第 18 节；第 2、3 节保留为 v0.1.0 的历史格式（`version 1`），并可由 8.5 节迁移。

> 阅读约定：本文中每个英文术语或字段名第一次出现前，都先用中文说明它是什么；后文再次出现时不再重复解释。代码块里的示例保持英文原样。

本文介绍 v0.1.0 范围内的三种数据模型，以及它们之间怎么转换：

```text
.mid 字节
  │  解析
  ▼
① SMF 原始模型（逐条原始事件）      —— 临时，只存在于解析阶段
  │  语义转换
  ▼
② Project 工程模型（权威内存模型）  —— MIDI 与 JSON 都围绕它转换
  │  序列化 / 反序列化
  ▼
③ project.json 文本格式             —— 持久化与交换格式

反向：project.json → ② Project → ① SMF 原始模型 → .mid 字节
```

一句话区分三者：

- **① SMF 原始模型**描述“MIDI 文件里逐条事件长什么样”，和文件字节几乎一一对应。
- **② Project 工程模型**描述“音乐内容是什么”，把原始事件整理成了音符、控制事件、时间线。
- **③ JSON**是 ② 的文本表示，字段名和含义与 ② 一一对应。

---

## 0. 先约定几个音乐概念

理解字段之前，先记住这些基本单位，后面每个字段都会引用到：

| 概念（英文） | 中文说明 | 例子 |
|---|---|---|
| **tick** | 音乐时间单位，不带绝对时间含义，需要配合 PPQ 和 tempo 才能算出秒 | 四分音符 = 960 tick（PPQ 960 时） |
| **PPQ** | pulses per quarter note，每四分音符多少个 tick | 工程固定 960；真实 MIDI 常见 480 |
| **tempo** | 速度，用“每四分音符多少微秒”表示 | `500000` 微秒 = 120 BPM；BPM 是 beats per minute，每分钟拍数 |
| **time signature** | 拍号：每小节几拍、以几分音符为一拍 | `4/4` = 4 拍、四分音符一拍 |
| **key signature** | 调号：几个升降号、大调还是小调 | `sharpsFlats = -2, minor = false` = 降 B 大调 |
| **pitch** | 音高编号 0–127 | `60` = C4（中央 C）；`69` = A4（440 Hz） |
| **velocity** | 力度 0–127 | `100` 偏强，`80` 中等 |
| **channel** | MIDI 通道 0–15（人读的 1–16，内部统一从 0 数） | 0 = 人读的第 1 通道 |
| **duration** | 音符时长，从按下到松开的 tick 差 | `durationTicks = 960` = 一个四分音符 |

**时间坐标约定（重要）**：v0.1.0 的 Project 模型中，所有 tick 都是**绝对工程 tick**，从工程开头（tick 0）算起，没有片段局部坐标。

**本文涉及的文件格式名称**：

| 英文 | 中文说明 |
|---|---|
| **MIDI** | Musical Instrument Digital Interface，乐器数字接口，本文指 `.mid` 文件 |
| **SMF** | Standard MIDI File，标准 MIDI 文件，就是 `.mid` 文件的标准格式名 |
| **JSON** | JavaScript Object Notation，一种文本数据格式，用键值和大括号表示对象 |
| **SysEx** | System Exclusive，系统专属消息，MIDI 里用于厂商自定义数据的事件 |
| **meta event** | 元事件，MIDI 文件里以 `0xFF` 开头的非通道事件，用来记速度、拍号等 |
| **channel event** | 通道事件，带通道号 0–15 的 MIDI 消息，如音符、控制器 |
| **VLQ** | Variable Length Quantity，可变长整数，MIDI 用它压缩编码 delta time（相邻事件之间的 tick 差） |

---

## 1. 模型 ①：SMF 原始模型（解析层）

位置：`io/include/daw/io/smf_reader.hpp`

这一层只做一件事：把 `.mid` 文件里的字节解析成事件列表。它不理解音符时长，也不做 PPQ 换算。

### 1.1 结构图

```text
SmfFile
├─ format          文件格式 0 或 1（format 2 不支持）
├─ division        头部原样的 division 值
├─ ppq             源文件的 PPQ
├─ tracks[]
│  └─ SmfTrack
│     ├─ name          轨道名（来自 meta 0x03）
│     ├─ channelEvents[]  通道事件（带通道的消息）
│     ├─ metaEvents[]     元事件（0xFF 开头）
│     ├─ lastTick         该轨最后一个事件的绝对 tick
│     └─ sysexCount       跳过的 SysEx 数量
└─ warnings[]      解析过程中的非致命提示
```

### 1.2 `SmfFile`（SMF 文件对象）

| 字段（英文） | 中文说明 | 类型 | 例子 |
|---|---|---|---|
| `format` | SMF 格式：0 = 单轨，1 = 多轨同步播放 | 整数 | `1` |
| `division` | 头部原样的 division 值（division 指时间除法字段） | 整数 | `480`（十六进制 `0x01E0`） |
| `ppq` | 源 PPQ；只支持 PPQ 形式，SMPTE（基于帧的时间码）直接报错 | 整数 | `480` |
| `tracks` | 每个 `MTrk` 块（MIDI 轨道数据块）对应一个 `SmfTrack` | `SmfTrack` 数组 | 2 个 |
| `warnings` | 不中断解析的提示（如未知数据块） | 字符串数组 | `["header declares 2 track(s), file contains 3"]` |

### 1.3 `SmfTrack`（SMF 轨道对象）

| 字段（英文） | 中文说明 | 类型 | 例子 |
|---|---|---|---|
| `name` | `meta 0x03`（轨道名元事件）的文本，同一个轨道出现多次取最后一次 | 字符串 | `"Piano"` |
| `channelEvents` | 通道事件，保持文件里的先后顺序 | `ChannelEvent` 数组 | 见 1.4 |
| `metaEvents` | 元事件，保持文件里的先后顺序 | `MetaEvent` 数组 | 见 1.5 |
| `lastTick` | 解析到该轨最后一个事件时的 tick（结束标记也算） | 64 位整数 | `960` |
| `sysexCount` | 被跳过的 SysEx 数量（不保留内容） | 整数 | `0` |

### 1.4 `ChannelEvent`（通道事件对象）

| 字段（英文） | 中文说明 | 类型 | 范围 |
|---|---|---|---|
| `tick` | 源文件里的绝对 tick | 64 位整数 | ≥ 0 |
| `kind` | 事件种类（kind 指类别） | 枚举 | 见下表 |
| `channel` | MIDI 通道 | 整数 | 0..15 |
| `data1` | 第一个数据字节 | 整数 | 0..127 |
| `data2` | 第二个数据字节；单字节事件填 0 | 整数 | 0..127 |

`kind` 与 MIDI 状态字节（status byte，事件类型的高 4 位决定消息种类）的对应关系：

| `kind`（英文种类） | 中文含义 | 状态字节 | `data1` 含义 | `data2` 含义 |
|---|---|---|---|---|
| `NoteOff` | 松开音符 | `0x80` | 音高 | 力度（松开时通常 0） |
| `NoteOn` | 按下音符 | `0x90` | 音高 | 力度（值为 0 等价于 `NoteOff`） |
| `PolyPressure` | 复音触后：每个音单独的压力 | `0xA0` | 音高 | 压力 0–127 |
| `ControlChange` | 控制器变化 | `0xB0` | 控制器编号（CC 号，CC 是 Control Change 的简称） | 值 0–127 |
| `ProgramChange` | 切换音色 | `0xC0` | 音色编号（program） | 固定 0 |
| `ChannelPressure` | 通道触后：整条通道一个压力 | `0xD0` | 压力 0–127 | 固定 0 |
| `PitchBend` | 弯音 | `0xE0` | 低 7 位（LSB，最低有效位） | 高 7 位（MSB，最高有效位） |

注意：解析层不做语义转换，所以弯音在这里还是两个 7 位字节，不是 0..16383 的整数；`NoteOn` 力度为 0 也原样保留。

### 1.5 `MetaEvent`（元事件对象）

| 字段（英文） | 中文说明 |
|---|---|
| `tick` | 源文件里的绝对 tick |
| `type` | 元事件类型字节，如 `0x51` |
| `data` | 原始数据字节数组，不在这一层解释含义 |

会做语义处理的关键元事件（type 指类型）：

| `type` | 英文名 | 中文含义 | `data` 结构 |
|---|---|---|---|
| `0x51` | Set Tempo | 设置速度 | 3 字节大端整数：每四分音符微秒数；`07 A1 20` = 500000 |
| `0x58` | Time Signature | 拍号 | `[numerator 分子, denominatorExponent 分母指数, clocksPerClick, thirtySecondsPerQuarter]`；分母 = `1 << 指数`；`04 02 ...` → 4/4 |
| `0x59` | Key Signature | 调号 | `[sharpsFlats 升降号数（有符号 8 位）, minor 是否小调（0/1）]`；`-2, 0` = 降 B 大调 |
| `0x03` | Track Name | 轨道名 | 文本，放进 `SmfTrack.name` |
| `0x2F` | End of Track | 轨道结束标记 | 空，结束该轨解析 |

### 1.6 真实字节例子

以如下的两轨、480 PPQ、format 1 文件字节为例（文件名 `demo.mid` 仅为示例），用 `xxd`（十六进制查看工具）看到的字节：

```text
4d 54 68 64 00 00 00 06 00 01 00 02 01 e0
4d 54 72 6b 00 00 00 27
  00 ff 03 09 43 6f 6e 64 75 63 74 6f 72
  00 ff 51 03 07 a1 20
  00 ff 58 04 04 02 18 08
  00 ff 59 02 00 00
  8f 00 ff 2f 00
4d 54 72 6b 00 00 00 2a
  00 ff 03 05 50 69 61 6e 6f
  00 c0 00
  00 90 3c 64
  83 60 80 3c 00
  00 b0 40 7f
  00 90 3e 50
  83 60 80 3e 00
  00 b0 40 00
  00 ff 2f 00
```

解析成模型 ① 的结果（节选）：

```text
SmfFile
  format = 1
  division = 0x01E0 = 480
  ppq = 480
  tracks = [Track0, Track1]

Track0 = SmfTrack
  name = "Conductor"
  channelEvents = []
  metaEvents = [
    { tick=0,    type=0x03, data="Conductor" },
    { tick=0,    type=0x51, data=[0x07,0xA1,0x20] },  // 500000 微秒/四分 = 120 BPM
    { tick=0,    type=0x58, data=[4,2,24,8] },          // 4/4
    { tick=0,    type=0x59, data=[0,0] },               // 0 个升降号，大调
    { tick=1920, type=0x2F, data=[] },
  ]
  lastTick = 1920

Track1 = SmfTrack
  name = "Piano"
  metaEvents = [
    { tick=0,   type=0x03, data="Piano" },
    { tick=960, type=0x2F, data=[] },
  ]
  channelEvents = [
    { tick=0,   kind=ProgramChange, channel=0, data1=0,  data2=0  },
    { tick=0,   kind=NoteOn,        channel=0, data1=60, data2=100 },
    { tick=480, kind=NoteOff,       channel=0, data1=60, data2=0  },
    { tick=480, kind=ControlChange, channel=0, data1=64, data2=127 },
    { tick=480, kind=NoteOn,        channel=0, data1=62, data2=80 },
    { tick=960, kind=NoteOff,       channel=0, data1=62, data2=0  },
    { tick=960, kind=ControlChange, channel=0, data1=64, data2=0  },
  ]
  lastTick = 960
```

补充：`83 60` 是 VLQ 编码的 delta time（相邻事件之间的 tick 差），表示 480；它累加到绝对 tick 后得到上面的 `tick` 值。

---

## 2. 模型 ②：Project 工程模型 v1（历史格式；v2 见第 8 节）

位置：`core/include/daw/core/document.hpp`

从这一步开始，“事件流”被整理成音乐对象：

- 一条 `NoteOn` 加一条 `NoteOff` 配对成**一个 `Note`（音符）**：有音高、力度、起点、时长。
- 其他通道事件统一变成 **`ControlEvent`（控制事件）**。
- tempo、拍号、调号从任意轨道的元事件里提取成全局列表。
- 有音符或控制事件的 SMF 轨道变成一个 `Track`（轨道），轨道名保留；没有音符也没有控制事件的轨道（例如只含 tempo 的 Conductor 轨）不生成 `Track`，其时间线元事件进入全局列表（见 `docs/requirements.md` v0.1.0 FR-2）。

### 2.1 结构图

```text
Project
├─ ppq = 960
├─ tempoMap[]
│  └─ TempoEvent { tick, microsecondsPerQuarter }
├─ timeSignatures[]
│  └─ TimeSignatureEvent { tick, numerator, denominator }
├─ keySignatures[]
│  └─ KeySignatureEvent { tick, sharpsFlats, minor }
└─ tracks[]
   └─ Track
      ├─ name
      ├─ notes[]
      │  └─ Note { pitch, velocity, channel, startTick, durationTicks }
      └─ controlEvents[]
         └─ ControlEvent { tick, type, channel, number?/value?/program? }
```

所有字段都是值类型，容器用 `std::vector`（标准库动态数组），复制 `Project` 就是深拷贝整棵树。

### 2.2 `Project`（工程对象）

| 字段（英文） | 中文说明 | 类型 | 例子 |
|---|---|---|---|
| `ppq` | 工程 PPQ，v0.1.0 固定 960 | 整数 | `960` |
| `tempoMap` | 全局速度变化列表，按 tick 升序，非空且必须含 tick 0 | `TempoEvent` 数组 | 见 2.3 |
| `timeSignatures` | 全局拍号变化列表，按 tick 升序，非空且必须含 tick 0 | `TimeSignatureEvent` 数组 | 见 2.4 |
| `keySignatures` | 全局调号变化列表，按 tick 升序，可为空 | `KeySignatureEvent` 数组 | 见 2.5 |
| `tracks` | 轨道列表，顺序就是 MIDI 输出顺序（去掉空轨） | `Track` 数组 | 见 2.6 |

### 2.3 `TempoEvent`（速度事件对象）

| 字段（英文） | 中文说明 | 例子 |
|---|---|---|
| `tick` | 从哪个 tick 开始生效（绝对位置） | `0` |
| `microsecondsPerQuarter` | 每四分音符多少微秒（microsecond，百万分之一秒）；BPM = 60,000,000 ÷ 该值 | `500000` → 120 BPM |

### 2.4 `TimeSignatureEvent`（拍号事件对象）

| 字段（英文） | 中文说明 | 例子 |
|---|---|---|
| `tick` | 生效位置（绝对位置） | `0` |
| `numerator` | 分子：每小节几拍 | `3` |
| `denominator` | 分母：以几分音符为一拍（已是实际分母，不是 2 的指数） | `4` 表示 4/4 |

### 2.5 `KeySignatureEvent`（调号事件对象）

| 字段（英文） | 中文说明 | 例子 |
|---|---|---|
| `tick` | 生效位置（绝对位置） | `0` |
| `sharpsFlats` | 升降号数：升号为正值、降号为负值，范围 -7..7 | `-2` = 两个降号 |
| `minor` | 是否小调：`false` 大调，`true` 小调 | `false` |

### 2.6 `Track`（轨道对象）

| 字段（英文） | 中文说明 | 例子 |
|---|---|---|
| `name` | 轨道名；源 MIDI 没有名字时用 `"Track N"`，N 为源轨道序号（从 1 开始，见 `docs/requirements.md` v0.1.0 FR-2） | `"Piano"` |
| `notes` | 该轨的音符列表，按固定顺序排列（见 2.9） | 见 2.7 |
| `controlEvents` | 该轨的控制事件列表，按固定顺序排列（见 2.9） | 见 2.8 |

### 2.7 `Note`（音符对象）

| 字段（英文） | 中文说明 | 例子 |
|---|---|---|
| `pitch` | 音高 0..127 | `60` = C4 |
| `velocity` | 力度 1..127（`NoteOn` 力度 0 视为 `NoteOff`，所以音符里不会出现 0） | `100` |
| `channel` | 该音符的 MIDI 通道 0..15 | `0` |
| `startTick` | 音符起点（绝对 tick） | `0` |
| `durationTicks` | 音符持续时长，结束位置 = `startTick + durationTicks` | `960` = 一个四分音符 |

### 2.8 `ControlEvent`（控制事件对象）

所有非音符的通道消息统一用这一个结构，靠 `type`（类型）区分：

| `type` 字符串 | 中文含义 | 来自的 MIDI 消息 | 用到的字段 | 语义 |
|---|---|---|---|---|
| `"control_change"` | 控制器变化 | `0xB0` | `number`（CC 号，controller change number），`value`（值） | 例如 CC64 延音踏板 |
| `"program_change"` | 音色切换 | `0xC0` | `program`（音色编号） | 切换音色 |
| `"pitch_bend"` | 弯音 | `0xE0` | `value`（0..16383，中心 8192） | 弯音 |
| `"poly_pressure"` | 复音触后 | `0xA0` | `number`（音高 0..127），`value`（压力 0..127） | 单个音的压力 |
| `"channel_pressure"` | 通道触后 | `0xD0` | `value`（压力 0..127） | 整条通道的压力 |

公共字段：

| 字段（英文） | 中文说明 | 例子 |
|---|---|---|
| `tick` | 事件发生位置（绝对 tick） | `960` |
| `type` | 上表五种之一 | `"control_change"` |
| `channel` | MIDI 通道 0..15 | `0` |
| `number` | 控制器编号或音高，按 type 决定是否存在 | `64` |
| `value` | 数值：CC 值、弯音值或压力值 | `127` |
| `program` | 音色编号，仅 `program_change` 有 | `0` |

举例：

```text
ControlEvent { tick=960, type="control_change", channel=0, number=64, value=127 }
// 960 tick 处，第 0 通道，踩下延音踏板（CC64=127）

ControlEvent { tick=0, type="program_change", channel=0, program=0 }
// 0 tick 处，第 0 通道，换成 program 0 的音色
```

弯音的 14 位值就是 MIDI 两个 7 位字节的组合：`value = (data2 << 7) | data1`，中心 8192 表示不弯。

### 2.9 排序规则（规范顺序）

v0.1.0 不设对象编号（ID，identifier 的缩写）和 `nextId`（下一个可用 ID 序号）：MIDI 文件里没有 ID，如果工程模型里有，`JSON → MIDI → JSON` 后 ID 无法保持，往返一致性就无从比较。

为了判断“两个 `Project` 是否语义相同”，数组顺序必须固定：

- `tempoMap`、`timeSignatures`、`keySignatures`：按 `tick` 升序；同一个 tick 只保留一个事件。
- `Track.notes`：按 `startTick` 升序 → `pitch` 升序 → `channel` 升序 → `durationTicks` 升序 → `velocity` 升序。
- `Track.controlEvents`：按 `tick` 升序 → `type` 固定顺序（`control_change` → `program_change` → `pitch_bend` → `poly_pressure` → `channel_pressure`）→ `channel` 升序 → `number` 升序 → `value` 升序 → `program` 升序。
- `tracks`：按源文件 `MTrk` 顺序（JSON 里按数组顺序）。

### 2.10 Project 例子

把 1.6 的 `SmfFile` 转换后（源 PPQ 480 → 工程 PPQ 960，所有 tick 乘 2；空的 Conductor（指挥）轨不保留，它的 tempo/拍号/调号进入全局列表）：

```text
Project
  ppq = 960
  tempoMap = [
    { tick=0, microsecondsPerQuarter=500000 }       // 120 BPM
  ]
  timeSignatures = [
    { tick=0, numerator=4, denominator=4 }
  ]
  keySignatures = [
    { tick=0, sharpsFlats=0, minor=false }           // C 大调
  ]
  tracks = [
    Track {
      name="Piano",
      notes = [
        { pitch=60, velocity=100, channel=0, startTick=0,   durationTicks=960 },
        { pitch=62, velocity=80,  channel=0, startTick=960, durationTicks=960 },
      ],
      controlEvents = [
        { tick=0,    type="program_change", channel=0, program=0 },
        { tick=960,  type="control_change", channel=0, number=64, value=127 },
        { tick=1920, type="control_change", channel=0, number=64, value=0 },
      ],
    }
  ]
```

对照关系：

- 源文件 480 PPQ 的 tick 480 → 工程 tick 960。
- `NoteOn` 60 加 `NoteOff` 60 配对成第一个音符（起点 0，时长 960）。
- `NoteOn` 62 加 `NoteOff` 62 配对成第二个音符（起点 960，时长 960）。
- `C0 00` → `ProgramChange` → program 0 的控制事件。
- `B0 40 7F` / `B0 40 00` → CC64 的 127/0 → 两条 CC 控制事件。
- `FF 51` → `tempoMap`；`FF 58` → `timeSignatures`；`FF 59` → `keySignatures`。
- `Conductor` 轨没有音符和控制事件，不生成 `Track`，只贡献全局时间线。

---

## 3. 模型 ③：project.json v1（历史格式；v2 见第 8 节）

`Project` 的文本序列化格式：`format`（格式名）固定 `"daw.project"`，`version`（版本号）固定 `1`。

### 3.1 字段对照

| Project 字段（英文） | JSON 字段（英文） | 中文说明 |
|---|---|---|
| — | `format` | 固定 `"daw.project"`，用于识别文件类型 |
| — | `version` | 固定 `1`，未知版本读入时报错 |
| `ppq` | `ppq` | 必须是 `960` |
| `tempoMap` | `tempoMap` | 数组，元素 `{ tick, microsecondsPerQuarter }` |
| `timeSignatures` | `timeSignatures` | 数组，元素 `{ tick, numerator, denominator }` |
| `keySignatures` | `keySignatures` | 数组，元素 `{ tick, sharpsFlats, minor }` |
| `tracks` | `tracks` | 数组 |
| `Track.name` | `tracks[].name` | 轨道名 |
| `Track.notes` | `tracks[].notes` | 音符数组，元素见下 |
| `Track.controlEvents` | `tracks[].controlEvents` | 控制事件数组，元素见下 |

`Note`（音符）的 JSON 元素：

| 内存字段（英文） | JSON 字段（英文） | 中文说明 |
|---|---|---|
| `pitch` | `pitch` | 音高 |
| `velocity` | `velocity` | 力度 |
| `channel` | `channel` | 通道 |
| `startTick` | `startTick` | 起点 tick |
| `durationTicks` | `durationTicks` | 持续时长 tick |

`ControlEvent`（控制事件）的 JSON 元素：公共四字段，加按 type（类型）变化的字段：

| 内存字段（英文） | JSON 字段（英文） | 中文说明 |
|---|---|---|
| `tick` | `tick` | 发生位置 tick |
| `type` | `type` | 类型字符串 |
| `channel` | `channel` | 通道 |
| `number` | `number` | 控制器编号或音高，仅 CC 与 `poly_pressure` 有 |
| `value` | `value` | 数值，仅 CC、`pitch_bend`、压力事件有 |
| `program` | `program` | 音色编号，仅 `program_change` 有 |

### 3.2 完整 JSON 例子

对应 2.10 的 `Project`：

```json
{
  "format": "daw.project",
  "version": 1,
  "ppq": 960,
  "tempoMap": [
    { "tick": 0, "microsecondsPerQuarter": 500000 }
  ],
  "timeSignatures": [
    { "tick": 0, "numerator": 4, "denominator": 4 }
  ],
  "keySignatures": [
    { "tick": 0, "sharpsFlats": 0, "minor": false }
  ],
  "tracks": [
    {
      "name": "Piano",
      "notes": [
        { "pitch": 60, "velocity": 100, "channel": 0, "startTick": 0, "durationTicks": 960 },
        { "pitch": 62, "velocity": 80, "channel": 0, "startTick": 960, "durationTicks": 960 }
      ],
      "controlEvents": [
        { "tick": 0, "type": "program_change", "channel": 0, "program": 0 },
        { "tick": 960, "type": "control_change", "channel": 0, "number": 64, "value": 127 },
        { "tick": 1920, "type": "control_change", "channel": 0, "number": 64, "value": 0 }
      ]
    }
  ]
}
```

### 3.3 JSON 读写规则

- 必填字段缺失或类型错误 → 抛 JSON 错误，不返回半成品。
- 未知字段忽略（方便后续加字段）。
- `tempoMap` / `timeSignatures` 不能为空；数组必须按 `tick` 升序。
- `format` 不等于 `"daw.project"`、`version` 不是 `1`、`ppq` 不是 `960` → 报错。
- 数值范围校验与内存模型一致（音高、力度、通道等）。
- 写出时先写临时文件再原子替换，写到一半失败不会留下损坏的 JSON。

---

## 4. 转换规则与模型间的对应

### 4.1 MIDI → Project（导入转换）

| 源（SMF 模型） | 目标（Project 模型） | 转换规则 |
|---|---|---|
| `SmfFile.ppq` | `Project.ppq = 960` | 所有 tick 按 `llround(源 tick × 960 / 源 PPQ)` 换算；源 PPQ 不整除 960 时给 warning（警告）提示，可能有 1 tick 舍入 |
| `FF 51`（tempo） | `TempoEvent` | 汇总所有轨道的 tempo，按 tick 排序，同 tick 后出现的覆盖先出现的 |
| `FF 58`（拍号） | `TimeSignatureEvent` | 同上；分母用 `1 << 指数` 还原 |
| `FF 59`（调号） | `KeySignatureEvent` | 同上 |
| `FF 03`（轨道名） | `Track.name` | 空名用默认名 |
| `NoteOn` + `NoteOff` | `Note` | 同一（channel，pitch）用 FIFO（先进先出）队列配对：`NoteOn`（力度 > 0）入队，`NoteOff` 或 `NoteOn`（力度 = 0）出队；时长 = 松开 tick − 按下 tick |
| 未配对 `NoteOn` | `Note` | 在该轨 `lastTick` 处闭合（若 `lastTick` 早于音符起点则取起点），计入 warning |
| 未配对 `NoteOff` | 丢弃 | 计入 warning |
| CC / `ProgramChange` / `PitchBend` / `PolyPressure` / `ChannelPressure` | `ControlEvent` | 按 type 映射字段；弯音两字节合成 14 位 |
| `FF 2F`（轨道结束） | — | 结束该轨解析，不进入 `Project` |
| SysEx | 丢弃 | 只计 warning 数量，不进入 `Project` |
| 其他元事件（歌词、文本等） | 丢弃 | 不进入 `Project`，计入 warning 数量 |
| 没有 tick 0 的 tempo | 补 `{tick=0, 微秒=500000}` | 工程模型要求 tick 0 有 tempo |
| 没有 tick 0 的拍号 | 补 `{tick=0, 4/4}` | 同上 |
| 没有音符也没有控制事件的轨道 | 不生成 `Track` | 例如只含 tempo 的 Conductor 轨 |
| 一条 `SmfTrack` 含多个通道 | 仍然只生成一条 `Track` | 每个 `Note`、`ControlEvent` 自带 `channel`，不拆轨 |

### 4.2 Project → MIDI（导出转换）

| 源（Project） | 目标（SMF 模型） | 转换规则 |
|---|---|---|
| `Project.ppq = 960` | `SmfFile.ppq = 960` | 固定按 960 写出 |
| `tempoMap` / `timeSignatures` / `keySignatures` | 第一条轨道的 `MetaEvent` | 各事件写在对应 tick，放在第一条 `MTrk`（即第一条 Track）；`Project` 没有轨道时单独写一条只含时间线的 `MTrk` |
| `Track.name` | `FF 03` | 写在轨道 tick 0 |
| `Note` | `NoteOn` + `NoteOff` | `NoteOn` 在 `startTick`，`NoteOff` 在 `startTick + durationTicks`，力度用 `Note.velocity` |
| `ControlEvent` | 对应通道消息 | 按 type 转回状态字节与数据字节；弯音的 14 位值拆成 LSB / MSB |
| `Tick` | `delta time`（相邻事件 tick 差） | 按事件 tick 排序后做相邻差值，再用 VLQ 编码 |
| 轨道结束 | `FF 2F 00` | 每条轨道末尾写轨道结束标记 |
| — | header（文件头） | format 1；轨道数 = Project 轨道数；`Project` 没有轨道时为 1（仅时间线轨） |

### 4.3 为什么要先经过 SMF 原始模型，再转 Project？

因为 MIDI 的字节层语义（running status：后续事件省略重复的状态字节；VLQ；delta time；状态字节高 4 位；元事件长度）和音乐语义（音符、拍号、调号）是两套东西。拆成两层后：

- 解析层只关心“字节 → 事件”，测试可以用构造器手工拼字节。
- 语义层只关心“事件 → 音乐对象”，测试可以直接构造事件列表。
- JSON 层只关心“音乐对象 ↔ 文本”，不需要理解 MIDI。
- 每层都小、都能单独测试，哪一层错了一目了然。

---

## 5. 其他模型：导入/导出报告

转换过程需要一个报告对象，把“丢了什么、修了什么”告诉调用者，不能悄悄吞掉：

```text
ImportReport（导入报告）
  sourceFormat        源 SMF 格式
  sourcePpq           源 PPQ
  projectPpq          目标工程 PPQ（960）
  smfTracks           源文件 MTrk 数量
  dawTracks           生成的 Track 数量
  notes               Note 数量
  controlEvents       ControlEvent 数量
  skippedTracks       未生成 Track 的轨道数
  unmatchedNoteOffs   没有 NoteOn 的 NoteOff 数
  unmatchedNoteOns    在 lastTick 闭合的 NoteOn 数
  sysexEvents         丢弃的 SysEx 数
  unknownMetaEvents   丢弃的其他元事件数
  warnings[]          文字提示
```

`ImportReport` 字段逐项说明：

| 字段（英文） | 中文说明 |
|---|---|
| `sourceFormat` | 源文件的 SMF 格式 |
| `sourcePpq` | 源文件 PPQ |
| `projectPpq` | 目标工程 PPQ，固定 960 |
| `smfTracks` | 源文件轨道块数量 |
| `dawTracks` | 生成的 DAW 轨道数量；DAW 是 Digital Audio Workstation，数字音频工作站 |
| `notes` | 生成的音符数量 |
| `controlEvents` | 生成的控制事件数量 |
| `skippedTracks` | 被跳过的空轨道数量 |
| `unmatchedNoteOffs` | 没有配对 `NoteOn` 的 `NoteOff` 数量 |
| `unmatchedNoteOns` | 在轨道末尾被强行闭合的 `NoteOn` 数量 |
| `sysexEvents` | 被丢弃的 SysEx 数量 |
| `unknownMetaEvents` | 被丢弃的其他元事件数量 |
| `warnings` | 文字提示列表 |

导出报告 `ExportReport` 字段：`tracks`（写出的轨道数）、`notes`（写出的音符数）、`controlEvents`（写出的控制事件数）。报告不进入 `Project`，也不写进 JSON。

---

## 6. 明确不进入 v1 模型的东西（v2 见第 8 节）

| 东西 | 原因 |
|---|---|
| `Clip`（片段） | v0.1.0 只做往返转换，不做编曲和播放窗口；轨道里直接放绝对 tick 的事件 |
| 轨道混音参数（`gain` 增益、`pan` 声像、`mute` 静音、`solo` 独奏）、`instrument`（乐器）、`automation`（自动化） | 属于引擎和编辑范围，v0.1.0 没有渲染 |
| `defaultSampleRate`（默认采样率） | 采样率是渲染参数，不是 MIDI 语义 |
| 歌词、版权、marker（标记）等文本元事件 | 明确丢弃（只计 warning），需求中已列为非目标 |
| SysEx 内容 | 同上，只计数 |
| SMPTE time division（基于帧的时间除法） | 不支持，直接解析报错 |
| SMF format 2（多个独立序列） | 不支持，直接解析报错 |
| 原 SMF 的字节级细节（running status、数据块顺序、VLQ 编码方式、原 PPQ） | 往返只保证语义一致，不保证字节相同 |

---

## 7. v0.1.0 的设计取舍（已确认）

1. **一个 SMF 轨道 → 一个 `Track`，不按通道拆轨**：MIDI 文件里一条轨道常包含多个 channel，拆轨会改变轨道结构；让 `Note.channel` / `ControlEvent.channel` 携带通道，MIDI → JSON → MIDI 更接近原样。
2. **事件用绝对 tick，没有 `Clip`**：简化 v0.1.0；后续如果要引入片段局部坐标，属于模型迁移，应先写 ADR（Architecture Decision Record，架构决策记录）。
3. **PPQ 统一为 960**：源文件 PPQ 不是 960 时换算并给出 warning；后续如果要无损保留源 PPQ，需要在 `Project` 里增加源 PPQ 字段。
4. **空轨 / Conductor（指挥）轨不保留为 `Track`**：其时间线元事件进入全局列表，轨道名不再保留（通过 report 提示）。
5. **不带对象编号（ID）与 `nextId`**：MIDI 没有 ID，保留它们会让 `JSON → MIDI → JSON` 无法逐字段相等；等后续引入编辑命令时再设计 ID 方案，并写 ADR。

以上是 v0.1.0 的取舍；其中第 2、5 条在 v0.2.0 由 `docs/decisions/0001-model-v2-decisions.md` 决策 1、2 取代（引入 Clip 相对 tick 与稳定 ID/`nextId`）。

---

## 8. v0.2.0：Project 模型 v2

本节是 v0.2.0 的权威模型；第 2、3 节描述的是 v0.1.0 的 v1 格式（保留为历史格式并可从 v1 迁移）。决策依据见 `docs/decisions/0001-model-v2-decisions.md`。

本节新增术语：`preset`（音色预设名）、`lane`（自动化轨道，即 `AutomationLane` 的简称）、`TempoMap`（由 tempo 事件列表构造的时间换算工具）、`Frame`（音频样本帧，`uint64` 计数）。

### 8.1 结构图

```text
Project
├─ ppq = 960
├─ nextId
├─ tempoMap[]              TempoEvent { tick, microsecondsPerQuarter }
├─ timeSignatures[]        TimeSignatureEvent { tick, numerator, denominator }
├─ keySignatures[]         KeySignatureEvent { tick, sharpsFlats, minor }
└─ tracks[]
   └─ Track
      ├─ id / name / channel
      ├─ gain / pan / mute / solo / route
      ├─ instrument        Instrument { id, preset }
      ├─ clips[]
      │  └─ Clip
      │     ├─ id / startTick / lengthTicks
      │     ├─ notes[]         Note { id, pitch, velocity, channel, startTick, durationTicks }
      │     └─ controlEvents[] ControlEvent { id, tick, type, channel, number?/value?/program? }
      └─ automation[]
         └─ AutomationLane
            ├─ id / parameter
            └─ points[]      AutomationPoint { tick, value }
```

### 8.2 坐标与排序（与 v1 的关键区别）

- `Clip.startTick`：绝对工程 tick。
- `Note.startTick`、`ControlEvent.tick`：**相对所在 Clip 的 `startTick`**。`Note.durationTicks` 是时长（tick 数），不随 Clip 平移。
- `AutomationPoint.tick`、`TempoEvent.tick`、`TimeSignatureEvent.tick`、`KeySignatureEvent.tick`：绝对工程 tick。
- 事件的绝对位置 = `clip.startTick + event.tick`。

规范顺序：

- `notes`：`startTick` → `pitch` → `channel` → `durationTicks` → `velocity` 升序。
- `controlEvents`：`tick` → 类型固定顺序 → `channel` → `number` → `value` → `program` 升序。
- `clips`：按 `startTick` 升序；同 `startTick` 时按 `id` 字符串字典序（如 `c10` 排在 `c9` 之前）。
- `automation`：按 `parameter` 升序；`points` 按 `tick` 升序且同 tick 只保留一个（后写入者覆盖）。
- `tracks`：保持数组顺序。

### 8.3 新字段

| 对象 | 字段（英文） | 中文说明 | 默认值 |
|---|---|---|---|
| `Project` | `nextId` | 下一个可用 ID 序号；单调递增，不随 undo 回退；上限 `0xFFFFFFFF`（序号耗尽时分配失败） | 1 |
| `Track` | `id` | 轨道 ID，格式 `t` + 序号 | 必填 |
| `Track` | `channel` | 轨道默认 MIDI 通道 0..15；新事件未指定通道时使用 | 0 |
| `Track` | `gain` | 增益，有限数 | 1.0 |
| `Track` | `pan` | 声像，`-1..1` | 0.0 |
| `Track` | `mute` | 静音 | false |
| `Track` | `solo` | 独奏 | false |
| `Track` | `route` | 输出目标，v2 固定 `"master"` | `"master"` |
| `Track` | `instrument` | 乐器引用 `{ id, preset }` | `{"id": "builtin.synth", "preset": "default"}` |
| `Clip` | `id` | 片段 ID，格式 `c` + 序号 | 必填 |
| `Clip` | `startTick` | 绝对起点 | 必填 |
| `Clip` | `lengthTicks` | 播放窗口长度（事件可在窗口外但隐藏）；`>= 0` | 必填 |
| `Note` | `id` | 音符 ID，格式 `n` + 序号 | 必填 |
| `ControlEvent` | `id` | 控制事件 ID，格式 `e` + 序号 | 必填 |
| `AutomationLane` | `id` | 自动化 lane ID，格式 `a` + 序号 | 必填 |
| `AutomationLane` | `parameter` | 参数名，v2 允许 `gain`、`pan` | 必填 |
| `AutomationPoint` | `tick` | 绝对 tick | 必填 |
| `AutomationPoint` | `value` | 数值，有限数 | 必填 |

ID 规则：
- 前缀 + 全局序号；加载时校验非空、全工程唯一、`nextId` 大于所有已有序号。
- 删除不回收序号；undo 恢复对象保持原 ID。

### 8.4 JSON v2

`daw.project` 的 `version` 为 `2`。相对 v1 的变化：

- 顶层增加 `nextId`；
- `tracks[].id`、`tracks[].channel`、`tracks[].gain`、`tracks[].pan`、`tracks[].mute`、`tracks[].solo`、`tracks[].route`、`tracks[].instrument`；
- v1 的 Track 级 `notes`/`controlEvents` 在 v2 中已经不存在；v2 加载器忽略未知字段，但 `version: 2` 的轨道若带 `notes`/`controlEvents` 而不带 `clips` 会因缺少必填字段而报错；
- `Track.name` 必须非空字符串（同 v1）；
- `tracks[].clips[]`：每个 clip 有 `id`、`startTick`、`lengthTicks`、`notes`、`controlEvents`；
- 事件 `id`；
- `tracks[].automation[]`：`id`、`parameter`、`points[]`（`tick`、`value`）；
- 轨道必须有 `id`；`clips` 可为空数组；`automation` 可为空数组。

v2 校验规则：

- 时间线：`tempoMap`、`timeSignatures` 非空且首项 `tick == 0`、严格升序；`microsecondsPerQuarter` 1..0xFFFFFF；拍号分子 1..255、分母为 2 的幂且 1..32768；`keySignatures` 可为空、按 `tick` 严格升序（首项不必为 tick 0）、`sharpsFlats` -7..7（`core/src/document.cpp` 的 `Validator::checkTimeline` 校验）；
- 位置类 tick（`Clip.startTick`、`Note.startTick`、`ControlEvent.tick`、`AutomationPoint.tick`、时间线事件 tick）为整数，范围 0..`0x0FFFFFFF`；`Clip.lengthTicks >= 0`、`Note.durationTicks >= 0`，且“起点 + 长度”的结果不超过 `0x0FFFFFFF`；
- `nextId` 在 `1..0xFFFFFFFF`，且大于所有已分配 ID 的序号；
- ID 格式必须为类型前缀 + 正整数：`t`（Track）、`c`（Clip）、`n`（Note）、`e`（ControlEvent）、`a`（AutomationLane），前缀必须与对象类型一致；全工程所有序号不重复；
- `gain` 有限数；`pan` 在 `-1..1`；`mute`/`solo` 为布尔；`channel` 0..15；`name` 非空；
- `route` 必须为 `"master"`；
- `instrument.id` 与 `instrument.preset` 非空字符串；
- `notes` 按 `startTick`、`pitch`、`channel`、`durationTicks`、`velocity` 升序；`controlEvents` 按 `tick`、类型固定顺序（`control_change` → `program_change` → `pitch_bend` → `poly_pressure` → `channel_pressure`）、`channel`、`number`、`value`、`program` 升序；`clips` 按 `startTick`、`id` 字符串字典序升序；`automation` 按 `parameter` 升序，`points` 按 `tick` 升序；
- `Clip.startTick + Clip.lengthTicks <= 0x0FFFFFFF`；
- `Note.pitch` 0..127、`Note.velocity` 1..127、`Note.channel` 0..15、`Note.durationTicks >= 0`、`Note.startTick >= 0`；`clip.startTick + note.startTick + note.durationTicks <= 0x0FFFFFFF`；
- `ControlEvent` 的数值范围同 v0.1.0 需求 FR-3（`docs/requirements.md`）：CC `number`/`value` 0..127，`program` 0..127，`pitch_bend` `value` 0..16383，压力值 0..127，`channel` 0..15，`tick >= 0`；绝对 tick `clip.startTick + event.tick <= 0x0FFFFFFF`；
- `AutomationLane.parameter` 只能是 `"gain"` 或 `"pan"`；`AutomationPoint.tick` 0..`0x0FFFFFFF`、`value` 有限数。

JSON 字段顺序固定：

- 顶层：`format`、`version`、`ppq`、`nextId`、`tempoMap`、`timeSignatures`、`keySignatures`、`tracks`；
- Track：`id`、`name`、`channel`、`gain`、`pan`、`mute`、`solo`、`route`、`instrument`、`clips`、`automation`；
- Clip：`id`、`startTick`、`lengthTicks`、`notes`、`controlEvents`；
- 其余对象按本节 8.3 字段表顺序；数组元素按规范顺序。

### 8.5 v1 → v2 迁移

- 加载 `version == 1`：按本文第 2、3 节及 `docs/requirements.md` v0.1.0 FR-3 的 v1 校验规则读入，再：
  1. 每条 Track 生成一个 Clip：
     - `clip.startTick = min(该轨所有 Note.startTick、ControlEvent.tick)`（该轨至少有一个事件，由 v1 约束保证）；
     - 事件改为相对：新 `event.tick = 旧 absolute - clip.startTick`；
     - `clip.lengthTicks = max(max(note.startTick + durationTicks), max(control.tick)) - clip.startTick`，若为 0 则取 1，且不超过 `0x0FFFFFFF - clip.startTick`。
  2. 分配 ID 的固定顺序：按 Track 数组顺序，每条轨道依次分配 `t`（轨道）、`c`（Clip），然后按 notes 的规范顺序逐个分配 `n`，再按 controlEvents 的规范顺序逐个分配 `e`；`automation` 为空不分配；`nextId` = 最大序号 + 1。例如两轨各带一个 Clip 和一个 Note：`t1`、`c2`、`n3`、`t4`、`c5`、`n6`，`nextId` = 7。
  3. 补默认值：`gain=1.0, pan=0.0, mute=false, solo=false, route="master", instrument={id:"builtin.synth", preset:"default"}, automation=[]`。
  4. 时间线、`keySignatures` 原样；按规范排序。
- 加载结果标记 `migratedFromV1`（是否由 v1 迁移而来，供 CLI 提示）。
- 只写 v2；`version` 不是 1 或 2 报错。

### 8.6 往返与导出

- `midi → Project v2 → JSON v2 → Project v2 → MIDI` 语义一致（绝对 tick 角度）；导入器生成单 Clip，`startTick` 取该轨最早事件绝对 tick，事件相对 tick，`lengthTicks` 取内容跨度（最大结束 tick − `startTick`，零跨度时为 0，截断到 `0x0FFFFFFF - startTick`；与 8.5 迁移的 0→1 规则不同）；ID 分配顺序同 8.5 节：`t`、`c`、然后按 notes 规范序 `n`、再按 controlEvents 规范序 `e`。
- 导出 SMF 时，`Note.startTick`、`ControlEvent.tick` 转回绝对 tick = `clip.startTick + event.tick`。
- 同 tick 导出优先级：轨道名/时间线 meta → 控制事件 → `NoteOn` → `NoteOff`。

---

## 9. v0.3.0：离线引擎数据模型（2026-12-24 冻结）

本节描述 v0.3.0「离线引擎」（offline engine，不接音频设备、一次性把工程渲染成文件）的数据模型。第 8 节的 `Project` 是输入、不改变；本节新增四类模型：

1. **渲染快照 `RenderSnapshot`**：从 `Project` 生成的只读扁平数据，时间单位仍是 tick（刻度）。
2. **准备后的模型**：`Renderer::prepare` 把 tick 换算成 sample（采样点，音频的最小时间单位）之后的调度表与状态。
3. **输出模型**：`OfflineRenderResult`（浮点 PCM 结果；PCM 即脉码调制，把每个采样点的幅度量化成整数存储的未压缩音频格式，这里保存的是量化前的 float 采样）。
4. **WAV 写出模型**：`WavFormat`（WAV 是标准音频文件格式）。

时间单位约定（`docs/roadmap.md` 第 5 节设计原则第 1 条：用命名区分“拍位置”与“时间/样本位置”，避免单位混用）：`Project` 与 `RenderSnapshot` 只用 tick；`prepare` 之后只用 sample；`TempoMap`（`core/tempo_map.hpp` 已有的时间换算工具）是唯一换算口。

### 9.1 渲染链路

```text
Project（第 8 节）
  │ buildRenderSnapshot()       控制线程，可分配/可抛异常
  ▼
RenderSnapshot（只读，绝对 tick）
  │ Renderer::prepare(config)   控制线程，可分配/可抛异常
  ▼
调度表 + 轨道参数 + Voice 池（Voice 即发声单元，sample 单位，固定容量）
  │ Renderer::renderBlock()     音频线程，无分配/无锁/无 IO/无异常
  ▼
float 立体声 PCM 块
  │ renderOffline() 循环        控制线程，可分配
  ▼
OfflineRenderResult（浮点立体声样本，engine 模块返回）
  │ cli 拆包传入 float 样本，调 io::WavWriter::save()（io 只依赖 core、不依赖 engine；engine 不碰文件系统）
  ▼
out.wav
```

### 9.2 `RenderSnapshot`（渲染快照）

头文件位置：`engine/include/daw/engine/render_snapshot.hpp`（v0.3.0 新建 `engine` 模块）。

```text
RenderSnapshot
├─ ppq            工程 PPQ（pulses per quarter note，每四分音符多少 tick）
├─ endTick        进入 events 的事件最大绝对 tick（仅参考，不决定总时长）
├─ tempoMap[]     归一化后的速度表（类型复用 core 的 TempoEvent）
├─ timeSignatures[] 归一化后的拍号表（v0.3 渲染不用，供后续节拍器）
├─ tracks[]
│  └─ RenderTrack
│     ├─ gain / pan / audible
│     ├─ preset   SynthPreset
│     └─ automation[]
│        └─ RenderAutomationLane { parameter, points }
└─ events[]
   └─ RenderEvent
      ├─ tick / kind / trackIndex
      ├─ pitch / velocity / noteInstance / channel
      └─ controller / value（v0.6.0 起使用）
```

| 结构 | 字段（英文） | 中文说明 | 类型 | 例子 |
|---|---|---|---|---|
| `RenderSnapshot` | `ppq` | 工程 PPQ | int | `960` |
| | `endTick` | 所有进入 `events` 的事件（v0.6.0 起含 12.1 展开的控制事件，见 12.0）的最大绝对 tick（仅参考，不决定总时长）；`events` 为空时为 0 | int64 | `480` |
| | `tempoMap` | 归一化的速度表（规则见 9.5 归一化规则）；通过 `validateProject` 的工程已满足 8.4 节时间线规则（非空、首项 tick 0、严格升序），归一化只对未经校验的 `Project` 生效 | `TempoEvent[]` | `[{0, 500000}]` |
| | `timeSignatures` | 归一化的拍号表（规则见 9.5 归一化规则）；同样只对未校验 `Project` 生效；v0.3 渲染不使用 | `TimeSignatureEvent[]` | `[{0, 4, 4}]` |
| | `tracks` | 每条轨道一份渲染参数；下标就是 `RenderEvent.trackIndex` 的值 | `RenderTrack[]` | 1 项 |
| | `events` | 展开并排序后的播放事件（绝对 tick） | `RenderEvent[]` | 见 9.6 |
| `RenderTrack` | `gain` | 静态音量（有限数） | double | `1.0` |
| | `pan` | 静态声像（pan，-1 全左 .. +1 全右） | double | `0.0` |
| | `audible` | 是否发声：有任意轨道 `solo` 时只留 `solo && !mute`，否则留 `!mute` | bool | `true` |
| | `preset` | 由 `Track.instrument`（乐器引用）查内置预设表得到的音色参数 | `SynthPreset` | 见本节下方 `SynthPreset` 表 |
| | `automation` | 只保留 `parameter` 为 `gain` 或 `pan` 的自动化曲线（lane，轨道级自动化） | `RenderAutomationLane[]` | `[]` |
| `RenderAutomationLane` | `parameter` | 参数名：`"gain"` 或 `"pan"` | string | `"gain"` |
| | `points` | 曲线点，绝对 tick，复用 core 的 `AutomationPoint {tick, value}` | `AutomationPoint[]` | `[{0, 0.5}, {960, 1.0}]` |
| `RenderEvent` | `tick` | 绝对 tick（已把 Clip 相对 tick 加到 `Clip.startTick` 上） | int64 | `0` |
| | `kind` | 事件种类，见 `RenderEventKind` | enum | `NoteOn` |
| | `trackIndex` | 所属轨道在 `RenderSnapshot.tracks` 中的下标（不是字符串 ID，渲染路径不做字符串查找） | size_t | `0` |
| | `pitch` | 音高 0..127（仅音符事件） | int | `60` |
| | `velocity` | 力度 1..127（仅音符事件；`velocity == 0` 的音符在快照构建时按防御性规则跳过，见 9.5） | int | `100` |
| | `noteInstance` | 音符实例号：同一音符的 NoteOn 与 NoteOff 共用一个值；从 1 开始，按 `tracks` 数组顺序 → 每轨 `clips` 规范顺序（8.2 节：按 `startTick` 升序、同 `startTick` 按 `id` 字典序）→ Clip 内 `notes` 规范顺序（8.2 节：按 `startTick`、`pitch`、`channel`、`durationTicks`、`velocity` 升序）依次分配；同一音高可重叠，靠它配对 | uint32 | `1` |
| | `channel` | MIDI 通道 0..15 | int | `0` |
| | `controller` | 控制器编号：`ControlChange` 事件为 CC 编号（7/11/64），`PitchBend` 事件为 0，音符事件为 0（v0.6.0 起使用，见 12.0/12.1） | int | `0` |
| | `value` | 控制值：`ControlChange` 为 CC 值 0..127，`PitchBend` 为弯音值 0..16383，音符事件为 0（v0.6.0 起使用，见 12.0/12.1） | int | `0` |

`RenderEventKind`（事件种类枚举；**数值顺序是排序语义**，同 tick 排序用）：

| 枚举值 | 数值 | 中文说明 | v0.3 / v0.6.0 |
|---|---|---|---|
| `ControlChange` | 0 | 控制器变化（v0.6.0 起由 12.1 展开 CC7/CC11/CC64） | 不产生 / 产生 |
| `PitchBend` | 1 | 弯音（v0.6.0 起由 12.1 展开） | 不产生 / 产生 |
| `NoteOff` | 2 | 松开音符 | 使用 / 使用 |
| `NoteOn` | 3 | 按下音符 | 使用 / 使用 |

`SynthPreset`（音色预设参数）：

| 字段（英文） | 中文说明 | 类型 | `default` 例子 |
|---|---|---|---|
| `waveform` | 波形（waveform）枚举：`Sine` 正弦、`Triangle` 三角、`Saw` 锯齿、`Square` 方波 | enum | `Sine` |
| `attackSeconds` | 起音（attack）：从 0 升到峰值的秒数 | double | `0.005` |
| `decaySeconds` | 衰减（decay）：从峰值降到保持电平的秒数 | double | `0.080` |
| `sustainLevel` | 保持电平（sustain，0..1） | double | `0.70` |
| `releaseSeconds` | 释放（release）：松开后降到 0 的秒数 | double | `0.050` |
| `cutoffHz` | 一阶低通滤波截止频率（cutoff，赫兹 Hz）；`0` 表示不滤波 | double | `0.0` |

字段范围：`attackSeconds`/`decaySeconds`/`releaseSeconds` 不小于 0，`sustainLevel` 在 0..1，`cutoffHz` 不小于 0 且有限（`cutoffHz` 为 0 或 ≥ `0.45 × sampleRate` 时不滤波，见 9.3 `filterAlpha`）；v0.3 只查内置 `default` 预设，这些范围由内置表保证。

### 9.3 准备后的模型（`Renderer` 内部，v0.3.0 新建）

头文件位置：`engine/include/daw/engine/renderer.hpp`（v0.3.0 新建 `engine` 模块）。这些类型在 `Renderer` 内部，调用方只接触 `Renderer` 的公开方法。

`RenderConfig`（调用方传入的渲染配置）：

| 字段 | 中文说明 | 默认 |
|---|---|---|
| `sampleRate` | 采样率（sample rate）：每秒多少个采样点 | `48000` |
| `blockSize` | 块大小（block size）：每次 `renderBlock` 处理多少个采样点 | `512` |

`ScheduledEvent`（已调度事件，`RenderEvent` 的 sample 版本）：按 `sample` 升序稳定排序；同 `sample` 保持快照 `events` 的 `tick`→`kind`→`noteInstance` 顺序。`RenderConfig` 的 `sampleRate <= 0` 或 `blockSize <= 0` 时 `prepare` 抛 `std::invalid_argument`。

| 字段 | 中文说明 | 例子 |
|---|---|---|
| `sample` | 绝对采样点位置（从工程开头第 0 个采样点算起） | `0` / `12000` |
| `trackIndex`、`pitch`、`velocity`、`noteInstance`、`kind`、`channel`、`controller`、`value` | 同 `RenderEvent`（`controller`/`value` v0.6.0 起加入，见 12.0/12.2） | — |

`TrackVoiceParams`（每条轨道的音色参数，时间换算成采样点数）：

| 字段 | 中文说明 | `default` 例子 |
|---|---|---|
| `waveform` | 波形 | `Sine` |
| `attackSamples` | 起音采样数 = `attackSeconds × sampleRate` 四舍五入 | `240` |
| `decaySamples` | 衰减采样数 | `3840` |
| `releaseSamples` | 释放采样数 | `2400` |
| `sustainLevel` | 保持电平 | `0.70` |
| `filterAlpha` | 一阶低通系数：`cutoffHz` 为 0 或不小于 `0.45 × sampleRate` 时为 `1.0`（不滤波/旁通），否则 `1 − exp(−2π × cutoffHz / sampleRate)`（公式见 `docs/requirements.md` v0.3.0 FR-3） | `1.0` |

`Voice`（发声单元；固定容量数组中一格，对应一个正在发声的音符）：

| 字段 | 中文说明 |
|---|---|
| `active` | 是否占用 |
| `releasing` | 是否处于释放阶段 |
| `noteInstance`、`trackIndex`、`channel` | 属于哪个音符、哪条轨道、哪个通道 |
| 音色参数副本：`waveform`、`attackSamples`、`decaySamples`、`releaseSamples`、`sustainLevel`、`filterAlpha` | 按下时从 `TrackVoiceParams` 拷贝 |
| `phase`、`phaseIncrement` | 相位（phase，波形走到了哪，单位弧度）与每采样点增量（由频率与采样率决定） |
| `amplitude` | 固定振幅 = `velocity / 127 × 0.1`（0.1 为已确认的固定余量，为多 voice/多轨叠加留出余量；混音结果不限制在 ±1 内，超出部分由 `WavWriter` 转 int16 时 clamp） |
| `envelope` | 当前包络（envelope，0..1 的音量乘数） |
| `age` | 按下后经过的采样数（决定起音/衰减位置） |
| `releaseStart`、`releaseAge` | 进入释放时的包络值、释放后经过的采样数 |
| `filterState` | 一阶低通滤波器的当前状态；初值 0；每采样点 `filterState += filterAlpha × (x − filterState)`，输出取 `filterState`（`filterAlpha == 1.0` 时旁通直接输出 `x`） |

`TempoSegment`（速度分段）：`startTick`（段起点 tick）、`startSeconds`（从工程开头到段起点的秒数）、`secondsPerTick`（该段每 tick 多少秒）。`prepare` 用归一化后的速度表构造一个 `core::TempoMap`（其内部已有分段），`Renderer` 不另存 `TempoSegment` 表。

`AutomationCurve`（自动化的 sample 版本）：`points`（`{frame, value}` 列表，按 `frame` 升序；由 `RenderAutomationLane.points` 的绝对 tick 经 `TempoMap::framesForTick` 换算得到，换算后同 `frame` 只保留原 tick 顺序中最后一条）、`active`（lane 是否有点；空 lane 不启用、回退静态值）、`nextIndex`/`previousFrame`/`previousValue`（求值用游标与上一个已越过点，供实现缓存；结果由以下闭式规则定义）。求值规则（采样位置 `s`）：`s <= points[0].frame` → 取 `points[0].value`；`s >= points.back().frame` → 取 `points.back().value`；否则取唯一满足 `points[i].frame < s < points[i+1].frame` 的相邻两点，按 `points[i].value + (points[i+1].value − points[i].value) × (s − points[i].frame) / (points[i+1].frame − points[i].frame)` 线性插值；单点 lane 恒取该点值。因 `points` 严格升序（同 frame 已合并），不会出现 `nextFrame == previousFrame` 的除法。

常量：`kMaxVoices = 64`（同时发声上限）、`kMidiChannelCount = 16`。

### 9.4 输出与 WAV 模型

`OfflineRenderResult`（离线渲染结果；头文件 `engine/include/daw/engine/renderer.hpp`，与 `renderOffline` 同文件）：

| 字段 | 中文说明 | 例子 |
|---|---|---|
| `sampleRate` | 采样率 | `48000` |
| `channels` | 声道数（channels） | `2` |
| `frameCount` | 总帧数（frameCount；1 帧 = 左右各 1 个采样点；等于 `Renderer::totalFrames`） | `14400` |
| `interleaved` | 交错的浮点采样：左、右、左、右…（interleaved 指左右声道交替排列） | 长度 `28800` |

`WavWriter` 类与 `WavFormat` 同在 `io/include/daw/io/wav_writer.hpp`，`serialize`/`save` 为其静态成员；只接受基础类型输入，不依赖 `engine`（`io` 与 `engine` 都只依赖 `core`，见 `CLAUDE.md` 架构红线 9）：`serialize(const float* interleaved, std::size_t frameCount, const WavFormat&) -> std::vector<std::uint8_t>`、`save(const std::filesystem::path&, const float* interleaved, std::size_t frameCount, const WavFormat&)`；`cli` 负责把 `OfflineRenderResult` 的字段拆包传入。

`WavFormat`（`io/include/daw/io/wav_writer.hpp`，v0.3.0 新建）：

| 字段 | 中文说明 | 例子 |
|---|---|---|
| `sampleRate` | 采样率 | `48000` |
| `channels` | 声道数 | `2` |
| `bitsPerSample` | 位深（每个采样点多少位） | `16` |

v0.3 写出固定为 PCM（脉码调制，未压缩）16 位、小端（little-endian，低字节在前）、立体声、44 字节 RIFF（一种容器格式）文件头。`WavWriter` 校验：`bitsPerSample != 16`、`channels != 2`、`sampleRate <= 0` 抛 `std::invalid_argument`；`frameCount > (0xFFFFFFFF − 36) / (channels × 2)`（RIFF chunk size 超过 32 位）抛 `std::invalid_argument`；两项校验都在读 `interleaved` 缓冲之前（`frameCount == 0` 不解引用，可为空指针）。

### 9.5 转换规则

**tick → sample**（`prepare` 使用，调用 `core::TempoMap::framesForTick(tick, sampleRate)`）：

```text
secondsForTick(tick) = 各段累计秒 + (tick − 段起点) × 每段 secondsPerTick
sample = TempoMap::framesForTick(tick, sampleRate)   // 内部按 long double 精确秒数 llround
```

每段 `secondsPerTick = (microsecondsPerQuarter / 1e6) / ppq`，`TempoMap` 内部累计秒用 `long double`（`TempoMap::secondsAt`），`secondsForTick` 是它的 `double` 投影；`framesForTick` 内部用 `long double` 精确秒数 `llround`，因此与单元测试中的 `TempoMap::framesForTick` 结果一致；不要拿 `secondsForTick` 的 `double` 结果再乘 `sampleRate`（边界 tick 可能差 1 个采样点）。`attackSamples`/`decaySamples`/`releaseSamples` 同样用 `llround(seconds × sampleRate)` 取整。用绝对位置换算，不按块累加，因此没有累计漂移，且与 `blockSize` 无关。

**归一化规则**（`buildRenderSnapshot` 对速度表/拍号表）：输入满足 8.4 节时间线规则（非空、首项 tick 0、严格升序）时原样使用；不满足时按固定顺序兜底（只对未经 `validateProject` 的 `Project` 生效）：① 空表 → 补 `[{tick 0, 缺省值}]`（速度 500000、拍号 4/4）并结束；② 按 `tick` 稳定排序；③ 同 `tick` 多条 → 只保留原数组中该 `tick` 最靠后的一条；④ 若去重后首项 `tick > 0` → 在 tick 0 补一条缺省值，归一化结果交给 `prepare` 构造 `TempoMap`；若去重后首项 `tick < 0`（未校验工程）则不再改动，`prepare` 构造 `TempoMap` 时抛 `std::invalid_argument`。`buildRenderSnapshot` 只校验 `gain`/`pan`（`gain` 必须有限、`pan` 在 -1..1，非法抛错）与 `instrument`（未知抛错），不校验 `Project` 的其余字段。

**note → 事件**（`buildRenderSnapshot`）：

- 绝对起点 = `Clip.startTick + Note.startTick`；绝对终点 = 起点 + `durationTicks`。
- 播放窗口 = `[Clip.startTick, Clip.startTick + Clip.lengthTicks)`：起点在窗口之外（`< Clip.startTick` 或 `≥ Clip.startTick + Clip.lengthTicks`）→ 整条跳过；终点 > 窗口末尾 → 终点截到窗口末尾。
- `durationTicks == 0` 跳过；`velocity == 0` 也跳过（v2 校验要求 `Note.velocity` 在 1..127，此条仅防御未经校验的 `Project`）。
- 生成 `NoteOn`（`tick = 起点`）与 `NoteOff`（`tick = 终点`），共享同一 `noteInstance`；`noteInstance` 只对实际进入 `events` 的音符按 9.2 的分配顺序（`tracks` 数组顺序 → 每轨 `clips` 规范顺序 → Clip 内 `notes` 规范顺序）从 1 连续编号（被窗口丢弃、零时长、零力度的音符不占号）。

**排序**：`events` 按 `tick` 升序 → `kind` 数值升序（ControlChange 0 → PitchBend 1 → NoteOff 2 → NoteOn 3）→ `noteInstance` 升序；v0.6.0 起使用稳定排序（同 tick 同 kind 同 `noteInstance` 保持插入顺序，见 12.1）。

**轨道**：`audible` 先算好放进 `RenderTrack`；`preset` 由 `(instrument.id, instrument.preset)` 查内置表，未知则 `buildRenderSnapshot` 抛错；`gain` 非有限或 `pan` 不在 `-1..1` 抛错；只保留 `gain`/`pan` 自动化（其他 `parameter` 忽略）。

**控制事件**：v0.3.0 忽略，不进入 `events`；v0.6.0 起按 12.1 只展开 CC7/CC11/CC64 与 Pitch Bend，其余仍不进入 `events`。

**总帧数**：v0.3.0 为「对每条轨道取该轨最后一个 `NoteOff` 的 sample + 该轨的 `releaseSamples`；`totalFrames` = 各轨结果的最大值；没有任何 `NoteOff` 事件的工程（含空工程）为 0」。v0.6.0 起按 12.4 的 `hasRelease`/`lastRelease` 规则（无 CC64 的工程结果与 v0.3.0 相同）。

**renderBlock 规则**：`renderBlock(interleaved, frames)` 调用一次处理 `min(frames, blockSize, totalFrames − 当前绝对采样点)` 帧并返回实际处理帧数；`totalFrames` 已到达时返回 0；要求 `interleaved.size() >= 2 × min(frames, blockSize, totalFrames − 当前绝对采样点)`。逐 sample 处理，每个采样点 `s` 按以下顺序：

1. **处理事件**：事件游标处理所有 `sample == s` 的事件（同 sample 按调度顺序，依次处理）。`NoteOn` 找空闲 `Voice`（`Renderer` 暴露被忽略计数，测试可断言；满 64 时忽略新音符并计数），初始化 `active=true`、`releasing=false`、`phase=0`、`age=0`、`envelope=0`、`releaseAge=0`、`filterState=0`，`phaseIncrement = 2π × 440 × 2^((pitch − 69) / 12) / sampleRate`，`amplitude = velocity / 127 × 0.1`，音色参数从 `TrackVoiceParams` 拷贝。`NoteOff` 按 `noteInstance` 找 `active && !releasing` 的 voice：`releaseStart` 取该 voice 按当前 `age` 用下方包络分段公式算出的值（不是上一采样遗留的 `envelope` 字段）、`releaseAge = 0`、`releasing = true`；`releaseSamples == 0` 时该 voice 立即 `active = false`（不输出）。
2. **计算每个 `active` voice 的输出**：
   - 包络：未释放时按 `age` 取分段值：若 `attackSamples > 0 && age < attackSamples` → `envelope = age / attackSamples`；否则若 `decaySamples > 0 && age < attackSamples + decaySamples` → `envelope = 1 − (1 − sustainLevel) × (age − attackSamples) / decaySamples`；否则 `envelope = sustainLevel`（`attackSamples == 0` 时直接进入衰减段，`age = 0` 起 `envelope = 1`；`decaySamples == 0` 时直接进入保持段）。已释放时无视 `age` 所处阶段，按 `envelope = releaseStart × (releaseSamples − releaseAge) / releaseSamples`（`releaseAge = 0..releaseSamples − 1`），`releaseAge` 到达 `releaseSamples` 后 voice `active = false`；最后一个释放采样为 `releaseStart / releaseSamples`，不额外输出 0 采样。
   - 波形：`x = sin(phase) × envelope × amplitude`；若该轨 `filterAlpha < 1.0`，一阶低通 `filterState += filterAlpha × (x − filterState)`，取 `filterState` 作为 voice 输出（`filterAlpha == 1.0` 不滤波，直接取 `x`）。
   - 轨道混音：voice 输出乘该轨当前左/右增益加入该轨累加器（每个采样点内 `Voice` 按池下标 0..63 升序累加，轨道按 `trackIndex` 升序累加，保证浮点求和顺序固定）。静态 gain/pan 先换成左右增益（balance law，声像平衡律：pan<0 左 1、右 1+pan；pan>0 左 1−pan、右 1；中心双 1）；automation 存在且有点时按 9.3 的 `AutomationCurve` 求值规则逐 sample 线性插值覆盖静态值（首点前取首点、末点后取末点；插值结果 gain clamp（夹取）到 ≥0、pan clamp 到 -1..1；不设上限，`interleaved` 允许超出 ±1）；空 lane 回退静态值；`audible == false` 的轨道贡献 0。
   - 推进状态：`phase += phaseIncrement`、`age += 1`（释放中同时 `releaseAge += 1`）。
   - 混音结果不限制在 ±1 内，`renderBlock` 与 `renderOffline` 不做限幅/软削波；超出 ±1 的部分由 `WavWriter` 转 int16 时夹取。
3. **交错写入**：左、右依次写入输出缓冲。

**确定性**：同输入同 `RenderConfig` 输出逐字节一致（含固定的 `Voice` 池下标升序、轨道 `trackIndex` 升序求和顺序）；不同 `blockSize` 逐样本一致（所有状态跟绝对 sample 位置走）。

### 9.6 例子

工程（`Project`，字段见第 8 节）：`ppq 960`、`tempoMap = [{tick 0, microsecondsPerQuarter 500000}]`（120 BPM）、`timeSignatures = [{tick 0, 4, 4}]`、采样率 48000（`RenderConfig`）→ 每 tick 25 个 sample；一条轨道 `id "t1"`、`gain 1.0`、`pan 0.0`、`mute false`、`solo false`、`instrument {id "builtin.synth", preset "default"}`、`automation []`；轨道下一个 Clip `id "c2"`、`startTick 0`、`lengthTicks 960`、`notes [{id "n3", pitch 60, velocity 100, channel 0, startTick 0, durationTicks 480}]`、`controlEvents []`。

快照（9.2）：`events = [{tick 0, kind NoteOn, trackIndex 0, pitch 60, velocity 100, noteInstance 1, channel 0, controller 0, value 0}, {tick 480, kind NoteOff, trackIndex 0, pitch 60, velocity 100, noteInstance 1, channel 0, controller 0, value 0}]`；`tracks[0].preset = {Sine, 0.005, 0.080, 0.70, 0.050, 0}`；`endTick 480`。

准备（9.3）：`scheduled = [{sample 0, kind NoteOn, noteInstance 1}, {sample 12000, kind NoteOff, noteInstance 1}]`；`attackSamples 240、decaySamples 3840、releaseSamples 2400、filterAlpha 1.0`；`totalFrames = 12000 + 2400 = 14400`（0.3 秒）。

渲染（按 9.5 的 renderBlock 规则）：`interleaved` 长 28800 个 float。包络取值：采样点 0..239 起音（`age=0` 时 `envelope=0`，`age=239` 时 `239/240`）；`age=240` 进入衰减且 `envelope=1`（起音从 0 到 1 共 241 个采样）；240..4079 衰减（`age=4079` 时 `1 − 0.3 × 3839/3840`）；4080..11999 保持 0.7；12000 处 `NoteOff` 进入释放，释放采样 `releaseAge=0..2399` 取 `0.7 × (2400 − releaseAge)/2400`（12000 处 0.7，14399 处 `0.7/2400`，为最后一个释放采样），随后 voice 归还。

WAV：14400 帧 × 2 声道 × 2 字节 = 57600 字节数据 + 44 字节头 = 57644 字节；RIFF chunk size = 36 + 57600 = 57636。

### 9.7 已确认的设计点（2026-12-24 冻结）

1. `RenderEvent` 预留 `ControlChange`/`PitchBend` 枚举值（0/1）以及 `controller`/`value` 字段；v0.3 不产生这两类事件（v0.6.0 起由 12.1 展开使用，见 12.0）。
2. 总帧数 = 各轨（该轨最后一个 `NoteOff` 的 sample + 该轨 `releaseSamples`）的最大值；没有任何 `NoteOff` 的工程为 0 帧（v0.6.0 起按 12.4 的 `hasRelease`/`lastRelease` 规则，无 CC64 时结果相同）。
3. `RenderSnapshot` 带 `timeSignatures`（归一化，v0.3 渲染不使用，供后续节拍器）。
4. 未知 `instrument.id`/`preset` 在构建快照时抛错。
5. `audible` 在快照里算好，不留给渲染阶段。
6. `Voice` 满 64 时忽略新音符并计数。
7. v0.3 只做 `default` 一个 preset，其余 preset 留到后续版本。

---

## 10. v0.4.0：实时播放数据模型（2026-12-25 冻结）

本节描述 v0.4.0「实时播放」（realtime playback，把工程实时送到音频设备播放，不生成文件）的新增数据模型。第 8 节的 `Project` 与第 9 节的 `RenderSnapshot` / `Renderer` 是输入与渲染核心，本节在它们之上新增四类模型：

1. **设备抽象 `AudioDevice`**：`platform` 模块的平台音频输出接口。
2. **`Renderer` 的实时扩展**：`locate`、`frameForTick`、`positionFrames` 三个公开方法。
3. **播放会话 `PlaybackSession`**：在音频线程上驱动渲染器的走带（transport，指播放/停止/定位这类控制状态）与播放中快照切换。
4. **节拍器 `ClickTrack`**：实时点击声（click，节拍器发出的短提示音）的生成与混音。

下文把调用 `PlaybackSession::render` 的设备音频线程简称**音频线程**（audio thread），把调用会话控制方法的线程简称**控制线程**（control thread）。`CAS` 指 compare-and-swap（比较并交换）原子操作；“退休栈”指存放被换下来的旧渲染程序、等待控制线程释放的无锁栈。

### 10.1 实时播放链路

```text
Project（第 8 节）
  │ buildRenderSnapshot()                        控制线程，可分配/可抛异常
  ▼
RenderSnapshot（9.2 节，只读）
  │ PlaybackSession 构造 / updateSnapshot()       控制线程，prepare 新 RenderProgram 与其 ClickTrack
  ▼
RenderProgram（渲染程序：快照 + 节拍器 + 已 prepare 的渲染器）
  │ PlaybackSession::render(interleaved, frames)  音频线程，无分配/无锁/无 IO/无异常
  │   ├─ 块边界：取走 pending 新程序、应用 locate / play / stop 请求
  │   ├─ 流式调用 Renderer::renderBlock、循环区间回绕
  │   └─ 混入 active 程序的 ClickTrack（节拍器开启时）
  ▼
float 立体声 PCM 块（frames × 2 个 float；PCM 的含义见 9.4 节）
  │ AudioDevice（音频设备抽象；Windows 后端用 WASAPI（Windows Audio Session API）的共享模式）的音频线程回调
  ▼
扬声器
```

### 10.2 `AudioDevice`（音频设备抽象）

头文件位置：`platform/include/daw/platform/audio_device.hpp`（v0.4.0 新建 `platform` 模块）。`AudioDevice` 的所有方法 `info`/`running`/`start`/`stop` 都是纯虚函数，带虚析构 `virtual ~AudioDevice() = default;`；类本身不可拷贝、不可移动。

`AudioDeviceInfo`（设备信息）：

| 字段（英文） | 中文说明 | 类型 | 例子 |
|---|---|---|---|
| `sampleRate` | 采样率（sample rate，每秒多少个采样点） | int | `48000` |
| `channels` | 声道数（固定 2） | int | `2` |
| `bufferFrames` | 缓冲区帧数（buffer，一次回调请求的帧数；1 帧 = 左右各 1 个采样点） | int | `960`（20 毫秒 × 48000） |

`AudioRenderCallback`（音频渲染回调）：`void (*)(void* context, float* interleaved, std::size_t frames) noexcept`。音频线程调用；`context` 由宿主（host，这里指调用 `start` 的一方）传入，播放会话传 `PlaybackSession*`；`interleaved` 是长度为 `frames × 2` 的浮点交错缓冲（interleaved，左右声道交替排列）；回调必须不分配内存、不加锁、不做文件 I/O、不抛异常、不阻塞。`PlaybackSession` 另外提供一个静态回调函数把 `context` 转发到自己的 `render`（`static void renderCallback(void* context, float* interleaved, std::size_t frames) noexcept`）。

`AudioDevice`（音频设备抽象类）：

| 方法（英文） | 中文说明 | 调用线程 |
|---|---|---|
| `AudioDeviceInfo info() const noexcept` | 设备信息：`sampleRate`（来自设备混音格式）与 `channels` 在 `start` 前可用；`bufferFrames` 在 `start` 前是请求值（Windows 后端取 `llround(0.02 × sampleRate)`），`start` 成功后更新为设备实际缓冲帧数（`GetBufferSize()`，见下） | 任意 |
| `bool running() const noexcept` | 音频线程是否仍在运行：`start` 成功后为 true；`stop` 后或设备线程因错误退出后为 false；`start` 之前为 false | 任意 |
| `void start(AudioRenderCallback callback, void* context)` | 启动设备并按当前可用帧数调用回调（每次最多 `bufferFrames` 帧）；失败抛 `std::runtime_error`；每个设备实例只能 `start` 一次，`stop` 后再 `start` 抛 `std::runtime_error` | 控制线程 |
| `void stop() noexcept` | 停止设备并等待音频线程结束（join，等待线程退出）；幂等；析构时若仍在运行则自动调用 `stop()` | 控制线程 |

设备契约：`start` 成功后 `info().bufferFrames` 更新为设备实际缓冲帧数（Windows 后端取 `GetBufferSize()`，此后不变）；音频线程每次回调传入的 `frames` 是当前可用帧数，满足 `1 <= frames <= info().bufferFrames`（不保证每次等于 `bufferFrames`；`PlaybackSession::render` 接受任意 `frames`）；`stop` 返回后不再调用回调；`start` 失败后 `running()` 为 false、资源已释放、析构安全。

`~PlaybackSession()`（控制线程，在设备 `stop()` 之后）释放 `active_`、`pending_` 与整条 `retiredHead_` 链上的所有 `RenderProgram`（调用方不需要先 `collectRetired()`；若已调用则链为空）。

工厂函数 `std::unique_ptr<AudioDevice> createDefaultAudioDevice()`：Windows 返回默认输出设备的 WASAPI 后端（只打开并读取设备信息，不开始推流）；其他平台抛 `std::runtime_error`（v0.4.0 没有其他平台后端，Android 后端属阶段 8「Android 音频后端」）。

Windows 后端（`platform/src/audio_device_wasapi.cpp`，只在 Windows 编译；平台无关部分放在 `platform/src/audio_device.cpp`）：

- WASAPI（Windows Audio Session API）**共享模式**（shared mode，不独占设备、不需要管理员权限）、**事件驱动**（event-driven，等待设备事件后填充缓冲）。`start` 的顺序：`Initialize`（20 毫秒缓冲时长）→ `GetBufferSize()` 作为实际 `bufferFrames` 更新 `info()` → `SetEventHandle`（先注册事件，再预填）→ 调用一次回调按 `bufferFrames` 预填首个缓冲并 `ReleaseBuffer` → `Start` 推流 → 启动设备线程。设备线程循环：先检查停止标志（为 true 则退出），再 `WaitForSingleObject(hEvent, 100 毫秒)`（有限超时，超时后回到循环开头重查停止标志）；事件返回后、取缓冲前**再检查一次停止标志**（为 true 则退出）→ `GetCurrentPadding` 算可用帧数 `available = bufferFrames − padding`；`available > 0` 时 `GetBuffer(available)`、调用回调（`frames = available`）、`ReleaseBuffer(available)`。
- 混音格式（mix format）必须是 float32（32 位浮点数）、双声道、交错：`wFormatTag` 为 `WAVE_FORMAT_IEEE_FLOAT`，或 `WAVE_FORMAT_EXTENSIBLE` 且子格式为 `KSDATAFORMAT_SUBTYPE_IEEE_FLOAT`；`nChannels == 2`；`wBitsPerSample == 32`。不满足时 `start` 抛 `std::runtime_error`，不做格式转换。采样率取混音格式的 `nSamplesPerSec`（不做采样率转换）。
- 设备线程申请 Windows「Pro Audio」线程优先级（`AvSetMmThreadCharacteristics`），失败不影响功能。
- `stop` 置停止标志、调用 `SetEvent(hEvent)` 唤醒等待中的设备线程、join 设备线程（等待线程结束）、释放音频客户端对象；因为设备线程在等待前与等待超时后都检查停止标志，join 不会挂起，`stop` 返回后不再调用回调。

### 10.3 `Renderer` 的实时扩展（v0.4.0 新增方法）

头文件：`engine/include/daw/engine/renderer.hpp`（第 9 节既有类型不变）。`prepare(config)` 除了现有行为外，还把构造出的 `core::TempoMap` 保存为内部成员（供 `frameForTick` 只读访问，不在渲染路径上构造）。新增三个公开方法：

| 方法（英文） | 中文说明 | 调用线程 |
|---|---|---|
| `void locate(std::uint64_t frame)` | 把渲染位置跳到绝对采样点 `min(frame, totalFrames)`：清空 `Voice` 池（全部 `active=false`，含每个 voice 的 `filterState`）、事件游标移到第一个 `sample >= 定位后位置` 的事件、`currentSample = 定位后位置`、每条轨道的 `gain`/`pan` `AutomationCurve` 游标复位。不追音：正在响的音符直接停止，不补触发。要求已 `prepare`（会话保证）；不分配、不抛异常。 | 音频线程（无并发访问时） |
| `std::uint64_t frameForTick(core::Tick tick) const` | 用 `prepare` 时保存的 `TempoMap::framesForTick(tick, sampleRate)` 把 tick 换成绝对采样位置；`prepare` 之前调用抛 `std::logic_error` | 控制线程 / 音频线程只读 |
| `std::uint64_t positionFrames() const` | 当前绝对采样位置（下一次 `renderBlock` 输出的起始帧）；`prepare` 之前为 0 | 音频线程 |

`locate` 之后 `renderBlock` 从定位后位置继续：处理 `min(frames, blockSize, totalFrames − currentSample)` 帧并返回实际处理帧数；`currentSample >= totalFrames` 时返回 0。`totalFrames()` 与 `ignoredNoteOns()` 含义不变（`ignoredNoteOns` 不因 `locate` 清零）。

`AutomationCurve` 游标在 `locate(frame)` 后的复位值（可测试的不变量）：设定位后位置为 `f`，对每条曲线，`nextIndex` = 第一个 `points[nextIndex].frame > f` 的下标（`upper_bound`）；`previousFrame`/`previousValue` = 最后一个 `frame <= f` 的点的 `frame` 与 `value`；若不存在这样的点（`f` 小于首点帧），`previousFrame = 0`、`previousValue = points[0].value`。复位后下一次求值结果等于 9.3 节闭式规则在 `f` 处的值。

### 10.4 `PlaybackSession`（播放会话）

头文件位置：`engine/include/daw/engine/playback.hpp`（v0.4.0 新建）。

内部类型 `RenderProgram`（渲染程序，不可拷贝、不可移动）：成员按以下顺序声明——`RenderSnapshot snapshot;`、`ClickTrack click;`、`Renderer renderer;`、`RenderProgram* retireNext = nullptr;`。`renderer` 持有对 `snapshot` 的引用，因此 `snapshot` 必须先于 `renderer` 声明（析构顺序相反：`renderer` 先析构）；`click` 由控制线程在 `prepare` 新程序时用新快照与新 `renderer` 调 `ClickTrack::prepare` 生成（可分配、可抛异常），之后音频线程只调用 `active->click.reset/mix`。`retireNext` 只在音频线程把程序压入退休栈时写一次，之后只读；程序在堆上由控制线程 `new` 创建、由控制线程 `delete`，音频线程从不创建/销毁 `RenderProgram`（只调用其 `Renderer::locate`/`renderBlock` 与 `ClickTrack::reset`/`mix`，并做原子指针交换与入栈）。

构造函数：`PlaybackSession(RenderSnapshot snapshot, const RenderConfig& config)`，控制线程调用；用 `snapshot` 与 `config` 创建首个 `RenderProgram`（`Renderer::prepare(config)` 与 `ClickTrack::prepare(...)` 可分配、可抛异常；非法 `RenderConfig` 或非法快照抛 `std::invalid_argument`，分配失败抛 `std::bad_alloc`）；保存 `config` 供 `updateSnapshot` 复用。会话本身不创建、不打开设备；调用方负责保证 `config.sampleRate` 与设备 `info().sampleRate` 一致（会话不校验）。

会话原子状态（私有字段按 `CLAUDE.md` 约定带尾下划线，不与同名方法冲突）：

| 字段 | 中文说明 | 类型 | 初值 |
|---|---|---|---|
| `playing_` | 音频线程的播放中标志（块级；只由音频线程在块边界写，控制线程只读） | `std::atomic<bool>` | `false` |
| `playRequested_` | 控制线程的播放请求（`play()` 置 true、`stop()` 置 false，控制线程 `store(true)`；音频线程块边界 `exchange(false)` 取走） | `std::atomic<bool>` | `false` |
| `stopRequested_` | 控制线程的停止请求（`stop()` 置 true、`play()` 置 false，控制线程 `store(true)`；音频线程块边界 `exchange(false)` 取走） | `std::atomic<bool>` | `false` |
| `finished_` | 是否播到结尾（只由音频线程在块边界写；控制线程只读，`play()` 不改它，是否重新开始由音频线程按块边界时的值判断） | `std::atomic<bool>` | `false` |
| `positionFrames_` | 块级播放位置：最近一次 `render` 结束时停止的绝对采样位置 | `std::atomic<std::uint64_t>` | `0` |
| `totalFrames_` | 当前 `active` 程序的总帧数 | `std::atomic<std::uint64_t>` | 首个程序的 `totalFrames` |
| `sampleRate_` | 会话采样率（= `config.sampleRate`） | `std::atomic<int>` | `48000` |
| `loopEnabled_` / `loopStartTick_` / `loopEndTick_` | 循环区间开关与起止 tick（三个独立原子量；`loopStartTick_`/`loopEndTick_` 为 `std::atomic<core::Tick>`） | 原子量 | `false` / `0` / `0` |
| `metronomeEnabled_` | 节拍器开关 | `std::atomic<bool>` | `false` |
| `metronomeResetRequest_` | 请求在块边界把节拍器对齐到当前位置 | `std::atomic<bool>` | `false` |
| `active_` | 当前程序指针（音频线程独占读写） | `RenderProgram*` | 首个程序 |
| `pending_` | 待切换程序（原子指针，控制线程发布） | `std::atomic<RenderProgram*>` | `nullptr` |
| `retiredHead_` | 退休栈栈头（原子指针） | `std::atomic<RenderProgram*>` | `nullptr` |
| `locateRequest_` | 待生效定位请求的帧号（`kNoLocate = std::numeric_limits<std::uint64_t>::max()` 是保留哨兵，表示无请求；`locateFrame` 不会写入该值） | `std::atomic<std::uint64_t>` | `kNoLocate` |

所有用于音频线程的原子量类型都必须 `is_always_lock_free`（`bool`、`int`、`std::uint64_t`、`core::Tick`、指针），不得用 `std::atomic<大结构体>`（会退化为内部锁）；代码中用 `static_assert` 固定。`setLoop` 依次写 `loopStartTick_`、`loopEndTick_`、`loopEnabled_` 三个原子量，音频线程在块边界分别读取，因此重设循环期间的一个块边界可能读到新旧混合的区间（旧起点配新终点）；这是允许的、下一个块边界自愈；`setLoop` 的返回值只看夹取后的 `endTick` 与 `startTick`。内存序记号：`acq_rel` 为获取-释放（acquire-release，保证本线程之前的读写对之后获得同一原子量的线程可见）；`release` 为释放；`relaxed` 为仅保证原子性、不做同步；控制线程用 `release` 或更强写入，音频线程 `exchange(acq_rel)` 取走。`setLoop` 的写入顺序：先写 `loopStartTick_`、`loopEndTick_`，再写 `loopEnabled_ = true`；`clearLoop` 先写 `loopEnabled_ = false`，再把两个 tick 清零；`loopStartTick()`/`loopEndTick()` 返回当前原子值（`clearLoop` 后为 0）。

控制线程方法：

| 方法（英文） | 中文说明 |
|---|---|
| `void play() noexcept` | 置 `playRequested_ = true`、`stopRequested_ = false`；不改 `finished_`/`playing_`。开始/继续/重新开始全部由音频线程在下一个块边界按当时的 `finished_` 决定（见 `render` 第 4 步） |
| `void stop() noexcept` | 置 `stopRequested_ = true`、`playRequested_ = false`；请求在块边界重置节拍器游标；位置与 voice 保留 |
| `void locateFrame(std::uint64_t frame) noexcept` | 把请求帧号（原样，不截断；`frame == kNoLocate` 时改存 `kNoLocate − 1`，保证不会被当成“无请求”）用 `locateRequest_.store(frame, std::memory_order_release)` 存入；多次调用后者覆盖前者；真正的截断与生效在下一个块边界执行（见 `render` 第 2 步）；若请求在音频线程块边界处理途中到达，则由下一次 `render` 的 `exchange` 取走 |
| `bool setLoop(core::Tick startTick, core::Tick endTick) noexcept` | 设置循环区间 `[startTick, endTick)`（半开）；先把 `endTick` 夹到 `kMaxTick`（`0x0FFFFFFF`，避免 `frameForTick` 溢出），再校验 `startTick < 0` 或 `startTick > kMaxTick` 或夹取后 `endTick <= startTick`，不满足则返回 false 且不改变原循环；成功返回 true；下一个块边界生效 |
| `void clearLoop() noexcept` | 关闭循环区间并把起止 tick 清零 |
| `bool loopEnabled() const noexcept` | 读 `loopEnabled_` |
| `core::Tick loopStartTick() const noexcept` / `core::Tick loopEndTick() const noexcept` | 读循环区间起止 tick（未开启时为 0） |
| `void setMetronomeEnabled(bool enabled) noexcept` | 开关节拍器；启用时置 `metronomeResetRequest_ = true` |
| `bool metronomeEnabled() const noexcept` | 读 `metronomeEnabled_` |
| `void updateSnapshot(RenderSnapshot snapshot)` | 用会话 `config` 创建新 `RenderProgram`（`Renderer::prepare` + `ClickTrack::prepare`，可分配、可抛异常；失败抛错且 `pending_` 与旧程序保持不变）；用 `pending_.exchange(newProgram, std::memory_order_acq_rel)` 发布，返回的旧指针若非空则由控制线程 `delete`（音频线程取走前多次更新会合并，只保留最后一个）； |
| `void collectRetired() noexcept` | `retiredHead_.exchange(nullptr, std::memory_order_acq_rel)` 一次取走整条链并逐个释放；只由控制线程调用 |
| `bool playing() const noexcept` | 读 `playing_`（块级状态；`play()` 后要等下一次 `render` 才变为 true） |
| `bool finished() const noexcept` | 读 `finished_` |
| `std::uint64_t positionFrames() const noexcept` | 读 `positionFrames_` |
| `std::uint64_t totalFrames() const noexcept` | 读 `totalFrames_` |
| `int sampleRate() const noexcept` | 读 `sampleRate_` |

音频线程方法 `void render(float* interleaved, std::size_t frames) noexcept`：写满 `frames × 2` 个 float（左右声道交错），按以下顺序处理：

1. **块边界切换**：`RenderProgram* next = pending_.exchange(nullptr, std::memory_order_acq_rel)`；若 `next` 非空：
   - `next->renderer.locate(positionFrames_)`（`positionFrames_` 不截断，保持原值；超过新 `totalFrames` 时 `locate` 截到新 `totalFrames`，`positionFrames_` 原值保留）；
   - 把旧 `active_` 压入 `retiredHead_` 无锁栈（`node->retireNext = retiredHead_.load(std::memory_order_relaxed)`，再 `compare_exchange_weak` 循环，成功用 `acq_rel`、失败用 `relaxed`；旧程序只入栈一次、不复用，因此不需要标签指针防 ABA（ABA 问题：某线程读到栈头指针 A 后，A 被弹出又被换回，该线程的 CAS 会误以为未变））；
   - `active_ = next`；`totalFrames_.store(next->renderer.totalFrames())`；`active_->click.reset(positionFrames_)`；
   - 若 `positionFrames_ >= totalFrames_`：按第 7 步同一公式用新程序判定循环（`loopEnabled_` 为 true 时算 `startFrame`/`endFrame`）；循环有效则 `active_->renderer.locate(startFrame)`、`positionFrames_ = startFrame`、`active_->click.reset(startFrame)`、`finished_ = false`（`playing_` 不变）；循环无效才 `finished_.store(true)`、`playing_.store(false)`。
2. **定位请求**：`std::uint64_t frame = locateRequest_.exchange(kNoLocate, std::memory_order_acq_rel)`；若 `frame != kNoLocate`：截到 `totalFrames_`（`frame = min(frame, totalFrames_)`），`active_->renderer.locate(frame)`，`positionFrames_ = frame`，`active_->click.reset(frame)`；`frame >= totalFrames_` 时按第 7 步同一公式判定循环：循环有效则 `active_->renderer.locate(startFrame)`、`positionFrames_ = startFrame`、`active_->click.reset(startFrame)`、`finished_ = false`（`playing_` 不变）；循环无效才 `finished_ = true`、`playing_ = false`；`frame < totalFrames_` 时 `finished_ = false`（若在循环区间外，第 7 步会跳到 `startFrame`）。
3. **停止请求**：若 `stopRequested_.exchange(false, std::memory_order_acq_rel)` 为 true：`playing_ = false`；`active_->click.reset(positionFrames_)`（清正在响的 click）；不改变 `positionFrames_` 与 voice 池。
4. **播放请求**：若 `playRequested_.exchange(false, std::memory_order_acq_rel)` 为 true：
   - 若 `finished_` 为 true：重新开始——读取 `loopEnabled_.load(std::memory_order_acquire)` 与 `loopStartTick_`/`loopEndTick_` 当前值，按第 7 步相同的循环换算算 `startFrame`/`endFrame`；循环有效（`startFrame < endFrame`）时 `locate(startFrame)`，否则 `locate(0)`；`positionFrames_ = 定位后位置`；`active_->click.reset(positionFrames_)`；`finished_ = false`；`playing_ = true`；
   - 否则（未到结尾）：`playing_ = true`（保留位置与 voice，从停止处继续）；
   - 若 `totalFrames_ == 0`（空工程）：`finished_ = true`、`playing_ = false`，剩余帧写 0（第 6 步起不再渲染）。
5. **节拍器重置请求**：若 `metronomeResetRequest_.exchange(false, std::memory_order_acq_rel)` 为 true：`active_->click.reset(positionFrames_)`。
6. **停止态**：`!playing_` 时把 `frames × 2` 个 float 写 0 并返回（前面的切换/定位/请求已生效，位置不推进）。
7. **循环检查**：循环开启时用 `active_->renderer.frameForTick` 计算 `startFrame = frameForTick(loopStartTick_)`、`endFrame = min(frameForTick(loopEndTick_), totalFrames_)`；循环有效指 `startFrame < endFrame`。有效循环且 `positionFrames_ < startFrame || positionFrames_ >= endFrame` 时：`active_->renderer.locate(startFrame)`、`positionFrames_ = startFrame`、`active_->click.reset(startFrame)`（位置在循环区间外时在块边界跳到循环起点）。
8. **渲染**：从 `positionFrames_` 起按段填满 `frames` 帧。每段长度 `段长 = min(剩余帧, config.blockSize, endFrame − 当前位置, totalFrames_ − 当前位置)`（循环无效时忽略 `endFrame` 项，只按 `totalFrames_` 截）。调用 `active_->renderer.renderBlock(interleaved + 已填帧 × 2, 段长)` 得到实际写入帧数 `n`，已填帧 += `n`。每段结束后：
   - 若循环有效且当前位置到达 `endFrame`：回绕——`active_->renderer.locate(startFrame)`、`positionFrames_ = startFrame`、`active_->click.reset(startFrame)`，继续填剩余帧；一个 `render` 内可多次回绕（每次回绕至少推进 `段长 >= 1`，不会无限循环；若 `段长 == 0` 视为无法继续）。
   - 否则若当前位置到达 `totalFrames_`（或 `renderBlock` 返回 0）：剩余帧写 0，`finished_ = true`、`playing_ = false`，结束本块。
9. **节拍器**：`metronomeEnabled_` 为 true 时，对每段刚渲染好的缓冲（在渲染器输出之后）调用 `active_->click.mix(段缓冲指针, 段帧数, 段绝对起始帧)`；叠加直接相加、不做限幅（超过 ±1 的部分由设备/系统混音器削波）。
10. **更新位置**：`positionFrames_ = 本块结束位置`（块级位置，不是逐样本精确报告）。

`play()` / `stop()` / `locateFrame()` 只写原子量并立即返回；它们的效果在下一次 `render` 的块边界体现（`playing()`/`finished()`/`positionFrames()` 反映的是最近一次 `render` 之后的状态）。`playRequested_` 与 `stopRequested_` 两个请求标志由控制线程写、音频线程在块边界 `exchange(false)` 取走：正常单线程调用时 `play()` 与 `stop()` 互相清掉对方的请求标志，两者不会同时为 true；若两个线程并发调用 `play()` 与 `stop()` 导致块边界看到两者同时为 true，第 3 步先消费停止、第 4 步再消费播放，结果取决于调用顺序，这是允许的。

### 10.5 `ClickTrack`（节拍器）

头文件位置：`engine/include/daw/engine/click_track.hpp`（v0.4.0 新建）。

内部游标 `nextClick` 指向下一个尚未处理的拍点（下标）；常量：`kClickSeconds = 0.02`（click 时长 20 毫秒）、`kClickAmplitude = 0.25`、强拍频率 `1500 Hz`、弱拍频率 `1000 Hz`、`kMaxActiveClicks = 8`（同时正在响的 click 上限）、`kMaxClicks = 1'000'000`（拍点总数上限）。

click 波形：对 `i = 0 .. clickFrames − 1`，`sample(i) = kClickAmplitude × sin(2π × f × i / sampleRate) × (1 − i / clickFrames)`，其中 `clickFrames = llround(kClickSeconds × sampleRate)`，强拍 `f = 1500`、弱拍 `f = 1000`；左右声道叠加同一个值。

拍点（click 在哪个采样点开始）生成规则（`prepare` 时一次算好）：

- `beatTicks = max(1, kProjectPpq × 4 / denominator)`（一拍多少个 tick；`kProjectPpq = 960`，与 `Renderer` 内部 `TempoMap` 使用的 PPQ 一致；整数除法向下取整，`denominator > 3840` 时 `kProjectPpq × 4 / denominator` 为 0，取 1 作为退化值）；`barTicks = numerator × beatTicks`（一小节多少个 tick）。`numerator`（分子）与 `denominator`（分母）来自 `snapshot.timeSignatures`。
- 每个拍号段的右边界是下一个 `TimeSignatureEvent` 的 tick（最后一段到 `snapshot.endTick`）；每个拍号段从段起点重新起拍：段起点以及距段起点为 `barTicks` 整倍数的拍点是强拍，其余拍点是弱拍。
- 拍点 tick 从 0 开始，`tick < snapshot.endTick` 为止（`endTick` 是进入 `events` 的事件最大绝对 tick，释放尾巴期间不生成 click；`endTick == 0` 时没有拍点）；每个拍点用 `renderer.frameForTick(tick)` 换成绝对采样位置。拍点总数上限 `kMaxClicks = 1'000'000`：估算拍点数为各拍号段拍点数之和（段内 `floor((段长 − 1) / beatTicks) + 1`；`段长` 为该拍号段右边界减左边界；`段长 <= 0` 的拍号段跳过），超过 `kMaxClicks` 时 `prepare` 抛 `std::invalid_argument`（防止极小 `beatTicks` 与大 `endTick` 组合造成巨量分配）。

方法：

| 方法（英文） | 中文说明 | 调用线程 |
|---|---|---|
| `void prepare(const RenderSnapshot& snapshot, const Renderer& renderer, int sampleRate)` | 生成拍点表与强/弱两段波形，保存 `sampleRate`；可分配、可抛异常（估算拍点数超过 `kMaxClicks` 时抛 `std::invalid_argument`）；调用方保证 `renderer` 已 `prepare` 且其采样率等于 `sampleRate`（`ClickTrack` 不校验） | 控制线程 |
| `void reset(std::uint64_t frame) noexcept` | `nextClick` 指向第一个拍点帧 `>= frame` 的拍点；清空全部正在响的 click（`frame` 之前开始的 click 被丢弃；`frame` 及之后的拍点会在后续 `mix` 中重新触发） | 音频线程 |
| `void mix(float* interleaved, std::size_t frames, std::uint64_t startFrame) noexcept` | 把帧区间 `[startFrame, startFrame + frames)` 内开始以及正在响的 click 叠加到交错缓冲 | 音频线程 |

`mix` 的细节：先跳过 `nextClick` 指针处所有 `clickFrame < startFrame` 的拍点（推进 `nextClick`）；然后按 `nextClick` 顺序处理 `clickFrame ∈ [startFrame, startFrame + frames)` 的拍点——若正在响的 click 数已达 `kMaxActiveClicks`，丢弃该新 click，**同样推进 `nextClick`**（避免阻塞后续拍点）；否则登记一个正在响的 click（记录拍点帧 `clickFrame` 与强/弱波形），并推进 `nextClick`。对每个正在响的 click，在区间内的每个绝对帧 `a` 取 `i = a − clickFrame`（这是相对 click 起点的偏移，不是段内偏移）；`0 <= i < clickFrames` 时把 `sample(i)` 加到该帧左右声道；`i` 达到 `clickFrames` 后该 click 结束（移除）。一个 click 可以跨多个 `mix` 段继续（由 `i = a − clickFrame` 自然保证）。

`PlaybackSession` 对节拍器的接线：`ClickTrack` 是 `RenderProgram` 的成员，由控制线程在构造/`updateSnapshot` 时 `prepare`，音频线程只调用 `active_->click.reset/mix`；`setMetronomeEnabled(true)`、`stop()`、定位生效、循环回绕、播放重新开始、快照切换都会把节拍器 `reset` 到当前播放位置；关闭节拍器后不再调用 `mix`（正在响的 click 立即静音；下次启用时 `reset` 清空）；节拍器不改变 voice、`totalFrames` 与音乐事件，不进入离线 `renderOffline` 与 WAV 输出。

### 10.6 走带规则

- **位置单位**：`positionFrames_` 与 `locateFrame(frame)` 用绝对采样位置（从工程开头第 0 个采样点算起）；循环区间用 tick（音乐时间），由当前程序 `Renderer::frameForTick` 换算。
- **play / stop**：`play()` 只置请求（调用方在 `start` 后需调用 `play()` 才会开始播放），音频线程在块边界按当时的 `finished_` 处理：为 true 时重新开始（有效循环回到循环起点，否则定位到 0），否则从当前位置继续（保留 voice）。`stop()` 只停止推进、保留位置与 voice（不调用 `locate`）；再次 `play()` 从停止位置继续（voice 保留的是 `stop` 时的状态；在无前序尾音时与离线结果对应切片一致）。
- **locate**：`locateFrame(frame)` 只存原样帧号；块边界截到 `totalFrames_` 后执行，立即截断（不做淡出）；不追音；voice 池、滤波器、automation 游标、节拍器游标全部复位。定位到 `>= totalFrames_` 时按第 7 步同一公式判定循环：循环有效则跳到 `startFrame`（`finished_ = false`、`playing_` 不变），无效才置 `finished_ = true`、`playing_ = false`。
- **finished**：只由音频线程写：在到达 `totalFrames_` 无法继续时置 true 并停 `playing_`；之后 `render` 输出静音，直到 `play()` 触发的下一次块边界重新开始。空工程（`totalFrames == 0`）：`play()` 后下一次 `render` 的块边界（第 4 步）立即置 `finished_ = true`、`playing_ = false` 并输出静音。
- **循环**：区间 `[startFrame, endFrame)`，`endFrame = min(frameForTick(endTick), totalFrames_)`（`endTick` 在 `setLoop` 时夹到 `kMaxTick`）；循环有效指 `startFrame < endFrame`。循环有效且播放中（`playing_ == true`）时：位置在区间外则块边界跳到 `startFrame`；到达 `endFrame` 回绕到 `startFrame`（`locate` + 节拍器 `reset`）；`finished_` 保持 false、`playing_` 保持 true；停止态（`playing_ == false`）下切循环不改 `playing_`；`clearLoop()` 后恢复正常结束语义；超出工程末尾的 `endTick` 由 `endFrame` 截到 `totalFrames_`。
- **快照切换**：`updateSnapshot` 在控制线程准备新程序；块边界切换；保持 `positionFrames_`（不截断）；新程序 `locate` 到该位置；不追音、不做交叉淡化；切换后若 `positionFrames_ >= 新 totalFrames_`：新快照下循环有效时按第 7 步跳到 `startFrame`（`locate(startFrame)`、`positionFrames_ = startFrame`、`click.reset(startFrame)`、`finished_ = false`、`playing_` 不变），循环无效时才置 `finished_ = true`、`playing_ = false`；准备失败保留旧程序与原 `pending_`；多次更新合并为最后一个 pending；旧程序由 `collectRetired()` 释放。
- **走带状态**：`playing_`、`positionFrames_`、循环、节拍器开关不属于 `Document`，不进入 undo/redo，不写入工程 JSON。
- **线程边界**：控制线程只调用控制方法；音频线程只调用 `render`；`active_` 程序的内部状态由音频线程独占；`playing()` 等查询是原子读；调用方必须先 `device.stop()`（join 音频线程）再销毁 `PlaybackSession` 与设备对象（设备的回调 `context` 指向会话）；`PlaybackSession` 析构不调用设备 `stop`。
- **对象回收**：`RenderProgram` 只在控制线程 `new`/`delete`：`updateSnapshot` 释放被 `pending_.exchange` 返回的旧 pending，`collectRetired()` 释放 `retiredHead_.exchange(nullptr)` 取走的链；音频线程从不 `delete`。

### 10.7 例子

工程：与 9.6 相同参数（120 BPM、PPQ 960、`timeSignatures = [{tick 0, 4, 4}]`、48000 采样率），音符改为 `startTick 0, durationTicks 1920`，Clip `lengthTicks 1920`。每 tick 25 个 sample：NoteOn frame 0、NoteOff frame 48000、release 2400 → `totalFrames = 50400`（1.05 秒）。`beatTicks = 960 × 4 / 4 = 960`：拍点 tick 0（强拍，frame 0）与 tick 960（弱拍，frame 24000）；`endTick = 1920`，不生成 tick 1920 的拍点；`clickFrames = 960`。

假设 `RenderConfig{sampleRate = 48000, blockSize = 512}`、设备 `bufferFrames = 1056`：

- 从 0 播放：前 47 次 `render(interleaved, 1056)` 每次内部调用 `renderBlock` 3 次（512 + 512 + 32）；第 48 次只写入 768 个有效帧（`renderBlock` 2 次：512 + 256），其余 288 帧补零；比较流式与离线逐样本一致只比较前 50400 帧。
- `locateFrame(24000)`：下一次 `render` 的块边界生效，从 frame 24000 起渲染；节拍器 `reset(24000)`，弱拍 click 在 frame 24000 开始。
- `setLoop(0, 1920)`：循环帧区间 `[0, 48000)`；播放到 48000 回绕到 0，回绕时 `locate(0)` 清空 voice 并 `click.reset(0)`；循环有效时 `finished` 恒为 false。
- `setLoop(0, 40)`：循环帧区间 `[0, 1000)`（40 tick × 25 sample），小于 `bufferFrames = 1056`；一次 `render` 内回绕一次（1056 帧里前 1000 帧一个循环、后 56 帧下一个循环的开头）。
- `updateSnapshot(新快照)`：下一次 `render` 块边界切换；位置保留；旧程序入退休栈；`collectRetired()` 释放旧程序。
- 无循环、无节拍器、无定位时，流式输出的前 50400 帧与 `renderOffline(原快照, {48000, 512})` 逐样本一致。

### 10.8 已确认的设计点（2026-12-25 冻结）

1. 实时播放复用第 9 节的 `Renderer` 与 `RenderSnapshot`，不新建第二套渲染路径；`Renderer` 只增加 `locate`、`frameForTick`、`positionFrames` 三个方法（`prepare` 额外保存 `TempoMap` 成员）。
2. `locate` 不追音：正在响的音符直接停止，不补触发；定位立即截断，不做淡出/淡入；`stop` 只停推进、保留 voice 与位置。
3. 快照切换保持播放位置；不追音、不做交叉淡化（交叉淡化留到后续版本）。
4. `platform` 只在 Windows 提供 WASAPI 共享模式后端；非 Windows 的 `createDefaultAudioDevice()` 抛 `std::runtime_error`；Android 后端与 NDK（Android Native Development Kit，Android 原生开发工具包）交叉编译挪到阶段 8「Android 音频后端」；CI 保持 `ubuntu-latest`（用假设备测会话），Windows WASAPI 由开发机本地验证。
5. 循环与节拍器是走带/监听状态，不进入 `Document`、undo 与工程 JSON；循环点用 tick 表示；节拍器 click 不进入离线输出。
6. 音频线程不分配、不加锁、不做 I/O、不抛异常、不 delete 对象：会话原子量均为 `is_always_lock_free` 的基本类型；`pending_`/`locateRequest_` 用 `exchange(acq_rel)`、`retiredHead_` 用 CAS 循环入栈与 `exchange(nullptr)` 出栈、`metronomeResetRequest_`/`playRequested_`/`stopRequested_` 用 `exchange(false)`；旧程序由控制线程 `collectRetired()` 释放；`ClickTrack::prepare` 只在控制线程调用。
7. 设备 `bufferFrames` 由设备决定；`RenderConfig.blockSize` 由调用方选择（通常取设备 `info().bufferFrames`），`render(frames)` 内部可多次调用 `renderBlock` 填满任意 `frames`。


---

## 11. v0.5.0：命令/查询入口数据模型（2026-12-26 冻结）

本节描述 v0.5.0「命令/查询入口完善」新增的**请求/响应模型**：查询请求文件 `daw.query`、查询结果 JSON、`daw_cli session` 的行协议。第 8 节的 `Project` 与第 9、10 节的渲染/实时模型是输入，本节不修改它们；命令 JSON（`schema 1` + `baseVersion` + `commands`，v0.2.0 FR-5）保持原形状不变。gateway（网关，把外部命令/查询接到 core 的边界层）本版本只在决策文档中定义边界，不建目录、不写代码。

### 11.1 查询请求文件 `daw.query`

文件是一段 JSON 文本，顶层对象有两个字段（其他顶层字段忽略，与命令 JSON 一致）：

| 字段（英文） | 中文说明 | 类型 | 例子 |
|---|---|---|---|
| `schema` | 模式版本（固定整数 1） | 整数 | `1` |
| `queries` | 查询数组（query，只读请求；数组可为空） | 数组 | `[{"op":"get_project_summary"}]` |

- `schema` 必须是整数 `1`：缺失报 `schema is required`；`1.0`、`"1"`、`null`、`true` 等非整数报 `schema must be the integer 1`；其他整数报 `unsupported schema N`（与 `io/src/command_json.cpp` 对命令文件的三分支一致）。
- `queries` 的每一项是一个查询对象 `{ "op": "<操作名>", "args": { ... } }`：`op`（操作名）必填、必须是字符串；`args`（参数）可省略，省略与 `{}` 等价；`args` 存在但不是对象（数组、字符串、数字、`null`）报错；每项对象内的未知字段忽略（方便以后扩展）。
- 结果：JSON 数组，长度与 `queries` 相同，顺序相同，每个元素是该查询的结果数据本身（不再包一层 `data`）。
- 文本格式：单行紧凑 JSON（`nlohmann::ordered_json::dump()`），键序固定（见 11.2 表）。

### 11.2 查询 op 表

| `op` | `args` | 结果 JSON 形状 | 失败条件（`QueryJsonError`） |
|---|---|---|---|
| `get_project_summary` | 无 | `{"ppq":<ppq>,"tracks":N,"clips":N,"notes":N,"controlEvents":N}`（同 `core::summarizeProject`；`ppq` 取 `summary.ppq`，当前工程模型固定 960，即 `core::document.hpp` 的 `kProjectPpq`） | — |
| `list_tracks` | 无 | Track 数组（每个元素同下方对象字段表的 Track 行） | — |
| `get_track` | `{trackId: string}` | Track 对象 | `trackId` 缺失/非字符串；`track '<id>' does not exist` |
| `get_clip` | `{clipId: string}` | Clip 对象 | `clipId` 缺失/非字符串；`clip '<id>' does not exist` |
| `get_clip_notes` | `{clipId: string}` | Note 数组（规范顺序） | 同上（`clip '<id>' does not exist`） |
| `get_clip_control_events` | `{clipId: string}` | ControlEvent 数组（规范顺序） | 同上（`clip '<id>' does not exist`） |
| `get_track_automation` | `{trackId: string}` | AutomationLane 数组（按 `parameter` 升序） | `trackId` 缺失/非字符串；`track '<id>' does not exist` |
| `get_timeline` | 无 | `{"tempoMap":[...],"timeSignatures":[...],"keySignatures":[...]}`（同 `QueryJson::timeline`） | — |

- 未知 `op`：报错，消息含 `unknown query op: <op>`。
- 结果 JSON 中对象的字段名与键序与 `daw.project` v2（8.4 节）及现有 `QueryJson` 输出一致：

| 对象 | 字段（按输出键序） |
|---|---|
| Track（`QueryJson::track`） | `id`, `name`, `channel`, `gain`, `pan`, `mute`, `solo`, `route`, `instrument`（`{id, preset}`）, `clips`（Clip 数组）, `automation`（AutomationLane 数组） |
| Clip（`QueryJson::clip`） | `id`, `startTick`, `lengthTicks`, `notes`（Note 数组）, `controlEvents`（ControlEvent 数组） |
| Note | `id`, `pitch`, `velocity`, `channel`, `startTick`, `durationTicks` |
| ControlEvent | `id`, `tick`, `type`, `channel`，再按类型追加：CC/`poly_pressure` → `number`, `value`；`program_change` → `program`；`pitch_bend`/`channel_pressure` → `value` |
| AutomationLane | `id`, `parameter`, `points`（`{tick, value}` 数组） |
| Timeline | `tempoMap`（`{tick, microsecondsPerQuarter}`）, `timeSignatures`（`{tick, numerator, denominator}`）, `keySignatures`（`{tick, sharpsFlats, minor}`） |

### 11.3 `QueryJson` 接口与错误

- `io/include/daw/io/query_json.hpp`（改现有文件；`io/src/query_json.cpp` 实现）：
  - `class QueryJsonError : public std::runtime_error {};`（继承 `std::runtime_error` 的构造函数）。
  - `static std::string summary(const core::ProjectSummary&);`
  - `static std::string tracks(const std::vector<core::Track>&);`
  - `static std::string automation(const std::vector<core::AutomationLane>&);`
  - `static std::string run(const core::Project& project, std::string_view queryJson);`
  - 保留现有 `showLine`/`notes`/`controlEvents`/`track`/`clip`/`timeline` 不变。
- `summary` 的键序固定为 `ppq`、`tracks`、`clips`、`notes`、`controlEvents`（`ppq` 取 `summary.ppq`）；`tracks`/`automation` 为空时输出 `[]`。
- `run` 的行为：解析 `queryJson` → 依次执行每个查询 → 返回结果数组 JSON 文本；任何一项失败都抛 `QueryJsonError`，不返回部分结果。
- 错误消息前缀 `Query JSON: `（与 `CommandJsonError` 的 `Command JSON: ` 对应）。典型消息：
  - `Query JSON: invalid JSON: ...`
  - `Query JSON: root must be an object`
  - `Query JSON: schema is required` / `schema must be the integer 1` / `unsupported schema N`
  - `Query JSON: queries is required` / `queries must be an array`
  - `Query JSON: queries[i] must be an object`
  - `Query JSON: queries[i].op is required` / `must be a string` / `unknown query op: <op>`
  - `Query JSON: queries[i].args must be an object`
  - `Query JSON: queries[i].args.trackId is required` / `must be a string`
  - `Query JSON: queries[i].args.clipId is required` / `must be a string`
  - `Query JSON: clip '<id>' does not exist` / `track '<id>' does not exist`
- 查询只读：不修改 `Project`，不受 `Editor::version()`/`baseVersion` 影响（与 v0.2.0 FR-4 一致）。
- 错误检查顺序：先解析 JSON → 顶层与信封（`schema`、`queries`）→ 对每个查询先查 `op`（未知 op 先报，与命令 JSON 未知 op 先报一致）→ 再查 `args` 与字段 → 最后查 ID 存在性。

### 11.4 CLI 命令与退出码（v0.5.0 新增）

| 命令 | `argv` 个数 | 成功输出 | 失败 |
|---|---|---|---|
| `query <project.json> <query.json>` | 4 | 结果数组 JSON 行（以换行符结尾） | 读查询文件失败：stderr `error: cannot open file: <path>`（新约定，`cli` 自己打开文件；不带 `Project JSON:`/`Command JSON:` 前缀）；查询文件错误：stderr `error: Query JSON: <message>`；两者都 stdout 空、退出码 1；`argv` 个数错：退出码 2、stderr usage |
| `automation <project.json> <trackId>` | 4 | lane 数组 JSON 行（以换行符结尾） | 未知 trackId：`error: track '<id>' does not exist`、退出码 1；`argv` 个数错：退出码 2 |
| `session <project.json>` | 3 | 见 11.5 行协议 | 加载工程失败：stderr `error:`、退出码 1；`argv` 个数错：退出码 2；会话内命令错误不退出（stderr `error:`） |

- v1 工程输入时，三个命令都先输出 stderr 迁移提示（`note: migrated project from version 1 to version 2`），与既有命令一致；`query` 读查询文件失败时迁移提示仍先输出（加载工程在读取查询文件之前）。
- `query` 读查询文件失败的消息为 `error: cannot open file: <path>`（`<path>` 为参数原文；这是 `cli` 自己读查询文件的新约定，不经过 `ProjectJson`/`CommandJson` 的前缀）。
- 既有 CLI 命令（`midi2json`/`json2midi`/`edit`/`show`/`notes`/`controls`/`render`/`play`）的格式与退出码不变；`printUsage` 增加 `query`/`automation`/`session` 三行。

### 11.5 `daw_cli session` 行协议

- 可测试入口（`cli/cli_app.hpp` 声明；该头文件补 `<functional>`、`<memory>`、`<istream>`、`<ostream>` 与 `daw/core/editor.hpp`、`daw/platform/audio_device.hpp` 包含；`daw_cli_lib` 已 `PUBLIC` 链接 `daw_platform`，不需要改 CMake）：`using AudioDeviceFactory = std::function<std::unique_ptr<daw::platform::AudioDevice>()>;` 与 `int runSession(core::Editor& editor, std::istream& in, std::ostream& out, std::ostream& err, AudioDeviceFactory deviceFactory);`。`daw::cli::run` 的 `session` 分支：加载工程（v1 迁移提示）→ `Editor(project)` → `runSession(editor, std::cin, std::cout, std::cerr, &daw::platform::createDefaultAudioDevice)` → 返回其退出码（0）。测试用 `std::istringstream` + `std::ostringstream` ×2 + 返回 `FakeDevice` 的工厂。
- 逐行读 `in` 到 EOF（或 `quit`/`exit`）；**不打印提示符**。行处理：
  - 去掉行首尾的空白（空白指空格 `' '` 与制表符，行尾的 `\r` 也去掉）；空行忽略。
  - 按第一个空白切成命令名 `name` 与参数部分 `argument`（`argument` 再去首尾空白）。
  - 若 `argument` 长度 ≥ 2 且首尾是同种引号（`"` 或 `'`），去掉最外层两个引号；否则按原文本处理（`argument` 是首个空白之后的整段原文，因此 `save a b.json` 的路径就是 `a b.json`，无引号也保留空格；引号只是可选的包裹，用于把路径显示成一段）。
  - 行内不解析转义。
  - 无参数命令（`status`、`show`、`undo`、`redo`、`play`、`stop`、`help`、`quit`、`exit`）若带多余 `argument` → 忽略多余参数照常执行（不报错）；需要参数的命令把整个 `argument` 当作参数（如 `notes c2 extra` 的 clipId 是 `c2 extra`，查不到就按未知 clipId 报错）；`loop` 要求 `argument` 恰好 2 段（见下）。
- 输出行一律以换行符结尾；错误一律写 `err`、格式 `error: <message>`，会话不中断；`quit`/`exit`/EOF 时先停止播放（若有），退出码 0。

**版本与 `baseVersion`**：`Editor` 从 `version=0` 开始；每次成功的 `batch`、`undo`、`redo` 都使 `version` 加 1（`undo`/`redo` 不回退版本，`core/src/editor.cpp` 的语义）；`undoDepth` 为 undo 栈长度（上限 100），`redoDepth` 为 redo 栈长度；新的 `batch` 成功后 `redoDepth` 清零。`batch` 的命令文件顶层 `baseVersion` 必须等于执行前的 `version`，否则整批被拒，错误为 `CommandError` 原文（`baseVersion N does not match current version M`）。会话只经 `CommandJson::loadFile` + `Editor::executeBatch` 执行命令文件，不接受其他批处理 API。

**命令表**（`<n>` 计数为执行后全工程计数，同 `summarizeProject`/`show`；`<ids>` 为 `createdIds` 逗号分隔，可为空；`<path>` 为去掉外层引号后的参数原文）：

| 命令 | 成功后输出（每次一行，除非注明） | 失败/边界（写 `err`，除非注明） |
|---|---|---|
| `batch <commands.json>` | `applied: tracks=<t> notes=<n> controlEvents=<e> created=<ids>`；若会话处于播放中且 `updateSnapshot` 成功，再额外输出一行 `snapshot: updated` | 读文件/解析/`baseVersion` 不匹配/执行失败：`error: <message>`（`CommandJsonError`/`CommandError` 原文），状态、版本不变；无参数：`error: batch requires a commands file` |
| `undo` | `undo: ok`（`version` +1） | 无可撤销：`undo: nothing to undo`（输出到 out，不是 err） |
| `redo` | `redo: ok`（`version` +1） | 无可重做：`redo: nothing to redo`（输出到 out） |
| `status` | 两行：① `version=<v> undoDepth=<u> redoDepth=<r> tracks=<t> clips=<c> notes=<n> controlEvents=<e>`；② 见下方三种形式之一 | — |
| `show` | `ppq=960 tracks=<t> clips=<c> notes=<n> controlEvents=<e>`（同顶层 `show` 的 `QueryJson::showLine`） | — |
| `notes <clipId>` | Note 数组 JSON 行（同顶层 `notes`） | 未知 clipId：`error: clip '<id>' does not exist`；无参数：`error: notes requires a clip id` |
| `controls <clipId>` | ControlEvent 数组 JSON 行（同顶层 `controls`） | 未知 clipId：`error: clip '<id>' does not exist`；无参数：`error: controls requires a clip id` |
| `automation <trackId>` | lane 数组 JSON 行（同顶层 `automation` 与 `QueryJson::automation` 输出） | 未知 trackId：`error: track '<id>' does not exist`；无参数：`error: automation requires a track id` |
| `save <project.json>` | `saved: <path>` | 写失败：`error: <message>`；无参数：`error: save requires a path` |
| `play` | `playing: frames=<totalFrames> sampleRate=<info.sampleRate>` | 已 active 且未 `finished()`：`error: already playing`；已 active 且 `finished()`：先停旧会话再重新开始（不报错，输出同左）；设备工厂抛错/返回空/格式不满足/快照失败：`error: <message>`（保持 inactive） |
| `stop` | `stopped` | 未 active：`not playing`（输出到 out） |
| `loop <startTick> <endTick>` | `loop: on <start>..<end>` | 参数非法或播放中 `setLoop` 返回 false：`error: invalid loop region`（原配置不变） |
| `loop off` | `loop: off` | — |
| `loop` | `loop: on <start>..<end>` 或 `loop: off` | — |
| `metronome on` / `metronome off` | `metronome: on` / `metronome: off` | 其他参数：`error: metronome requires on or off` |
| `metronome` | `metronome: on` 或 `metronome: off` | — |
| `help` | 固定文本（见下） | — |
| `quit` / `exit` | 无输出，退出码 0 | — |
| 其他 | — | `error: unknown command: <name>` |

**`status` 第二行的字面模板**（三种形式，均以 ` loop=<loop>` 与 ` metronome=<on|off>` 结尾，`<loop>` 为 `off` 或 `on <start>..<end>`；`active` 时 `loop=`/`metronome=` 取自活动 `PlaybackSession` 的 `loopEnabled()`/`loopStartTick()`/`loopEndTick()`/`metronomeEnabled()`，`inactive` 时取自会话层保存的配置）：

```text
playback: inactive loop=off metronome=off
playback: active position=0/14400 frames loop=off metronome=off
playback: active position=14400/14400 frames finished loop=off metronome=off
```

- `inactive`：会话当前没有活动播放会话（从未 `play`、已 `stop`，或 `play` 失败）。
- `active position=<pos>/<total> frames`：`pos`/`total` 取自活动 `PlaybackSession::positionFrames()`/`totalFrames()`；`finished()` 为 true 时在 `frames` 后追加 ` finished`（不改变 `active` 状态；需 `stop` 或再次 `play` 才会更换会话）。
- `status` 的 `clips/notes/controlEvents` 计数同 `show`/`summarizeProject`（含窗口外隐藏内容）。

**`help` 的固定文本**：

```text
commands:
  batch <commands.json>   apply one transaction
  undo | redo
  status
  notes <clipId>
  controls <clipId>
  automation <trackId>
  show
  play                    start realtime playback
  stop                    stop realtime playback
  loop <startTick> <endTick>   set loop region
  loop off                clear loop region
  loop                    print loop state
  metronome on|off        enable/disable metronome
  metronome               print metronome state
  save <project.json>
  help
  quit
```

（`help` 是唯一的多行输出；其余命令每次输出 0 行、1 行或 `status` 的 2 行。`quit` 与 `exit` 等价，文本里只列 `quit`。）

**脚本 → 期望输出对照**（示意工程：1 轨 1 clip 2 音符；`valid.json` 是 `schema 1`、`baseVersion: 0` 的单个 `set_track_name` 命令；`out.json` 为保存路径）：

```text
输入（9 条命令）：
  status
  batch valid.json
  status
  undo
  status
  redo
  status
  save out.json
  quit
stdout（12 行，按输入逐条对应）：
  version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0
  playback: inactive loop=off metronome=off
  applied: tracks=1 notes=2 controlEvents=0 created=
  version=1 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0
  playback: inactive loop=off metronome=off
  undo: ok
  version=2 undoDepth=0 redoDepth=1 tracks=1 clips=1 notes=2 controlEvents=0
  playback: inactive loop=off metronome=off
  redo: ok
  version=3 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0
  playback: inactive loop=off metronome=off
  saved: out.json
```

（`quit` 无输出；四组 `status` 的 `version`/`undoDepth`/`redoDepth` 依次是 0/0/0、1/1/0、2/0/1、3/1/0。）

**播放命令语义**：

- `active` 是会话层标记：会话持有非空 `PlaybackSession` 且 `device->start` 已被调用（**不**用 `PlaybackSession::playing()`，它要等下一次 `render` 才为 true）。`active` 时 `status` 的 `loop=`/`metronome=` 读 `PlaybackSession` 的 getter（因此能验证 `setLoop`/`setMetronomeEnabled` 在播放会话上生效）；`inactive` 时读会话层保存的配置。
- 测试工厂约定（`tests/platform/fake_audio_device.hpp` 的 `daw::test::FakeDevice`）：工厂每次调用返回一个新实例（`FakeDevice` 只能 `start` 一次），且必须显式带非零 `AudioDeviceInfo`：`FakeDevice(AudioDeviceInfo{48000, 2, 1056})`（默认构造 `bufferFrames == 0` 会让 `RenderConfig.blockSize == 0`，`Renderer::prepare` 抛 `std::invalid_argument`）；测试在工厂里保留返回设备的裸指针（如 `auto* raw = new FakeDevice(info); return std::unique_ptr<AudioDevice>(raw);`）以便 `pump()`；`pump()` 每次推进 `info.bufferFrames` 帧，循环为 off 时 `pump()` 到 `finished()` 需 `ceil(totalFrames / bufferFrames)` 次（14400/1056 → 14 次）；`FakeDevice::pump` 要求 `running()`（`start` 后为 true）且 `1 <= frames <= info.bufferFrames`。
- `play`：`active` 且未 `finished` → `error: already playing`；`active` 且 `finished` → 先 `device->stop()`、销毁旧会话与设备（不输出 `stopped`），再按下面流程重新开始（不报 `already playing`，只输出 `playing:` 行）；未 `active` → `device = deviceFactory()` → `info = device->info()` → `RenderConfig{info.sampleRate, info.bufferFrames}` → `PlaybackSession(buildRenderSnapshot(editor.project()), config)` → 应用会话 `loop`（若有，`setLoop`）与 `metronome`（`setMetronomeEnabled`）→ `device->start(&PlaybackSession::renderCallback, &session)` → `session.play()` → 输出 `playing: frames=<total> sampleRate=<sr>`、置 `active`（顺序同 v0.4 FR-8：先 `start` 后 `play`）。任何一步抛错：若设备已创建先 `device->stop()` 再销毁，`active` 保持 false，`error: <message>`。
- `stop`：`active` → `device->stop()`、销毁 `PlaybackSession` 与设备、`active = false`、输出 `stopped`；否则输出 `not playing`。
- `loop <startTick> <endTick>`：`argument` 按空白切分必须恰好 2 段，每段是十进制整数（可带一个前导 `+`，不允许 `-`、十六进制、小数点、其他字符）；会话层校验 `start >= 0`、`end > start`、`end <= 0x0FFFFFFF`（`core::kMaxTick`；超上限直接拒绝，不依赖 `setLoop` 的夹取）；校验通过后先保存为会话循环配置、`active` 时再调用 `playback.setLoop(start, end)`（会话层已校验通过的 `<start, end>` 必然满足 `setLoop` 的约束，返回 false 只是不可达的防御性分支 → `error: invalid loop region`，不影响已保存的配置）；成功输出 `loop: on <start>..<end>`。`loop off`：清除配置（`active` 时 `clearLoop()`）→ `loop: off`。`loop`：输出 `loop: on <start>..<end>` 或 `loop: off`。
- `metronome on|off`：设置开关；`active` 时调用 `playback.setMetronomeEnabled`；输出 `metronome: on|off`。`metronome`：输出当前状态。
- `loop`/`metronome` 是会话层状态：`stop` 后保留，下次 `play` 重新应用（`setLoop`/`setMetronomeEnabled`）；不进入 `Project`、undo 与工程 JSON。
- 播放中（`active`）的 `batch`/`undo`/`redo` 成功后在本次命令输出之后执行 `updateSnapshot(buildRenderSnapshot(editor.project()))` 再 `collectRetired()`：成功额外输出一行 `snapshot: updated`；失败 `err` 输出 `error: snapshot: <message>`、旧快照继续。

### 11.6 已确认的设计点（2026-12-26 冻结）

1. 查询请求文件是独立格式 `daw.query`（`schema: 1` + `queries`），不并入命令文件；命令 JSON 保持 v0.2.0 的 `schema 1` 形状不变。
2. 查询在请求层把未知 ID 当错误（与 CLI `notes`/`controls` 现有行为一致）；`core::query` 的 C++ 函数保持 `std::nullopt`/空序列语义不变。
3. 8 个查询 op 覆盖现有 `core::query` 的全部函数族（概要、轨道列表/单轨、Clip、音符、控制事件、automation、时间线）；不新增 C++ 查询函数。
4. `QueryJson` 补齐 `summary`/`tracks`/`automation`：键名与键序沿用 `daw.project` v2 与现有 `QueryJson` 输出，不再发明新形状；新增 `QueryJsonError` 与 `run`。
5. `session` 不打印提示符（便于 stdin 脚本与测试）；行协议、三种 `status` 第二行字面模板、`help` 固定文本与 `batch` 的 `baseVersion`/`version` 语义见 11.5；错误写 stderr 且不终止会话；EOF/`quit`/`exit` 先停播放再以 0 退出。
6. `session` 拆出可测试入口 `runSession(Editor&, istream&, ostream&, ostream&, AudioDeviceFactory)`；`active` 用会话层标记（持有 `PlaybackSession` 且设备已 `start`），不用 `PlaybackSession::playing()`；`loop` 的 tick 上限在会话层校验（不依赖 `setLoop` 的夹取）。
7. gateway（网关）只在 ADR 0004 与路线图定义边界：后续模块，负责外部请求接入、权限/确认/审计；本版本不建 `gateway/` 目录、不写代码。


---

## 12. v0.6.0：MIDI 语义补全数据模型（2026-12-26 冻结）

本节描述 v0.6.0「MIDI 语义补全」在 `engine` 内新增的控制事件展开与通道状态模型。第 8 节 `Project`/`ControlEvent` 与第 9 节 `RenderSnapshot`/`Renderer` 是输入与渲染核心；本节**不新增公开数据结构**（`RenderEventKind`、`RenderEvent` 的 `controller`/`value` 字段都已在 9.2 预留），只定义它们被使用的方式与 `Renderer` 内部的每通道状态。

### 12.0 对第 9 节冻结条款的修订（v0.6.0 起生效）

本节对第 9 节（v0.3.0 冻结）的下列文字做修订，原文在同一文件中已同步改写；未列出的 9.x 条款不变：

| 位置 | v0.3.0 原文 | v0.6.0 起 |
|---|---|---|
| 9.2 `RenderSnapshot.endTick` | “所有进入 `events` 的事件（**控制事件不产生事件**）的最大绝对 tick” | 所有进入 `events` 的事件（含 12.1 展开的控制事件）的最大绝对 tick |
| 9.2 `RenderEvent.controller` / `value` | “v0.3 预留，恒 0” | `ControlChange` 事件：`controller` = CC 编号（7/11/64），`value` = CC 值（0..127）；`PitchBend` 事件：`controller` = 0、`value` = 弯音值（0..16383）；音符事件恒 0 |
| 9.2 `RenderEventKind` 表 `v0.3` 列 | `ControlChange`/`PitchBend`“不产生” | v0.6 起产生（仅 12.1 列出的四类事件） |
| 9.3 `ScheduledEvent` 字段表 | `trackIndex、pitch、velocity、noteInstance、kind、channel 同 RenderEvent` | 增加 `controller`、`value`（同 `RenderEvent` 的对应字段；音符事件为 0） |
| 9.5「控制事件」段 | “v0.3.0 忽略，不进入 `events`” | 见 12.1：只展开 CC7/CC11/CC64 与 Pitch Bend；其余控制事件仍不进入 `events` |
| 9.5「总帧数」段 | “对每条轨道取该轨最后一个 `NoteOff` 的 sample + 该轨的 `releaseSamples`” | 见 12.4（无 CC64 的工程结果与原文相同） |
| 9.5「排序」段 | `tick` → `kind` → `noteInstance` | 不变；补充“`buildRenderSnapshot` 的排序为稳定排序，同 tick 同 kind 保持插入顺序”（12.1） |
| 9.7 设计点 1、2 | 控制事件不产生；总帧数 = 最后 NoteOff + release | 由 12.1/12.4 取代（9.7 原文已注明） |

### 12.1 控制事件展开规则（`buildRenderSnapshot`）

| 控制事件 | 是否进入 `events` | `RenderEventKind` | `controller` | `value` |
|---|---|---|---|---|
| `control_change`，`number == 7` | 是 | `ControlChange` | `7` | `value`（0..127） |
| `control_change`，`number == 11` | 是 | `ControlChange` | `11` | `value`（0..127） |
| `control_change`，`number == 64` | 是 | `ControlChange` | `64` | `value`（0..127） |
| `pitch_bend` | 是 | `PitchBend` | `0` | `value`（0..16383） |
| 其他 `control_change` 编号 | 否 | — | — | — |
| `program_change`、`poly_pressure`、`channel_pressure` | 否 | — | — | — |

- 只遍历 `control_change` 且 `number ∈ {7, 11, 64}` 与 `pitch_bend` 的事件；其他控制事件不展开、也不校验（保持 v0.3.0 行为）。
- 校验（在窗口判断之前，与 `core::validateProject` 的控制事件规则一致，非法抛 `std::invalid_argument`，消息 `render snapshot: control event ...`）：
  - `ControlEvent.tick < 0` 或 `clip.startTick + ControlEvent.tick` 超过 `core::kMaxTick`（`0x0FFFFFFF`）→ 抛错；
  - `ControlEvent.channel` 不在 0..15 → 抛错；
  - CC：`value` 不在 0..127 → 抛错（`number` 已由上面的集合限定）；
  - `pitch_bend`：`value` 不在 0..16383 → 抛错。
- 绝对 tick = `Clip.startTick + ControlEvent.tick`；只有绝对 tick 在播放窗口 `[Clip.startTick, Clip.startTick + Clip.lengthTicks)` 内才展开（`absoluteTick >= windowEnd` 跳过；`absoluteTick < windowStart` 不可能因为 `tick >= 0`）。
- 展开的 `RenderEvent`：`tick` = 绝对 tick；`kind` 如上表；`trackIndex` = 所属轨道下标；`channel` = `ControlEvent.channel`；`pitch`/`velocity`/`noteInstance` 为 0；`controller`/`value` 如上表。
- 排序：`tick` 升序 → `kind` 数值升序（`ControlChange` 0 → `PitchBend` 1 → `NoteOff` 2 → `NoteOn` 3）→ `noteInstance` 升序。**`buildRenderSnapshot` 的事件排序从 `std::sort` 改为 `std::stable_sort`**（同 tick、同 kind、同 `noteInstance` 的元素保持插入顺序）：控制事件的 `noteInstance` 都是 0，因此同 tick 同 kind 的多条控制事件保持插入顺序，等于该 clip 的 `controlEvents` 规范顺序（8.2：`tick` → 类型顺序 → `channel` → `number` → `value` → `program`）遍历顺序；音符的 `noteInstance` 唯一，稳定排序不改变其原有排序结果。
- `endTick` = 所有进入 `events` 的事件（含展开的控制事件）的最大绝对 tick；`events` 为空时为 0。
- **`endTick` 扩大的副作用（需在验收与测试中体现）**：`endTick` 的唯一消费点是 `ClickTrack::prepare`（10.5：拍点范围与数量上限 `kMaxClicks`）；实时播放的循环终点由用户 `loopEndTick` 经 `frameForTick` 得到并只按 `totalFrames` 截断（10.4），`totalFrames` 由 12.4 的 NoteOff/释放规则决定（9.2 也写明 `endTick` 仅参考、不决定总时长）。因此 `endTick` 扩大只影响 `ClickTrack` 的拍点范围与数量（可能因拍点数超过 `kMaxClicks` 使 `ClickTrack::prepare` 抛错），不影响 `totalFrames` 与循环终点。含控制事件的工程在 v0.6.0 的 `endTick` 可能大于 v0.5.0（v0.5.0 不展开控制事件）→ 节拍器拍点可能变多（预期语义变化）；不含控制事件的工程 `endTick` 不变、输出与 v0.5.0 逐字节一致；含控制事件的工程按新语义输出。

### 12.2 `Renderer` 的每通道状态（内部）

常量 `kMidiChannelCount = 16`（同 9.3，不重复定义）。`Renderer` 内部按通道下标 0..15 维护：

| 状态 | 中文说明 | 初值 | 受哪个事件影响 |
|---|---|---|---|
| `pedalDown[ch]` | 延音踏板是否按下（`value >= 64`） | `false` | CC64 |
| `bendRatio[ch]` | 弯音比率（频率乘数，中心 1.0） | `1.0` | Pitch Bend |
| `volume[ch]` | CC7 的 `value / 127.0`（浮点除法） | `1.0` | CC7 |
| `expression[ch]` | CC11 的 `value / 127.0`（浮点除法） | `1.0` | CC11 |
| `channelGainTarget[ch]` | `volume[ch] × expression[ch]` | `1.0` | CC7/CC11 |
| `channelGain[ch]` | 平滑后的通道增益（实际混音用的值） | `1.0` | 逐采样点平滑 |

- 数值一律用 `double`：`static_cast<double>(value) / 127.0`（不要写成整数除法）；`gainSmoothing = 1.0 − std::exp(−1.0 / (0.005 × static_cast<double>(sampleRate)))`。
- `sustained` 是 `Voice` 的一个布尔字段（`active && !releasing` 时被 NoteOff 标记）：表示该 voice 的 NoteOff 已到但被踏板延住。
- 通道状态**跨轨道共享**：同一通道上的所有轨道（含 muted 轨道产生的控制事件）都改同一个通道状态；`muted` 轨道的控制事件仍影响同通道的 audible 轨道。
- `prepare` 重置：`pedalDown = false`、`bendRatio = 1.0`、`volume = expression = channelGainTarget = channelGain = 1.0`、所有 voice 清除（含 `sustained`）。
- `Renderer::Impl::ScheduledEvent` 新增 `controller`（int，默认 0）与 `value`（int，默认 0）字段（9.3）；`prepare` 把 `NoteOn`/`NoteOff`/`ControlChange`/`PitchBend` 都放进 `scheduled_`，对每个事件校验：`trackIndex < snapshot_.tracks.size()`、`channel` 0..15、`kind == ControlChange` 时 `controller ∈ {7, 11, 64}` 且 `value` 0..127、`kind == PitchBend` 时 `value` 0..16383；非法抛 `std::invalid_argument`（防御手工构造的 `RenderSnapshot`；与现有 `RenderConfig` 校验同风格）。`scheduled_` 的 `stable_sort` 只以 `sample` 为键（同 sample 保持快照 `events` 的 `tick`→`kind`→`noteInstance` 顺序，即 12.1 的顺序）。防御边界：手工构造的 `RenderSnapshot` 若 `events` 未按 12.1 顺序排序，`prepare` 不做重排（`stable_sort` 只按 `sample`）；`prepare` 只校验字段范围（见前句）。`buildRenderSnapshot` 的输出总是已按 12.1 排序。

### 12.3 事件处理（`renderBlock` 逐采样点）

每个采样点处理 `sample == s` 的事件，顺序为 `scheduled_` 顺序（= 快照 `events` 顺序：`tick` 升序；同 `tick` 按 `kind` 数值升序 `ControlChange` → `PitchBend` → `NoteOff` → `NoteOn`；同 `tick` 同 `kind` 按 `noteInstance` 与插入顺序）。**注意**：不同 `tick` 的事件可能因 `framesForTick` 取整而落在同一 `sample`，此时按 `tick` 先后处理，不按 `kind` 重排。

- `ControlChange`：
  - `controller == 7`：`volume[ch] = value / 127.0`；`channelGainTarget[ch] = volume[ch] × expression[ch]`。
  - `controller == 11`：`expression[ch] = value / 127.0`；`channelGainTarget[ch] = volume[ch] × expression[ch]`。
  - `controller == 64`：`down = (value >= 64)`；若 `!down && pedalDown[ch]` → 释放该通道所有 `active && !releasing && sustained` 的 voice（`releaseStart = envelopeForAge(voice)`、`releaseAge = 0`、`releasing = true`、`sustained = false`）；随后 `pedalDown[ch] = down`（`down == true` 只置状态）。
  - 同一 sample 的多条 `ControlChange` 按 `scheduled_` 顺序**逐条处理**（不合并）。
- `PitchBend`：`bendRatio[ch] = std::exp2(((static_cast<double>(value) − 8192.0) / 8192.0) × 2.0 / 12.0)`（`value` 0..16383，中心 8192 → 1.0，范围约 ±2 半音；上端 16383 不是恰好 `2^(2/12)`，见 12.8 设计点 5）。
- `NoteOff`：找到匹配 `noteInstance`、`active && !releasing` 的 voice；若 `pedalDown[voice.channel]` 为真 → `voice.sustained = true`（不进入释放）；否则进入释放（`releaseStart = envelopeForAge(voice)`、`releaseAge = 0`、`releasing = true`、`sustained = false`；`releaseSamples == 0` 立即 `active = false`）。
- `NoteOn`：与 9.5 相同；新 voice 的 `sustained = false`、`phaseIncrement` 仍按音高算（不含弯音比率）。
- 每采样点（事件处理之后、计算 voice 输出之前）：对全部 16 个通道 `channelGain[ch] += gainSmoothing × (channelGainTarget[ch] − channelGain[ch])`。因此事件所在 sample 的平滑步使用新目标。
- 混音：`voiceSample × trackLeft × channelGain[voice.channel]`（右声道同；`channelGain` 为 `double`）；`audible == false` 轨道贡献 0；求和顺序不变（voice 池下标升序、轨道 `trackIndex` 升序）。
- 相位：每采样点 `phase += phaseIncrement × bendRatio[voice.channel]`（所有 voice 每采样点乘其通道的 `bendRatio`；`bendRatio == 1.0` 时与 9.5 的 `phase += phaseIncrement` 逐位一致，`x × 1.0` 对有限浮点数精确）。
- **兜底：踏板一直未抬起**。分两遍（都在 `prepare`，控制线程）：
  1. **扫描遍**：对尚未加入合成事件的 `scheduled_`，按与 12.4 相同的初值（每通道 `pedalDown[ch] = false`、每轨每通道 `held[t][ch] = false`）和逐事件规则（按 `scheduled_` 顺序：同 sample 保持快照 `events` 顺序，即 `tick` 升序、同 tick 按 `kind` 数值顺序）遍历一遍；结束时对每个满足「`pedalDown[ch]` 仍为 true 且存在某轨道 `t` 使 `held[t][ch]` 为 true」的通道 `ch`，向 `scheduled_` 追加一条**合成** `ControlChange(controller 64, value 0, channel ch, trackIndex 0, sample = projectEndSample)`（`projectEndSample` = 所有 `NoteOff` 的 sample 最大值；无 `NoteOff` 时为 0；此时没有 `held`，不会追加任何合成事件），然后对 `scheduled_` 重新 `stable_sort`（同 12.2，以 `sample` 为唯一键）。
  2. **正式遍历**：12.4 在含合成事件的 `scheduled_` 上遍历一遍计算 `hasRelease`/`lastRelease`/`totalFrames`。
  合成事件只存在于 `scheduled_`，**不进入 `snapshot.events`**（不改快照）；`renderBlock` 走正常的「CC64 抬起 → 释放 sustained voice」路径，`locate` 的点表（12.5）也包含它。因此「踏板未抬起」的渲染结果 = 「在 `projectEndSample` 视为抬起」的结果（从该 sample 起按 `releaseSamples` 释放）。

### 12.4 延音与总帧数

`prepare`（控制线程）在 `scheduled_` 构建完成（含 12.3 的兜底合成事件）后按 `scheduled_` 顺序（即 `sample` 升序；同 `sample` 保持快照 `events` 顺序 = `tick` 升序，同 `tick` 按 `kind` 数值顺序、同 `tick` 同 `kind` 按插入顺序）遍历一遍，计算：

1. 每轨布尔量 `hasRelease[t]`（初值 false）与 `lastRelease[t]`（初值 0）；每通道 `pedalDown[ch]`（初值 false）；每轨每通道 `held[t][ch]`（初值 false）。
2. 对每个事件（`event.sample` 记作 `s`）：
   - `ControlChange` 且 `controller == 64`：`down = value >= 64`；若 `!down && pedalDown[ch]`：对所有轨道 `t`，若 `held[t][ch]` → `lastRelease[t] = max(lastRelease[t], s)`、`hasRelease[t] = true`、`held[t][ch] = false`；随后 `pedalDown[ch] = down`。
   - `NoteOff`（轨道 `t`、通道 `ch`）：若 `pedalDown[ch]` → `held[t][ch] = true`（保守上界：即使该 `noteInstance` 没有匹配到 voice 也置 true）；否则 `lastRelease[t] = max(lastRelease[t], s)`、`hasRelease[t] = true`。
   - 其他事件忽略。
3. `totalFrames = 0`；对每条轨道 `t`：若 `hasRelease[t]` 为 true，`totalFrames = max(totalFrames, lastRelease[t] + trackParams[t].releaseSamples)`。没有任何 `NoteOff` 且没有 `held` 的工程 → `totalFrames = 0`（不变）。
4. 由 12.3 的兜底合成事件保证：踏板未抬起时 `held[t][ch]` 会在 `projectEndSample` 的合成 CC64=0 处被结算，`hasRelease[t]` 置 true，`lastRelease[t] >= projectEndSample`。因此本步不需要再单独做兜底。

注：无 CC64 的工程中，`lastRelease[t]` 就是该轨最后一个 `NoteOff` 的 sample，`hasRelease[t]` 等价于“该轨有 NoteOff”，结果与 9.5 原文（v0.3.0）一致；`hasRelease[t]` 是显式布尔量（不用 `lastRelease[t] == 0` 做哨兵，避免“NoteOff 恰在 sample 0”时被误判为没有释放）。

### 12.5 `locate(frame)` 状态恢复

`locate(frame)`（音频线程，不分配、不抛；`position = min(frame, totalFrames)`，同 10.3）在清除 voice 池与复位 automation 游标之外，对每个通道 `ch`（0..15）用**严格小于 `position`** 的控制事件点恢复（与 10.3 的事件游标口径一致：事件游标 `lower_bound` 到第一个 `sample >= position` 的事件，`sample == position` 的事件在下一次 `renderBlock` 处理，所以恢复的状态是 `position` 之前已发生的事件的结果）：

- `pedalDown[ch]`：定位点之前（`sample < position`）最后一个 CC64 事件的 `value >= 64`；无则为 false。
- `bendRatio[ch]`：定位点之前最后一个 Pitch Bend 事件的比率；无则为 1.0。
- `volume[ch]`/`expression[ch]`：定位点之前最后一个 CC7/CC11 事件的 `value / 127.0`；无则为 1.0；`channelGainTarget[ch] = volume × expression`；`channelGain[ch] = channelGainTarget[ch]`（不做平滑历史重建，见 12.8 设计点 3）。

点表在 `prepare` 中构建（`std::array<std::vector<...>, kMidiChannelCount>`，定长 16；无事件的通道为空）：
- `PedalPoint{sample, down}`：遍历 `scheduled_`（含兜底合成事件）中的 CC64 事件；同 `sample` 多条按 `scheduled_` 顺序覆盖（保留最后一条的 `down`）。
- `BendPoint{sample, ratio}`：遍历 `PitchBend` 事件；同 `sample` 多条保留最后一条的 `ratio`。
- `GainPoint{sample, volume, expression}`：遍历 CC7/CC11 事件；同 `sample` 的 CC7/CC11 合并成一条 `GainPoint`，各自保留该 sample 最后一条的值（CC7 与 CC11 互不覆盖；同 sample 只有 CC7 时 `expression` 沿用此前值，反之亦然）。
- `locate` 的点表查找：先按 10.3 把 `frame` 截到 `totalFrames`（`position = min(frame, totalFrames)`）；对每通道点表做 `it = std::lower_bound(points.begin(), points.end(), position, 按 sample 比较)`：若 `points` 为空或 `it == points.begin()`（含第一个点的 `sample == position`，也含落点在第一个点之前）→ 取初值（`pedalDown=false`、`bendRatio=1.0`、`volume=expression=1.0`）；否则取 `std::prev(it)`（严格小于 `position` 的最后一个点）。即恢复的永远是 `sample < position` 的最后状态，`sample == position` 的事件留给下一次 `renderBlock` 处理。
- 点表只用于 `locate` 恢复；`renderBlock` 仍按 12.3 逐条处理 `scheduled_` 里的全部事件。
- `locate(f)` 之后下一次 `renderBlock` 对 `sample >= f` 使用恢复后的 `channelGain`，不再额外“立即平滑”；对 `sample == f` 的事件照常处理。
- **已知差异**：CC7/CC11 的平滑过渡期间，`locate(f)` 之后的重放与“从 0 离线渲染到 f 再继续”不是逐样本相同（后者在 f 处 `channelGain` 处于平滑途中，`locate` 直接置为目标值）。这是有意的选择（12.8 设计点 3）：代价是平滑窗口内的定位不连续，收益是定位后的状态由目标值确定、不需要为每通道保存平滑轨迹。
- 快照切换复用同一 `locate`（`PlaybackSession` 第 1 步对新程序 `locate(positionFrames)`）。

### 12.6 通道、轨道与顺序约定

- 通道状态与轨道无关：`Track.channel` 只用于命令层给新音符默认通道（`add_notes` 省略 channel 时取它）；音符已带 `Note.channel`，控制事件已带 `ControlEvent.channel`；渲染按事件自身的 `channel`。
- 轨道静态 `gain`/`pan`、automation、`audible` 与通道增益相乘（顺序：voice → 轨道 gain/pan → 通道增益），`audible == false` 时轨道贡献 0，但该轨道的控制事件仍改通道状态。
- 同一 sample 内事件顺序：按 `scheduled_` 顺序（= 快照 `events` 顺序）= `tick` 升序，同 `tick` 按 `kind` 数值顺序 `ControlChange` → `PitchBend` → `NoteOff` → `NoteOn`（12.1 稳定排序保证同 tick 同 kind 保持插入顺序）。因此**同 tick** 的 CC64 抬起先于 NoteOff 处理（NoteOff 时 `pedalDown` 已是 false，不被延音）；若 CC64 与 NoteOff 的 `tick` 不同但被取整到同一 sample，则按 `tick` 先后处理（CC64 的 tick 较晚时 NoteOff 先处理并被此时按下的踏板延音）。
- 确定性：所有通道状态按 0..15 下标固定顺序更新；`renderBlock` 内无分配/加锁/IO/异常。

### 12.7 例子

工程：120 BPM、PPQ 960、48000 采样率（1 tick = 25 sample），轨道 `t1`（default preset，`releaseSamples = 2400`），clip `c2` `startTick 0`、`lengthTicks 1920`（48000 sample），音符 `n3` pitch 60、channel 0、startTick 0、durationTicks 480（NoteOn@0、NoteOff@12000），控制事件：CC64=127 @ tick 240（sample 6000）、CC7=64 @ tick 480（sample 12000）、CC64=0 @ tick 720（sample 18000）。

- 快照 `events`（按 `tick` → `kind` → `noteInstance`，稳定排序）：`NoteOn@0`（`NoteOn`=3）、`ControlChange(64,127,ch0)@240`、`ControlChange(7,64,ch0)@480`、`NoteOff@480`（同 tick 480：`ControlChange`(0) 先于 `NoteOff`(2)）、`ControlChange(64,0,ch0)@720`；`endTick 720`。
- 渲染：0..6000 踏板未按下；NoteOff@12000 时 `pedalDown[0] == true` → voice 被延音，不释放；18000 处 CC64=0 → 该 voice 释放 2400 样本至 20400 结束。`hasRelease[0] = true`、`lastRelease[0] = 18000` → `totalFrames = 18000 + 2400 = 20400`。
- CC7=64 @12000 → `channelGainTarget[0] = 64/127 ≈ 0.50394`，从 12000 起每采样点 `channelGain[0] += gainSmoothing × (target − channelGain[0])`。
- `locate(15000)`：`pedalDown[0]` = 按下（6000 处的 CC64=127 是 15000 之前最后一个），`bendRatio[0] = 1.0`，`channelGain[0] = channelGainTarget[0] = 64/127`（12000 处的 CC7=64 是之前最后一个）。

### 12.8 已确认的设计点（2026-12-26 冻结）

1. 只有 CC7、CC11、CC64、Pitch Bend 进入快照并消费；其他控制事件（其他 CC、Program Change、Poly Pressure、Channel Pressure）保持「存储但不进事件」。
2. 通道状态跨轨道共享（同通道所有轨道）；muted 轨道的控制事件仍影响同通道的 audible 轨道。
3. 通道增益 = `(CC7 / 127.0) × (CC11 / 127.0)`，5ms 一阶平滑（`gainSmoothing = 1 − exp(−1 / (0.005 × sampleRate))`，每采样点 `channelGain += gainSmoothing × (target − channelGain)`）；`locate(f)` 直接把 `channelGain` 设为 `channelGainTarget`（不重建平滑历史；平滑过渡期间 `locate` 后与离线切片不逐样本一致，这是有意的）。
4. 踏板阈值 `>= 64` 为按下；不做半踏板；踏板未抬起时由 `prepare` 在 `scheduled_` 末尾追加合成 `ControlChange(64, 0)`（`sample = projectEndSample`，不入快照）兜底，渲染与总帧数两条路径一致。
5. Pitch Bend 固定 ±2 半音，公式 `ratio = 2^(((value − 8192) / 8192) × 2 / 12)`（分母 8192；`value = 16383` 时为 `2^(0.999877…×2/12) ≈ 1.1224462`，不是恰好 `2^(2/12)`；中心 8192 → 1.0）；相位逐采样点乘 `bendRatio`。
6. 同 tick 事件顺序 `ControlChange` → `PitchBend` → `NoteOff` → `NoteOn`（沿用 9.2 枚举数值顺序）；两处稳定排序：① `buildRenderSnapshot` 的 `events` 稳定排序（同 tick 同 kind 保持插入顺序）；② `prepare` 的 `scheduled_` 稳定排序只以 `sample` 为键（同 sample 保持快照 `events` 顺序 = `tick` 升序、同 tick 按 kind），因此不同 `tick` 折叠到同一 sample 时按 `tick` 先后处理。
7. 总帧数按 12.4 的 `hasRelease[t]`/`lastRelease[t]` 规则（显式布尔量，不用 0 哨兵）；无 CC64 时与 v0.3.0 一致。
8. `endTick` 扩大（含控制事件）只影响 `ClickTrack` 的拍点范围与数量（可能因拍点数超过 `kMaxClicks` 使 `ClickTrack::prepare` 抛错），不影响 `totalFrames` 与循环终点；不含控制事件的工程输出与 v0.5.0 逐字节一致，含控制事件的工程按新语义输出（预期语义变化）。
9. 不改 `Project`/`ControlEvent` 模型、工程 JSON v2、命令 JSON、命令集、CLI、合成器参数（`SynthPreset` 字段不变）；`ScheduledEvent`（`Renderer` 内部）新增 `controller`/`value` 字段；`Renderer::prepare` 校验进入 `scheduled_` 的所有事件（`trackIndex`、`channel`、`controller`、`value`）。


---

## 13. v0.7.0：编辑增强数据模型（2026-12-27 冻结）

本节描述 v0.7.0「编辑增强」对权威文档模型的增量改动：新增 marker、`Project.markers`、`daw.project` schema v3（含 v2→v3 迁移），以及三个编辑命令（`quantize_notes`、`split_clip`、`merge_clips`）与 `Editor::setUndoLimit` 的语义。第 8 节的 `Project`/`Track`/`Clip`/`Note`/`ControlEvent` 与第 9–12 节的引擎模型是输入与渲染核心；第 11 节的查询/命令入口模型按本节增量扩展（`CommandResult` 加 `affectedMarkers`、`daw.query` 加 `list_markers`，见 13.1 与 `docs/requirements.md` v0.7.0 FR-2）。**本节不修改引擎任何模型**（markers 不进 `RenderSnapshot`，不影响渲染与总帧数）。

### 13.0 对第 8 节冻结条款的修订（v0.7.0 起生效）

| 位置 | v0.2.0 原文 | v0.7.0 起 |
|---|---|---|
| 8.1 `Project` 结构图 / 8.3 字段表（`Project` 块） | 无 `markers` | 增加 `markers`（`Marker` 数组，默认空；见 13.1） |
| 8.4 JSON v2 | `version` 为 2；顶层字段到 `keySignatures` 后是 `tracks` | `daw.project` `version` 为 3；顶层字段顺序 `format`、`version`、`ppq`、`nextId`、`tempoMap`、`timeSignatures`、`keySignatures`、`markers`、`tracks`；v2 文档仍可读并迁移（13.3） |
| 8.4 ID 前缀 | `t`/`c`/`n`/`e`/`a` | 增加 `m`（`Marker`） |
| 8.5 迁移 | 只写 v2；`version` 不是 1 或 2 报错 | 读 v1 迁移为 v3、读 v2 迁移为 v3；只写 v3；`version` 不是 1、2、3 报错 |
| 2.9 / 8.2 规范顺序 | 无 markers | 增加 `markers`：按 `tick` 升序，同 `tick` 按 `id` 字符串字典序升序（同 `clips` 的规则，`m10` 在 `m9` 之前） |

原文在第 8 节与 `docs/requirements.md` v0.2.0 节保持不动（作为 v0.2.0 发布时的历史描述）；本节是 v0.7.0 起生效的增量定义，冲突处以本节为准。

### 13.1 `Marker` 与 `Project.markers`

`Marker`（`core/include/daw/core/document.hpp`）：

| 字段（英文） | 中文说明 | 类型 | 默认值 | 约束 |
|---|---|---|---|---|
| `id` | 标记 ID，格式 `m` + 序号 | string | 必填 | `m` 前缀 + 正整数、无前导零、全工程序号唯一、不复用；由 `Project.nextId` 分配 |
| `tick` | 绝对工程 tick | int64 | `0` | 0..`kMaxTick`（`0x0FFFFFFF`） |
| `name` | 标记名称 | string | 必填 | 非空字符串 |

- `Project` 增加 `std::vector<Marker> markers`，放在 `keySignatures` 之后、`tracks` 之前（与 JSON 字段顺序一致）；默认空。
- `IdKind` 增加 `Marker = 'm'`；`parseId`/`formatId`/`allocateId` 对 `m` 与其它类型使用同一套规则（`parseId("m5", IdKind::Marker)` 合法，`parseId("m5", IdKind::Note)` 非法）。
- 规范顺序：`markerLess(left, right)` = `tick` 升序 → `id` 字典序升序；`sortMarkers` 用 `std::stable_sort`；`sortProject` 同时调用 `sortMarkers`。同一 `tick` 允许多个 marker；同一 `tick` 的 marker 不合并。
- 校验（`validateProject`，路径 `/markers/<i>/...`）：`id` 为空字符串报 `ID must not be empty`、非空但不是合法 `m` ID 报 `invalid ID '<id>'`、序号全局唯一（`duplicate ID sequence in '<id>'`）并计入 `nextId` 上限检查（`maxSequence_` 与其它对象共享，两种 `nextId` 检查——`nextId must not exceed the maximum ID sequence (N)` 与 `nextId must be greater than the largest assigned ID sequence (N)`——都按原样生效）；`tick` 越界（`marker tick out of range`）；`name` 为空（`marker name must not be empty`）；数组未按 `markerLess` 排序（`markers must be sorted by tick then id`，路径 `/markers/<i>`）。
- 命令与查询：`add_marker`/`remove_marker`/`set_marker`（`docs/requirements.md` v0.7.0 FR-2）；`core::query::listMarkers`；`QueryJson::markers`；`daw.query` op `list_markers`；命令 JSON 37 个 op、查询文件 9 个 op。
- marker 不进入 `RenderSnapshot`、不影响 `endTick`/总帧数/`TotalFrames`/播放/节拍器；SMF 导出不写 marker meta（13.6）。

### 13.2 `daw.project` v3

在 v2（8.4 节）基础上只增加顶层 `markers` 数组，`version` 从 2 升为 3：

- 顶层字段顺序固定：`format`、`version`、`ppq`、`nextId`、`tempoMap`、`timeSignatures`、`keySignatures`、`markers`、`tracks`。
- `markers` 为数组；元素对象键序固定：`id`、`tick`、`name`，单行写法：
  ```json
  { "id": "m5", "tick": 0, "name": "Intro" }
  ```
  空数组与 `keySignatures` 空数组同样写作 `"markers": [\n  ],`（紧跟在前一个字段的逗号后，换行缩进两格）。
- 解析：`markers` 可省略（等价于空数组；与 `docs/data-models.md` 8.4 节 v2 的 `keySignatures` 规则相同：可省略或为空数组，存在时必须是数组）；存在时必须是数组、元素必须是对象；`id` 必须是字符串、`tick` 必须是整数 tick（0..`kMaxTick`，非整数或越界报 `markers[i].tick must be an integer tick`/`markers[i].tick is out of range`）、`name` 必须是字符串；未知字段忽略。解析后 `validateProject` 校验 ID/名称/规范顺序。
- 写出：`ProjectJson::kVersion = 3`；总是写 `markers`（空时写空数组）；`validateProject` 通过后才写。
- 加载器分支：`version == 1` → 按 8.5 迁移为 v2 再补空 `markers`（得到 v3 工程）；`version == 2` → 按 8.4 的 v2 规则严格解析（`nextId` 必填、`keySignatures` 可省略、未知字段忽略、`markers` 若存在也被忽略——但 v2 不应有 markers；实现上按 v2 规则解析，不把 `markers` 作为必填，解析后 `markers` 为空）再得到 v3 工程；`version == 3` → 按本节解析；其他整数 → `unsupported version N`。
  - v2 文档中的 `markers` 字段按 8.4 的未知字段规则丢弃（不迁移进 v3 的 `markers`；v2 没有 markers 的定义）。v3 加载器对缺失 `markers` 按空数组处理（与 v2 的 `keySignatures` 对称），写出时总是写 `markers` 数组。
- `LoadResult`：`int sourceVersion`（读入文档的 `version`：1、2 或 3；未迁移时为当前版本 3）。原 `migratedFromV1` 布尔字段删除（不保留别名；调用方按 `sourceVersion < ProjectJson::kVersion` 判断迁移）。默认值注意：`LoadResult` 定义在 `ProjectJson` 之前，可在命名空间作用域加 `inline constexpr int kProjectVersion = 3` 并让 `ProjectJson::kVersion = kProjectVersion`，`sourceVersion` 默认取该常量（或把 `ProjectJson` 声明前置）。
- CLI：`loadProject` 在 `sourceVersion < ProjectJson::kVersion` 时输出 `note: migrated project from version <sourceVersion> to version 3`（如 `note: migrated project from version 2 to version 3`）；不迁移不输出。

### 13.3 迁移 v2 → v3 与 v1 → v3

- v2 → v3：按 8.4 节校验 v2 文档（与 v0.6.0 的 v2 解析等价），得到 `Project`，`markers` 留空，按 13.1 的规则重新 `validateProject`（必然通过）；`sourceVersion = 2`。
- v1 → v3：先按 8.5 节 v1 → v2 迁移（生成 clip、分配 ID、补默认字段），`markers` 留空；`sourceVersion = 1`。
- 只写 v3；`version` 不是 1、2、3 报错（如 `unsupported version 4`）。
- 迁移不分配 marker ID，不改变 `nextId` 与已有 ID 顺序。
- CLI 迁移提示：v1 输入 `note: migrated project from version 1 to version 3`；v2 输入 `note: migrated project from version 2 to version 3`；提示在读取工程后、任何命令输出之前写到 stderr（与 v0.5 `query` 的规则一致）。

### 13.4 量化命令 `quantize_notes` 的语义

- 命令：`quantize_notes { clipId, gridTicks, noteIds? }`（命令 JSON 同名字段）。
- 校验顺序：`clipId` 存在（`clip '<id>' does not exist`）→ `gridTicks ∈ 1..kMaxTick`（`gridTicks out of range 1..0x0FFFFFFF`）→ `noteIds`（省略 = 全部音符；给出时每个 ID 属于 clip，重复计一次、未知报 `note '<id>' does not belong to clip '<clipId>'`）→ 对每个选中音符计算并校验 `fitsInClip`（`fitsInClip(clip.startTick, newRel, note.durationTicks)` 不通过报 `note '<id>' would fall outside clip tick range after quantize`）→ 统一写入。
- 取整公式（整数运算，无浮点）：`abs = clip.startTick + note.startTick`；`r = abs % gridTicks`；`snappedAbs = (2 * r >= gridTicks) ? (abs - r + gridTicks) : (abs - r)`；`newRel = snappedAbs - clip.startTick`。半格（`2 * r == gridTicks`，仅偶数 `gridTicks` 出现）向较大的倍数进位。
- 只改 `Note.startTick`；其它字段不变；不检查 clip 播放窗口（窗口外音符保留，与 `move_notes` 一致）；不分配 ID；`affectedNotes += 选中音符数`（含 tick 未变的音符）；成功后 `sortNotes`。
- 范围保证：`abs ≤ kMaxTick`、`gridTicks ≤ kMaxTick`，所以 `2 * r < 2^29`、`abs - r + gridTicks ≤ 2 * kMaxTick`，`int64` 内不溢出，实现不需要饱和检查。

### 13.5 切分与合并命令的语义

`split_clip { clipId, tick }`：

- 校验：`clipId` 存在 → `tick ∈ 0..kMaxTick`（`tick out of range 0..0x0FFFFFFF`）→ `clip.startTick < tick < clip.startTick + clip.lengthTicks`（`split tick must be strictly inside clip '<id>'`）。
- 结果：原 clip 保留 ID、`startTick` 不变、`lengthTicks = tick − clip.startTick`；同轨道新增 clip（新 `c` ID）、`startTick = tick`、`lengthTicks = 原结束 tick − tick`。
- 音符按绝对区间归属（`absStart = clip.startTick + note.startTick`、`absEnd = absStart + durationTicks`）：
  - `absEnd <= tick`：留左 clip，ID/相对 tick/时长不变；
  - `absStart < tick < absEnd`：左 clip 原音符保留 ID、`durationTicks = tick − absStart`；右 clip 新建音符（新 `n` ID），`pitch`/`velocity`/`channel` 同原音符、`startTick = 0`、`durationTicks = absEnd − tick`；
  - `absStart >= tick`：移入右 clip，ID 不变，`startTick = absStart − tick`，`durationTicks` 不变。
  - 零时长音符（`durationTicks == 0`）按 `absStart` 归属（`absStart < tick` 留左，`>= tick` 进右），不拆。
- 控制事件：`abs = clip.startTick + event.tick`；`abs < tick` 留左（相对 tick 不变）；`abs >= tick` 移入右（`tick = abs − tick`）；ID 不变。
- 新 ID 顺序：先新 clip 的 `c` ID，再按切分前原 clip `notes` 的规范顺序（`noteLess`）为每个跨切点音符分配右半的新 `n` ID；`createdIds` 按此顺序。切分前先把 `clip.notes` 排成规范顺序再遍历（保证新 ID 的分配顺序与输入数组无关）。
- 计数：`affectedClips += 2`；`affectedNotes +=`（留在左 clip 被截短的跨切点音符数）`+`（右 clip 最终音符数，含移入与新建右半）；跨切点音符计 2 次（左半截短 + 右半新建各算一次），移入右 clip 的音符计 1 次；`affectedControlEvents +=` 移入右 clip 的控制事件数。两半各自 `sortNotes`/`sortControlEvents`；`sortClips`。空的一半合法；`clip.lengthTicks == 0` 时不存在合法切点，任何 `tick` 都报 `split tick must be strictly inside clip '<id>'`。

`merge_clips { firstClipId, secondClipId }`：

- 校验：两个 ID 都存在（`clip '<id>' does not exist`）且不同（`clip '<id>' cannot be merged with itself`）；同轨道（`clip '<second>' is not on the same track as '<first>'`）；`first.startTick + first.lengthTicks == second.startTick`（`clip '<second>' must start at the end of clip '<first>'`）。
- 结果：first 保留 ID 与 `startTick`，`lengthTicks = first.lengthTicks + second.lengthTicks`；second 的每个音符移入 first，`startTick += second.startTick − first.startTick`，ID 不变；second 的每个控制事件移入 first，`tick += second.startTick − first.startTick`，ID 不变；删除 second。相邻条件 `first.startTick + first.lengthTicks == second.startTick` 与 `first.lengthTicks >= 0` 保证 `second.startTick − first.startTick >= 0`，右移后的 tick 也在 `0..kMaxTick` 内（由 second 原事件的合法性保证），无需负偏移或溢出保护。
- 计数：`affectedClips += 2`；`affectedNotes +=` second 的音符数；`affectedControlEvents +=` second 的控制事件数；不分配 ID。合并后 `sortNotes`/`sortControlEvents`（first 的 `startTick` 不变，无需 `sortClips`）。
- 对任意合法 clip，`split_clip(c, t)` 后再 `merge_clips(c, newClip)`：不含跨切点音符时恢复原结构与原文本（仅 `nextId` 不回退）；含跨切点音符时原音符保持截短、右半音符以新 ID 留在右位置（两个音符不重新合并）。

### 13.6 不变量与边界

- markers 与 clip 无关：marker 的 `tick` 是绝对 tick，不在 clip 窗口内也合法；marker 不参与 clip 切分/合并/移动/调整大小；切分/合并只动所属轨道的那两个 clip。
- `Project.nextId` 仍单调递增、不随 undo/redo 回退；切分消耗的 clip/note ID 在合并后不回退（合并删除的右 clip 与右半音符 ID 不复用）。
- SMF 导出不写 marker meta；SMF 导入不产生 marker（与 v0.1.0 第 2、3 节一致）。MIDI 往返不变（`midi → Project v3 → JSON v3 → Project v3 → MIDI` 语义一致，markers 为空时）。
- 渲染/实时/MIDI 语义模型（第 9–12 节）与 `RenderSnapshot` 的 `RenderEvent`/`RenderTrack` 等不变；`endTick`/`totalFrames`/`locate`/快照切换不受 markers 影响。
- `Editor::setUndoLimit(limit)`：设 `undoLimit_ = limit`，`undo_.size() > limit` 时从 `undo_.front()` 丢弃直到 `undo_.size() == limit`；`redo_`/`project_`/`version_` 不变；不抛异常。
- 既有 31 个命令与 8 个查询 op 的字段、校验、输出与错误消息不变；`QueryJson::showLine` 与 `get_project_summary` 不加 markers 计数；`session` 行协议与 `help` 文本不变。

### 13.7 例子

工程：`nextId = 7`，无 tracks；`keySignatures` 为空数组；marker `m5`（`tick 0`、`name "Intro"`）与 `m6`（`tick 960`、`name "Verse"`）；`tempoMap`/`timeSignatures` 为默认 120 BPM、4/4。

- `daw.project` v3 文本（顶部与结尾节选）：`"version": 3,`；`"keySignatures": [\n  ],\n  "markers": [\n    { "id": "m5", "tick": 0, "name": "Intro" },\n    { "id": "m6", "tick": 960, "name": "Verse" }\n  ],\n  "tracks": []\n}`。
- `add_marker {tick: 240, name: "A"}`（`nextId = 7`）：分配 `m7`（`nextId` 变 8），`createdIds = ["m7"]`；`markers` 按规范顺序为 `m5@0`、`m7@240`、`m6@960`（`m6` 的 `tick` 未变，只是数组位置移到 `m7` 之后；同 `tick` 多个 marker 时按 ID 字符串字典序，`m10` 在 `m9` 前）。
- `quantize_notes {clipId: "c2", gridTicks: 240}`（`c2` `startTick 0`，音符 `n1@0`、`n2@119`、`n3@120`、`n4@360`）：结果 `n1@0`、`n2@0`、`n3@240`、`n4@480`（半格进位），`affectedNotes = 4`。
- `split_clip {clipId: "c2", tick: 960}`（`c2` `startTick 0`、`lengthTicks 1920`，音符 `n1` 0..240、`n2` 480..960、`n3` 900..1380，控制事件 `e4@120`、`e5@960`）：左 `c2`（`lengthTicks 960`）含 `n1`、`n2`（不变）、`n3`（截短为 900..960，`durationTicks 60`）、`e4`；新 clip `c5`（`startTick 960`、`lengthTicks 960`）含新音符 `n6`（pitch/velocity/channel 同 `n3`、`startTick 0`、`durationTicks 420`）与 `e5`（`tick 0`）；`createdIds = [c5, n6]`，`affectedClips = 2`、`affectedNotes = 2`（右 clip 音符总数 1 + 跨切点 1）、`affectedControlEvents = 1`。
- `merge_clips {firstClipId: "c2", secondClipId: "c5"}`：`c2` `lengthTicks` 还原为 1920，`n6` 移到相对 tick 960..1380（`n3` 仍为 900..960），`e5` 回到相对 tick 960；`c5` 删除；`affectedClips = 2`、`affectedNotes = 1`、`affectedControlEvents = 1`、`createdIds` 为空。

### 13.8 已确认的设计点（2026-12-27 冻结）

1. v0.7.0 只做量化、clip 切分/合并、marker、撤销栈上限四项；clip 循环与轨道分组/总线推迟到阶段 6/7（ADR-0006 决策 1）。
2. `daw.project` 升至 v3，只在 v2 上增加顶层 `markers`；v1/v2 输入自动迁移到 v3；只写 v3；`LoadResult::sourceVersion` 取代 `migratedFromV1`。
3. marker 是工程级单点标记（`id`/`tick`/`name`，`m` 前缀 ID），规范顺序 `tick` → `id` 字典序；不进入引擎，不参与渲染/总帧数/SMF。
4. 量化网格从绝对 tick 0 对齐，半格进位到较大倍数，只改 `Note.startTick`，只校验 `fitsInClip`（不校验 clip 播放窗口），不分配 ID。
5. 切分把跨切点音符拆成左右两个音符（左保留原 ID，右新 ID）；控制事件与音符按绝对 tick 归属；新 ID 顺序固定（新 clip 先，右半音符按原 clip 音符规范顺序）；`merge_clips` 只接受同轨相邻、first 在前的两个 clip。
6. `Editor::setUndoLimit` 裁剪最旧快照、不动 `redo_`/`project_`/`version_`；不提供 CLI/会话入口。
7. 既有 31 个 op、8 个查询 op、`show`/`status`/`help`/`session` 行协议输出形状不变；既有测试只改 schema 版本/迁移提示/`sourceVersion` 相关断言，其余断言不改。
8. 独立黑盒验收套件本版本更新到 v0.7.0（与 v0.3.0 一样，本版本功能需要 CLI 黑盒覆盖）。


---

## 14. v0.8.0：音频能力数据模型（2026-12-28 冻结）

本节描述 v0.8.0「音频能力」对权威文档模型与引擎模型的增量：`Clip` 增加种类与音频字段、工程级 `audioSources` 表、`daw.project` schema v4、`io::WavReader`、MIDI clip 循环在 `RenderSnapshot` 的展开、`Renderer` 的音频 clip 与采样器回放。第 8 节的 `Project`/`Track`/`Clip`/`Note`/`ControlEvent`、第 9–12 节的引擎模型与第 13 节的 marker/v3 模型是输入与渲染核心；第 11 节的查询/命令入口模型按本节增量扩展（`CommandResult.affectedAudioSources`、`daw.query` 加 `list_audio_sources`，见 14.1/14.2 与 `docs/requirements.md` v0.8.0 FR-2）。流式磁盘读取与时间拉伸/变调不在本版本（ADR-0007 决策 1）。

### 14.0 对第 8、9、12、13 节冻结条款的修订（v0.8.0 起生效）

| 位置 | 原冻结原文 | v0.8.0 起 |
|---|---|---|
| 8.1 结构图 / 8.3 字段表（`Clip` 块） | `Clip` 只有 `id`/`startTick`/`lengthTicks`/`notes`/`controlEvents` | `Clip` 增加 `kind`、`sourceId`、`sourceOffsetTicks`、`gain`、`fadeInTicks`、`fadeOutTicks`、`loopEnabled`、`loopTicks`（14.1） |
| 8.1 结构图（`Project` 块）/ 8.3 字段表 | `Project` 无音频源表 | `Project` 增加 `audioSources`（`AudioSource` 数组，位于 `markers` 与 `tracks` 之间；14.1） |
| 8.4 ID 前缀 | `t`/`c`/`n`/`e`/`a`（13.0 增加 `m`） | 增加 `s`（`AudioSource`） |
| 8.4 JSON v2 / 13.2 JSON v3 | `version` 为 2（13.2 为 3）；顶层到 `markers` 后是 `tracks`；clip 5 个键 | `daw.project` `version` 为 4；顶层 `format`、`version`、`ppq`、`nextId`、`tempoMap`、`timeSignatures`、`keySignatures`、`markers`、`audioSources`、`tracks`；clip 13 个键（`id`、`startTick`、`lengthTicks`、`notes`、`controlEvents`、`kind`、`sourceId`、`sourceOffsetTicks`、`gain`、`fadeInTicks`、`fadeOutTicks`、`loopEnabled`、`loopTicks`；8 个新键在 `controlEvents` 之后总是写出）；v1/v2/v3 可读并迁移（14.2） |
| 8.5 迁移 / 13.3 迁移 | 迁移到 v3，只写 v3；`version` 不是 1、2、3 报错 | 迁移到 v4，只写 v4；`version` 不是 1、2、3、4 报错 |
| 9.2 `RenderSnapshot` | 只有 `ppq`/`endTick`/`tempoMap`/`timeSignatures`/`tracks`/`events`；`endTick` 为进入 `events` 的事件最大绝对 tick | 增加 `audioSources`、`audioClips`；`RenderTrack` 增加 `samplerSourceIndex`；`endTick` 见 14.6 |
| 9.5「note → 事件」 | 按 clip 窗口展开一次 | 循环 clip 按 14.5 展开重复副本（非循环 clip 不变） |
| 9.5「总帧数」/ 12.4 | 只由 MIDI `NoteOff` 与 `releaseSamples` 决定 | 再与 audio clip 的 `endFrame` 取最大值（14.6） |
| 9.5「renderBlock 规则」 | 逐 sample：事件 → voice → 轨道求和 | 增加采样器 voice 分支与音频 clip 累加（14.6） |
| 9.2 `RenderSnapshot` 构造入口 | 只有 `buildRenderSnapshot(const Project&)` | 增加带 `AudioSourceTable` 的重载（14.6） |
| 13.6 不变量 | 未定义 clip 种类 | `AudioSource` 引用完整性、midi/audio 字段互斥、循环字段组合（14.7） |

原文在第 8、9、12、13 节与 `docs/requirements.md` v0.2.0–v0.7.0 节保持不动（作为历史描述）；本节是 v0.8.0 起生效的增量定义，冲突处以本节为准。

### 14.1 `Clip` 新字段与 `AudioSource`

`ClipKind`（`core/include/daw/core/document.hpp`）：

| 枚举值 | JSON 字符串 | 中文说明 |
|---|---|---|
| `ClipKind::Midi` | `"midi"` | MIDI clip：含 `notes` 与 `controlEvents`（v0.7.0 及之前的全部 clip） |
| `ClipKind::Audio` | `"audio"` | 音频 clip：引用 `Project.audioSources` 中的源音频，`notes`/`controlEvents` 必须为空 |

辅助函数 `clipKindName(ClipKind) -> std::string_view`（`"midi"`/`"audio"`）与 `parseClipKind(std::string_view) -> std::optional<ClipKind>`（风格同 `controlEventTypeName`/`parseControlEventType`）。

`Clip` 新字段（在 `controlEvents` 之后）：

| 字段（英文） | 中文说明 | 类型 | 默认值 | 约束 |
|---|---|---|---|---|
| `kind` | 片段种类 | `ClipKind` | `Midi` | midi 或 audio |
| `sourceId` | 音频源 ID（audio）引用 `Project.audioSources[].id` | string | `""` | audio：非空且引用存在的源；midi：必须为空 |
| `sourceOffsetTicks` | 源偏移：从源第 0 帧起跳过的 tick 时长 | int64 | `0` | audio：0..`kMaxTick`；midi：必须为 0 |
| `gain` | clip 增益 | double | `1.0` | audio：有限数且 `>= 0`；midi：必须为 `1.0` |
| `fadeInTicks` | 淡入时长（tick） | int64 | `0` | audio：0..`kMaxTick`；midi：必须为 0 |
| `fadeOutTicks` | 淡出时长（tick） | int64 | `0` | audio：0..`kMaxTick`；midi：必须为 0 |
| `loopEnabled` | 是否循环（midi 与 audio 共用） | bool | `false` | — |
| `loopTicks` | 循环周期（tick） | int64 | `0` | `loopEnabled == true` 时 1..`kMaxTick`；`false` 时必须为 0 |

`AudioSource`（`core/include/daw/core/document.hpp`）：

| 字段（英文） | 中文说明 | 类型 | 默认值 | 约束 |
|---|---|---|---|---|
| `id` | 音频源 ID，格式 `s` + 序号 | string | 必填 | `IdKind::AudioSource = 's'`，`s` 前缀 + 正整数、无前导零、全工程序号唯一、不复用；由 `Project.nextId` 分配 |
| `path` | 源音频文件路径（相对工程 JSON 文件目录或绝对路径） | string | 必填 | 非空 |
| `sampleRate` | 源采样率（Hz） | int | `48000` | 1..0x7FFFFFFF |
| `channels` | 声道数 | int | `2` | 必须为 2 |
| `frameCount` | 源帧数 | uint64 | `0` | `>= 0`（`uint64`，无负值） |

- `Project` 增加 `std::vector<AudioSource> audioSources`，放在 `markers` 之后、`tracks` 之前；数组保持原顺序（与 `tracks` 相同，不排序）。
- `IdKind` 增加 `AudioSource = 's'`；`parseId`/`formatId`/`allocateId` 对 `s` 与其它类型共用同一套规则（`parseId("s5", IdKind::AudioSource)` 合法，`parseId("s5", IdKind::Note)` 非法）；序号与 `t`/`c`/`n`/`e`/`a`/`m` 共享全局 `nextId` 与唯一性集合。
- 校验（`validateProject`）：

| 对象 | 条件 | 消息（路径） |
|---|---|---|
| `AudioSource` | ID 为空/非法/序号重复 | `ID must not be empty` / `invalid ID '<id>'` / `duplicate ID sequence in '<id>'`（`/audioSources/<i>/id`） |
| `AudioSource` | `path.empty()` | `audio source path must not be empty`（`/audioSources/<i>/path`） |
| `AudioSource` | `sampleRate < 1 \|\| > 0x7FFFFFFF` | `audio source sampleRate out of range`（`/audioSources/<i>/sampleRate`） |
| `AudioSource` | `channels != 2` | `audio source channels must be 2`（`/audioSources/<i>/channels`） |
| midi clip | `!sourceId.empty()` | `midi clip must not have a sourceId`（`/tracks/<ti>/clips/<ci>/sourceId`） |
| midi clip | `sourceOffsetTicks != 0` | `midi clip sourceOffsetTicks must be 0`（`.../sourceOffsetTicks`） |
| midi clip | `gain != 1.0` | `midi clip gain must be 1`（`.../gain`） |
| midi clip | `fadeInTicks != 0` | `midi clip fadeInTicks must be 0`（`.../fadeInTicks`） |
| midi clip | `fadeOutTicks != 0` | `midi clip fadeOutTicks must be 0`（`.../fadeOutTicks`） |
| audio clip | `sourceId.empty()` | `audio clip sourceId must not be empty`（`.../sourceId`） |
| audio clip | `sourceId` 不在 `audioSources` 中 | `audio clip source '<id>' does not exist`（`.../sourceId`） |
| audio clip | `!notes.empty()` | `audio clip must not contain notes`（`.../notes`） |
| audio clip | `!controlEvents.empty()` | `audio clip must not contain control events`（`.../controlEvents`） |
| audio clip | `!std::isfinite(gain)` | `audio clip gain must be finite`（`.../gain`） |
| audio clip | `gain < 0` | `audio clip gain must not be negative`（`.../gain`） |
| audio clip | `sourceOffsetTicks`/`fadeInTicks`/`fadeOutTicks` 不在 0..`kMaxTick` | `sourceOffsetTicks out of range` / `fadeInTicks out of range` / `fadeOutTicks out of range`（`.../<field>`） |
| 两种 clip | `loopTicks < 0 \|\| loopTicks > kMaxTick` | `clip loopTicks out of range`（`.../loopTicks`） |
| 两种 clip | `loopEnabled && loopTicks == 0` | `clip loopTicks must be positive when loop is enabled`（`.../loopTicks`） |
| 两种 clip | `!loopEnabled && loopTicks != 0` | `clip loopTicks must be 0 when loop is disabled`（`.../loopTicks`） |
| 采样器轨道 | `instrument.id == "builtin.sampler"` 且 `instrument.preset` 不在 `audioSources` 中 | `sampler source '<preset>' does not exist`（`/tracks/<ti>/instrument/preset`） |

- 校验顺序（`Validator`）：`ppq`/`nextId` → `checkTimeline` → `checkMarkers` → `checkAudioSources`（在 markers 之后、tracks 之前，与 JSON 顺序一致）→ `checkTrack` 循环（每个 track：`checkId` → name → channel → gain/pan → route → instrument（含采样器源引用）→ clips → automation）；clip 内顺序：`checkId(clip.id)` → `startTick` → `lengthTicks`（既有三条）→ 种类相关字段（上表 midi/audio 顺序）→ 循环字段 → `notes` → `controlEvents`。`checkTrack` 在 instrument 处能访问 `project_.audioSources`，`checkClip` 通过 `Validator` 成员访问。
- 查询与命令：`core::query::listAudioSources(project)`（工程数组顺序拷贝）、`findAudioSource(project, sourceId)`（`std::optional<AudioSource>`）；`ProjectSummary` 增加 `std::size_t audioSources = 0;`（`summarizeProject` 计数）；`QueryJson::audioSources(items)`（紧凑 JSON 数组，键序 `id`/`path`/`sampleRate`/`channels`/`frameCount`）与 `daw.query` op `list_audio_sources`（第 10 个查询 op；`args` 规则同 11.1：省略/`{}` 等价，非对象报 `queries[i].args must be an object`，未知 args 字段忽略）；`QueryJson::clip` 输出 clip 的 8 个新字段（键序 14.2）；`QueryJson::summary`/`showLine` 不含 `audioSources` 计数（形状不变）。
- 命令（`docs/requirements.md` v0.8.0 FR-2）：`add_audio_source`、`remove_audio_source`、`add_audio_clip`、`set_audio_clip`、`set_clip_loop`；`CommandResult` 增加 `affectedAudioSources`；命令 JSON 42 个 op；既有命令对 audio clip 的允许/拒绝见 FR-2。

### 14.2 `daw.project` v4

在 v3（13.2 节）基础上：

- 顶层字段顺序固定：`format`、`version`、`ppq`、`nextId`、`tempoMap`、`timeSignatures`、`keySignatures`、`markers`、`audioSources`、`tracks`。
- `audioSources` 为数组；元素键序 `id`、`path`、`sampleRate`、`channels`、`frameCount`，单行写法：
  ```json
  { "id": "s5", "path": "kick.wav", "sampleRate": 48000, "channels": 2, "frameCount": 4800 }
  ```
  空数组写作 `"audioSources": [\n  ],\n`（与 `markers` 空数组同样写法，跟在 `markers` 之后）。
- clip 对象键序：`id`、`startTick`、`lengthTicks`、`notes`、`controlEvents`、`kind`、`sourceId`、`sourceOffsetTicks`、`gain`、`fadeInTicks`、`fadeOutTicks`、`loopEnabled`、`loopTicks`。8 个新键在 `controlEvents` 之后各占一行（10 空格缩进），`loopTicks` 为 clip 对象最后一个键（无尾逗号）：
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
  `controlEvents` 空时该行写 `"controlEvents": [],`。`gain` 用 `formatNumber`（最短往返），`sourceId` 用 `quoteString`（空串写 `""`），`kind` 写 `"midi"`/`"audio"`，`loopEnabled` 写 `true`/`false`。每个 clip 总是写出全部 8 个新键（即使为默认值）。
- 解析（v4）：
  - `audioSources` 可省略（等价空数组）；存在时必须是数组、元素必须是对象（`audioSources[i] must be an object`）；`id`/`path` 字符串（`audioSources[i].id must be a string` 等）、`sampleRate`/`channels` 整数、`frameCount` 非负整数（`audioSources[i].frameCount must be a non-negative integer`）；未知字段忽略。
  - clip：`kind` 可省略（默认 `midi`）；给出时必须是 `"midi"` 或 `"audio"` 字符串（其他值或非字符串报 `tracks[<ti>].clips[<ci>].kind must be "midi" or "audio"`）；`sourceId` 可省略（默认空串），给出时字符串；`sourceOffsetTicks`/`fadeInTicks`/`fadeOutTicks`/`loopTicks` 可省略（默认 0），给出时整数 tick（`tracks[<ti>].clips[<ci>].<field> must be an integer tick` / `is out of range`）；`gain` 可省略（默认 1.0），给出时有限数（`tracks[<ti>].clips[<ci>].gain must be a number` / `must be a finite number`）；`loopEnabled` 可省略（默认 false），给出时布尔（`tracks[<ti>].clips[<ci>].loopEnabled must be a boolean`）；未知字段忽略。`notes`/`controlEvents` 仍必填数组。
  - `audioSources` 可省略（等价空数组）；存在时必须是数组（`project.audioSources must be an array`）、元素必须是对象（`audioSources[<i>] must be an object`）；`id`/`path` 字符串（`audioSources[<i>].id must be a string` / `.path must be a string`）；`sampleRate`/`channels` 整数（`audioSources[<i>].sampleRate must be an integer` / `is out of range`；`.channels must be an integer` / `is out of range`）；`frameCount` 非负整数（`audioSources[<i>].frameCount must be an integer` / `must not be negative`，复用 `requireUnsigned` 的既有消息）；未知字段忽略。
  - 解析顺序：`ppq` → `nextId` → `parseTimeline` → `tracks`（含 clips）→ `markers` → `audioSources`。**全部读入后才调用一次 `validateProject`**（现有 `parseV3` 在自身末尾调用 `validateProject`；`parseV4` 必须把 v3 解析拆成不校验的部分，读入 `audioSources` 后再统一校验，否则 audio clip 的源引用会误报不存在）。解析错误先于校验错误；校验的第一条错误以 `Project JSON: <message>` 形式抛出。
- 写出：`ProjectJson::kVersion = 4`、`kProjectVersion = 4`；总是写 `audioSources` 与 clip 的 8 个新键；`validateProject` 通过后才写。
- 加载器分支：`version == 4` → `parseV4`（`sourceVersion = 4`）；`version == 3` → 按 v3 规则解析后补默认值（clip `kind = Midi` 与 8 字段默认、`audioSources` 空），`sourceVersion = 3`；`version == 2` → v2 解析后补空 `markers`、`audioSources` 与 clip 默认值，`sourceVersion = 2`；`version == 1` → 迁移链补同上，`sourceVersion = 1`；其他整数 → `unsupported version N`。
- `LoadResult::sourceVersion`：读入文档的 `version`（1..4）；未迁移时为 4；不进入 JSON。
- CLI：`loadProject` 在 `sourceVersion < ProjectJson::kVersion` 时输出 `note: migrated project from version <sourceVersion> to version 4`。

v4 例子（节选，`nextId = 15`，一个音频源 `s5` 与一个 audio clip `c6`，无 midi clip）：

```json
{
  "format": "daw.project",
  "version": 4,
  "ppq": 960,
  "nextId": 15,
  "tempoMap": [
    { "tick": 0, "microsecondsPerQuarter": 500000 }
  ],
  "timeSignatures": [
    { "tick": 0, "numerator": 4, "denominator": 4 }
  ],
  "keySignatures": [
  ],
  "markers": [
  ],
  "audioSources": [
    { "id": "s5", "path": "kick.wav", "sampleRate": 48000, "channels": 2, "frameCount": 4800 }
  ],
  "tracks": [
    {
      "id": "t1",
      "name": "Drums",
      "channel": 0,
      "gain": 1.0,
      "pan": 0.0,
      "mute": false,
      "solo": false,
      "route": "master",
      "instrument": { "id": "builtin.synth", "preset": "default" },
      "clips": [
        {
          "id": "c6",
          "startTick": 0,
          "lengthTicks": 960,
          "notes": [],
          "controlEvents": [],
          "kind": "audio",
          "sourceId": "s5",
          "sourceOffsetTicks": 0,
          "gain": 1.0,
          "fadeInTicks": 120,
          "fadeOutTicks": 120,
          "loopEnabled": false,
          "loopTicks": 0
        }
      ],
      "automation": []
    }
  ]
}
```

### 14.3 时间换算、淡入淡出与循环（引擎口径）

- **时长换算口径**：`sourceOffsetTicks`、`fadeInTicks`、`fadeOutTicks`、`loopTicks` 的帧数统一用 `TempoMap::framesForTick(值, sampleRate)`——从工程 tick 0 起经过 `值` 个 tick 的帧数（单 tempo 工程中等于该时长在任何位置的帧数；多 tempo 工程中是相对 tick 0 的固定时长）。clip 窗口两端用绝对位置：`startFrame = framesForTick(startTick)`、`endFrame = framesForTick(startTick + lengthTicks)`（`TempoMap` 见 9.5）。
- **源偏移**：`sourceOffsetFrame = framesForTick(sourceOffsetTicks)`；引擎从源第 `sourceOffsetFrame` 帧开始读。
- **淡入/淡出**（仅 audio clip）：`fadeInFrames = framesForTick(fadeInTicks)`、`fadeOutFrames = framesForTick(fadeOutTicks)`；窗口内偏移 `t = s − startFrame`（0-based），窗口帧长 `L = endFrame − startFrame`：
  - 淡入因子：`fadeInFrames == 0` 或 `t >= fadeInFrames` → 1.0；否则 `double(t) / double(fadeInFrames)`（`t = 0` 为 0，`t = fadeInFrames − 1` 为 `(fadeInFrames − 1)/fadeInFrames`，`t = fadeInFrames` 为 1）；
  - 淡出因子：`fadeOutFrames == 0` 或 `L − 1 − t >= fadeOutFrames` → 1.0；否则 `double(L − t) / double(fadeOutFrames)`（`t = L − 1` 为 `1/fadeOutFrames`，`t = L − fadeOutFrames` 为 1）；
  - 两段重叠（`fadeInFrames + fadeOutFrames > L`）时相乘，不做比例缩放。
- **循环**（`loopEnabled && loopTicks > 0`）：`loopFrames = framesForTick(loopTicks)`。
  - audio clip：`srcPos = sourceOffsetFrame + (loopFrames > 0 ? t % loopFrames : t)`；`srcPos` 为整数（音频 clip 1:1 取整帧，不插值）；`srcPos >= frameCount` → 该帧贡献 0。
  - midi clip：在 tick 域展开（14.5），展开后的事件按绝对 tick 走 9.5 的 tick→sample 换算。
- **采样率一致**：音频源 `sampleRate` 必须等于 `RenderConfig.sampleRate`（`prepare` 校验，14.6）；引擎不做任意采样率重采样。采样器的步长 `2^((pitch − 60)/12)` × 源采样率相对于渲染采样率——由于采样率相等，步长即为源帧/渲染帧之比。

### 14.4 `io::WavReader`

头文件位置：`io/include/daw/io/wav_reader.hpp`（v0.8.0 新建）。

```text
WavData
├─ sampleRate   int（> 0）
├─ channels     2
├─ frameCount   帧数
└─ interleaved  float 数组（长度 frameCount × 2，左、右交错）

WavReader（静态方法）
├─ parse(span<const uint8_t> bytes) -> WavData
└─ readFile(path) -> WavData
```

| 结构/异常 | 字段 | 中文说明 | 例子 |
|---|---|---|---|
| `WavData` | `sampleRate` | 采样率 | `48000` |
| | `channels` | 声道数（固定 2） | `2` |
| | `frameCount` | 帧数（`data` 字节数 / 4） | `4` |
| | `interleaved` | 交错浮点样本（左、右…），长度 `frameCount × 2` | `[1.0f, 1.0f, ...]` |
| `WavParseError` | 继承 `std::runtime_error` | 解析/读取失败 | `WAV: bitsPerSample must be 16` |

- 解析（错误消息以本节为唯一权威列表；检查顺序即下文的叙述顺序：先 12 字节头 → 再逐个块头 → 再块内容 → 最后缺块检查）：
  - 头：`RIFF`（4 字节）+ 小端 `size`（4 字节）+ `WAVE`（4 字节）；字节数少于 12 或开头不是 `RIFF`/`WAVE` 报 `not a RIFF/WAVE file`。
  - 子块：4 字节 ID、4 字节小端 `size`、`size` 字节数据、奇数 `size` 后 1 字节填充；块头（8 字节）或块数据超出可用字节报 `truncated chunk`；未知块跳过。
  - `fmt ` 块：`size < 16` 报 `fmt chunk too small`；`audioFormat != 1` 报 `unsupported audio format`；`bitsPerSample != 16` 报 `bitsPerSample must be 16`；`channels != 2` 报 `channels must be 2`；`sampleRate <= 0` 报 `sampleRate must be positive`（检查顺序：格式 → 位深 → 声道 → 采样率）。
  - `data` 块：在 `fmt ` 之前出现报 `data chunk before fmt chunk`；`size % 4 != 0` 报 `data chunk length is not a multiple of the frame size`；`size == 0` 合法（`frameCount == 0`、`interleaved` 为空）。
  - 缺块：没有 `fmt ` 报 `missing fmt chunk`；没有 `data` 报 `missing data chunk`。
  - `RIFF` 的 `size` 字段不参与长度判断（以实际可读字节为准）。
- 解码：小端有符号 16 位 `v` → `std::max(-1.0f, static_cast<float>(v) / 32767.0f)`（`32767 → 1.0`、`-32767 → -1.0`、`-32768 → -1.0`、`0 → 0`、`16384 → 16384/32767 ≈ 0.5000153`）。
- `readFile`：二进制读入全部字节后 `parse`；打不开报 `WavParseError("WAV: cannot open file: <path>")`（UTF-8 路径）。

### 14.5 MIDI clip 循环的展开规则（`buildRenderSnapshot`）

已校验工程满足 `loopEnabled == true` 时 `loopTicks > 0`（14.1）；未校验工程按下面的「非循环 clip」规则防御。对每个 midi clip（按 9.2 的遍历顺序为 `tracks` 顺序 → 每轨 `clips` 规范顺序）：

- 相对 tick `rel = note.startTick`（`controlEvents` 为 `event.tick`）必须满足 `0 <= rel < loopTicks` 才有副本；`rel >= loopTicks` 的音符/控制事件不播放（被循环区域隐藏）。
- 对 `k = 0, 1, ...` 直到 `rel + k × loopTicks >= clip.lengthTicks`：
  - 音符副本起点相对 tick `rel + k × loopTicks`，相对终点 `min(rel + k × loopTicks + durationTicks, (k + 1) × loopTicks, clip.lengthTicks)`；绝对 tick = `clip.startTick + 相对 tick`；终点 `<=` 起点（0 长度）时跳过该副本。`durationTicks == 0` 或 `velocity == 0` 原音符仍按 9.5 跳过。
  - 控制事件副本在 `clip.startTick + rel + k × loopTicks`（`< clip.startTick + clip.lengthTicks`），进入 `events` 的条件同 12.1（只展开 CC7/CC11/CC64/PitchBend，窗口判定用绝对 tick）。
- `noteInstance` 分配顺序：`tracks` 顺序 → 每轨 `clips` 规范顺序 → 循环副本 `k` 升序 → 每个 `k` 内 `notes` 规范顺序（`noteLess`）；从 1 连续编号，只给实际进入 `events` 的副本（被窗口/循环区丢弃或截成 0 长度的副本不占号）。
- 非循环 clip（`loopEnabled == false`）：与 v0.6.0 之后的规则完全相同。未校验工程的防御规则：`loopEnabled == true && loopTicks <= 0` 或 `loopEnabled == false && loopTicks != 0` 都按非循环展开（等同 `loopEnabled == false`），`buildRenderSnapshot` 不抛错（校验由 `validateProject` 负责）。
- `events` 排序不变：`tick` → `kind` 数值 → `noteInstance`，`std::stable_sort`。

### 14.6 `RenderSnapshot` 与 `Renderer` 的音频模型

`engine/include/daw/engine/render_snapshot.hpp` 新增类型：

| 结构 | 字段 | 中文说明 | 类型 |
|---|---|---|---|
| `AudioSourceBuffer` | `sampleRate` | 源采样率 | int |
| | `frameCount` | 源帧数 | size_t |
| | `interleaved` | 交错立体声浮点帧（长度 `frameCount × 2`）的共享只读缓冲 | `std::shared_ptr<const std::vector<float>>` |
| `RenderAudioSource` | `id` | 源 ID | string |
| | `sampleRate`、`frameCount`、`interleaved` | 同 `AudioSourceBuffer` | — |
| `RenderAudioClip` | `startTick`、`lengthTicks` | clip 窗口（绝对 tick） | int64 |
| | `trackIndex` | 所属轨道下标 | size_t |
| | `sourceIndex` | 在 `RenderSnapshot.audioSources` 中的下标 | size_t |
| | `sourceOffsetTicks`、`gain`、`fadeInTicks`、`fadeOutTicks`、`loopEnabled`、`loopTicks` | 同 `Clip` 字段 | — |

- `using AudioSourceTable = std::map<std::string, AudioSourceBuffer>;`
- `RenderSnapshot` 增加 `std::vector<RenderAudioSource> audioSources`（只含被引用源，按 `id` 字典序升序）与 `std::vector<RenderAudioClip> audioClips`（按 `tracks` 顺序 → 每轨 `clips` 规范顺序，只含 audio clip）。
- `RenderTrack` 增加 `int samplerSourceIndex = -1;`（`-1` = 非采样器；否则为 `audioSources` 下标）。
- `RenderSnapshot endTick`：`events` 中最后一个事件 tick 与 `audioClips` 中 `lengthTicks > 0` 的 `startTick + lengthTicks` 的最大值；都没有时 0。
- 重载：
  - `buildRenderSnapshot(const Project&)`：工程不含 audio clip 且不含 `builtin.sampler` 轨道时结果与 v0.7.0 相同（`audioSources`/`audioClips` 空、`samplerSourceIndex == -1`）；含 audio clip 或 sampler 轨道时抛 `std::invalid_argument("render snapshot: audio data is required for '<sourceId>'")`（按 `tracks` → `clips` 顺序取第一个被引用的源 ID）。
  - `buildRenderSnapshot(const Project&, const AudioSourceTable&)`：校验（按 `tracks` → `clips` 顺序）：
    - 被引用源（audio clip 的 `sourceId`、sampler 轨道的 `instrument.preset`）在表中不存在 → `std::invalid_argument("render snapshot: audio data is missing for '<sourceId>'")`；
    - `source.sampleRate` 不在 1..0x7FFFFFFF → `render snapshot: audio source '<id>' has invalid sample rate`；`source.channels != 2` → `render snapshot: audio source '<id>' channels must be 2`；
    - `buffer.sampleRate != source.sampleRate || buffer.frameCount != source.frameCount || !buffer.interleaved || buffer.interleaved->size() != buffer.frameCount * 2` → `render snapshot: audio data for '<sourceId>' does not match the project`；
    - audio clip 的 `sourceId` 不存在 → `render snapshot: audio clip source '<sourceId>' does not exist`；audio clip 的 `gain` 非有限或负 → 同 `validateProject` 消息。
  - 未被引用的源不进 `audioSources`，也不校验其表项。
- `Renderer::prepare` 校验（失败保留旧的 prepared 状态，`std::invalid_argument`）：`audioClips` 的 `trackIndex < tracks.size()`（`RenderSnapshot: audio clip track index out of range`）、`sourceIndex < audioSources.size()`（`RenderSnapshot: audio clip source index out of range`）、源 `sampleRate == config.sampleRate`（`RenderSnapshot: audio source '<id>' sample rate must match the render sample rate`）、`interleaved` 非空且 `size() == frameCount × 2`（`RenderSnapshot: audio source '<id>' data size mismatch`）、`samplerSourceIndex` 在 `-1..audioSources.size()-1`（`RenderSnapshot: sampler source index out of range`）、音频 clip 的 `startTick`/`lengthTicks`/`sourceOffsetTicks`/`fadeInTicks`/`fadeOutTicks`/`loopTicks` 非负（`RenderSnapshot: audio clip field out of range`）且 `startTick + lengthTicks` 不溢出 `int64`（`RenderSnapshot: audio clip field out of range`）、`gain` 有限非负（`RenderSnapshot: audio clip gain out of range`）。手构快照 `loopEnabled && loopTicks == 0` 合法并按非循环播放（`loopFrames = 0`）；`sourceIndex`/`trackIndex` 等既有的 `RenderEvent` 校验（12.0）不变。
- `prepare` 换算（14.3）：每个 `RenderAudioClip` 得到 `startFrame`/`endFrame`/`sourceOffsetFrame`/`fadeInFrames`/`fadeOutFrames`/`loopFrames`（`loopFrames` 仅 `loopEnabled && loopTicks > 0` 时非 0）；音频缓冲直接共享快照的 `shared_ptr`（不拷贝）。
- `renderBlock` 逐 sample 顺序（在 9.5/12.3 基础上的 v0.8.0 修订）：
  1. 处理 `scheduled_` 事件：合成器与采样器共用 `Voice` 池、同一 `NoteOn`/`NoteOff`/CC/PitchBend 路径。`NoteOn` 命中的轨道 `samplerSourceIndex >= 0` 时初始化采样器 voice（`position = 0.0`、`step = 2^((pitch − 60)/12)`、`amplitude = velocity/127 × 0.1`），否则按 9.5 初始化合成器 voice。
  2. 通道增益平滑（同 12.3）。
  3. 轨道当前左/右增益（同 9.5/12.3）。
  4. `voices_` 池下标升序：合成器 voice 按 9.5/12.3；采样器 voice：`i = floor(position)`，`frameCount == 0 || i >= frameCount` → voice 失活、本采样点输出 0；否则 `j = min(i + 1, frameCount − 1)`、`frac = position − i`，`left = buf[2i] + (buf[2j] − buf[2i]) × frac`、`right = buf[2i+1] + (buf[2j+1] − buf[2i+1]) × frac`，各乘 `amplitude`，`trackLeft_[trackIndex] += left × amplitude × trackMix.left × channelGain_[channel]`、右同理；然后 `position += step × bendRatio_[channel]`。采样器 voice 无包络（因子 1.0）、无低通；`NoteOff` 直接失活（踏板按下时 `sustained`，抬起失活）——释放瞬间完成，`totalFrames` 的 `hasRelease`/`lastRelease` 对采样器轨道的 NoteOff 同样生效（释放采样数 0）。
  5. `audioClips_` 按快照 `audioClips` 顺序：`startFrame <= s < endFrame` 时 `t = s − startFrame`、`L = endFrame − startFrame`、`srcPos = sourceOffsetFrame + (loopEnabled && loopFrames > 0 ? t % loopFrames : t)`；`srcPos >= frameCount` 贡献 0；否则 `leftSample = buf[2 × srcPos]`、`rightSample = buf[2 × srcPos + 1]`（不插值），乘 `gain × fadeIn(t) × fadeOut(t)`（14.3），`trackLeft_[trackIndex] += leftSample × ... × trackMix.left`、`trackRight_[trackIndex] += rightSample × ... × trackMix.right`。**不乘 `channelGain_`**。`audible == false` 轨道贡献 0（仍参与总帧数与 `endTick`）。
  6. 轨道按 `trackIndex` 升序求和写出（同 9.5）。
- 总帧数：既有 `hasRelease`/`lastRelease` 规则（12.4）的结果与「所有 `lengthTicks > 0` 的 audio clip 的 `endFrame`」的最大值；都没有时 0（空工程与纯音频长度 0 的工程为 0 帧）。
- `locate(frame)`：清 voice、恢复通道状态同 12.5；音频 clip 无状态，按绝对位置求值；`locate` 后重放与离线切片在音频部分逐样本一致。
- 节拍器：`ClickTrack::prepare` 用快照 `endTick` 决定拍点范围（10.5）；v0.8.0 起 `endTick` 含 audio clip 末端，因此纯音频工程开启节拍器时 click 范围延伸到最后一个音频 clip 末端（`totalFrames` 不受 `endTick` 影响）。
- 实时与离线一致：`PlaybackSession` 的 `RenderProgram` 使用同一个 `Renderer` 与快照（含音频缓冲）；无循环/节拍器/定位时流式与 `renderOffline` 逐样本一致。

### 14.7 例子

工程：`ppq 960`、`tempoMap = [{tick 0, microsecondsPerQuarter 500000}]`（每 tick 25 sample，48000 采样率）、`timeSignatures = [{tick 0, 4, 4}]`；音频源 `s3`：`path "tone.wav"`、`sampleRate 48000`、`channels 2`、`frameCount 4`，缓冲 `[1,1, 0.5,0.5, -0.5,-0.5, -1,-1]`（左/右相同）。

- **音频 clip**：`c4`（`t3` 轨道）`kind audio`、`startTick 0`、`lengthTicks 2`（2 tick = 50 sample）、`sourceId "s3"`、`sourceOffsetTicks 0`、`gain 0.5`、`fadeInTicks 0`、`fadeOutTicks 0`、`loopEnabled true`、`loopTicks 1`（1 tick = 25 sample）。轨道 `gain 1.0`、`pan 0.0` → 每帧 L=R = 源样本 × 0.5：
  - `s = 0..24`：`t = 0..24`、`loopFrames = 25`、`srcPos = 0 + t % 25 = t`：`t = 0` → 源帧 0（1）× 0.5 = 0.5；`t = 1` → 帧 1（0.5）× 0.5 = 0.25；`t = 2` → 帧 2（−0.5）× 0.5 = −0.25；`t = 3` → 帧 3（−1）× 0.5 = −0.5；`t = 4..24` → `srcPos >= 4` 贡献 0；
  - `s = 25..49`：`t = 25..49`、`srcPos = t % 25 = 0..24`，与上一行相同（回绕）：`t = 25` → 0.5、`t = 26` → 0.25、`t = 27` → −0.25、`t = 28` → −0.5、`t = 29..49` → 0。
  - `totalFrames = endFrame = framesForTick(2) = 50`（clip 窗口 2 tick = 50 帧）。
  - 若 `loopEnabled false`、`lengthTicks 4`（`L = 100`）、`gain 1.0`：`s = 0..3` 输出源帧 0..3（1、0.5、-0.5、-1），`s = 4..99` `srcPos = 4 >= frameCount 4` → 贡献 0。
- **淡入**：上例 `loopEnabled false`、`lengthTicks 4`（`L = 100`）、`sourceOffsetTicks 0`、`gain 1.0`、`fadeInTicks 2`（50 帧）：淡入因子 `t < 50` 时 `t/50`（`t = 0` 为 0、`t = 25` 为 0.5、`t = 49` 为 0.98），`t >= 50` 为 1.0；源帧只在 `t = 0..3` 有数据（`srcPos = t < 4`），输出 = 源样本 × 淡入因子（`t = 0` 为 `1 × 0 = 0`、`t = 1` 为 `0.5 × 0.02 = 0.01`、`t = 2` 为 `-0.5 × 0.04 = -0.02`、`t = 3` 为 `-1 × 0.06 = -0.06`），`t = 4..49` 源越界贡献 0。
- **采样器**：轨道 `t1` `instrument {id "builtin.sampler", preset "s3"}`，音符 `n2` pitch 60、velocity 127、channel 0，`startTick 0`、`durationTicks 4`（100 帧）。`amplitude = 1/127 × 0.1 = 0.000787...`；步长 1.0；`s = 0..3` 输出 `[1, 0.5, -0.5, -1] × amplitude × 轨道增益 × channelGain[0]`，`s = 4` 起 `position = 4.0`，`floor = 4 >= frameCount 4` → voice 失活输出 0；`s = 100` NoteOff（voice 已失活）。`totalFrames`：NoteOff sample 100 + releaseSamples 0 = 100（若没有音频 clip）；`pitch 72` 时步长 2.0：`s = 0` 输出帧 0、`s = 1` 输出帧 2、`s = 2` `position = 4.0` 失活；`pitch 61` 时步长 `2^(1/12) ≈ 1.059463`：`s = 0` `position 0`、`s = 1` `position 1.059463` → `i = 1`、`frac 0.059463`，`left = 0.5 + (-0.5 − 0.5) × 0.059463 = 0.440537`。
- **MIDI 循环**：clip `c2`（midi）`startTick 0`、`lengthTicks 1920`、`loopEnabled true`、`loopTicks 480`；音符 `n1`（相对 0，时长 200）、`n2`（相对 500，时长 100）、`n3`（相对 400，时长 200）、控制事件 `e4`（相对 240，CC7，value 100）、`e5`（相对 600，CC7，value 0）。展开结果：`n1` 副本 4 个：tick 0..200、480..680、960..1160、1440..1640；`n3` 副本 4 个：tick 400..480、880..960、1360..1440、1840..1920（前三个终点截到周期末 `rel + k × loopTicks + durationTicks = 600 > 480` 截到 480/960/1440，最后一个截到窗口末 1920）；`n2`（相对 500 >= 480）不播放；`e4` 副本 4 个：tick 240、720、1200、1680；`e5`（相对 600 >= 480）不展开。`noteInstance` 顺序：k = 0 时音符规范顺序 `n1`（0）、`n3`（400）→ 1、2；k = 1：`n1`（480）、`n3`（880，起点 400 + 480 = 880）→ 3、4；等等。

### 14.8 已确认的设计点（2026-12-28 冻结）

1. v0.8.0 只做音频 clip + MIDI clip 循环 + `WavReader` + 基础采样器；流式磁盘读取与时间拉伸/变调推迟（ADR-0007 决策 1）。
2. `Clip` 增加 `kind`（`midi`/`audio`）与 8 个新字段（在 `controlEvents` 之后，带默认值）；midi clip 的音频字段必须为默认值；audio clip 的 `notes`/`controlEvents` 必须为空（ADR-0007 决策 2）。
3. `Project.audioSources`（`s` 前缀 ID）只存路径与元数据；PCM 由 `buildRenderSnapshot(project, AudioSourceTable)` 显式传入；无表重载对无音频工程保持 v0.7.0 行为、对含音频工程抛错（ADR-0007 决策 3）。
4. tick 时长换算统一用 `TempoMap::framesForTick(值)`（从 tick 0 起）；音频源采样率必须等于 `RenderConfig.sampleRate`，引擎不做任意重采样；淡入淡出按窗口偏移线性、重叠相乘；音频循环按 `t % loopFrames` 回绕源位置（ADR-0007 决策 4）。
5. 采样器 `builtin.sampler` 的 `preset` 为 `audioSources` 源 ID；根音 MIDI 60、步长 `2^((pitch − 60)/12)`、线性插值、无 ADSR/低通、NoteOff 瞬间失活；与合成器共享 `Voice` 池与通道增益/Pitch Bend/踏板状态机（ADR-0007 决策 5）。
6. `WavReader` 只读 16-bit PCM 立体声（`WavWriter` 子集）；解码 `int16 / 32767`（`-32768` 夹到 −1.0）；未知块跳过；错误 `WavParseError`（`WAV: ` 前缀）（ADR-0007 决策 6）。
7. `daw.project` 升到 v4；顶层 `audioSources` 位于 `markers` 与 `tracks` 之间；clip 8 个新键在 `controlEvents` 之后总是写出；v1/v2/v3 自动迁移到 v4；`kProjectVersion = 4`；迁移提示 `to version 4`（ADR-0007 决策 7）。
8. MIDI 循环在 `buildRenderSnapshot` 展开（副本终点先截到周期末再截到窗口末；相对 tick `>= loopTicks` 不播放；`noteInstance` 顺序 k 升序 → 规范序）；音频 clip 每帧只依赖绝对样本位置（无状态）；`endTick` 与总帧数纳入 audio clip；音频 clip 不乘通道增益（ADR-0007 决策 8）。
9. 既有 37 个命令与 9 个查询 op 的输出除 clip 新字段外不变；`show`/`summary`/`showLine`/`session` 协议与 `help` 不变；SMF 导出跳过 audio clip（`ExportReport.skippedAudioClips`）；独立黑盒验收套件更新到 v0.8.0。


---

## 15. v0.9.0：效果与插件数据模型（2026-12-29 冻结）

本节描述 v0.9.0「效果与插件」对权威文档模型与引擎模型的增量：`Track` 增加有序的效果插入链、`Effect` 模型与 4 个内置效果的参数表与 DSP 定义、`daw.project` schema v5、5 个效果命令、Track JSON 输出增加 `effects`、`RenderSnapshot` 携带效果、`Renderer` 的每轨效果链渲染。第 8 节的 `Project`/`Track`/`Clip` 与第 9–12 节的引擎模型、第 13 节的 marker/v3、第 14 节的 v4 音频模型是输入与渲染核心；第 11 节的查询/命令入口模型按本节增量扩展（`CommandResult.affectedEffects`、Track JSON 增加 `effects`；不新增查询 op）。发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象不在本版本（ADR-0008 决策 1）。

### 15.0 对第 8、9、13、14 节冻结条款的修订（v0.9.0 起生效）

| 位置 | 原冻结原文 | v0.9.0 起 |
|---|---|---|
| 8.1 结构图 / 8.3 字段表（`Track` 块） | `Track` 只有 `id`/`name`/`channel`/`gain`/`pan`/`mute`/`solo`/`route`/`instrument`/`clips`/`automation` | `Track` 增加 `effects`（`Effect` 数组，顺序即插入链；15.1） |
| 8.4 ID 前缀 / 14.1 | `t`/`c`/`n`/`e`/`a`/`m`/`s` | 增加 `f`（`Effect`） |
| 8.4 JSON / 14.2 JSON v4 | `version` 为 4；Track 键序到 `instrument` 后是 `clips` | `daw.project` `version` 为 5；Track 键序 `id`、`name`、`channel`、`gain`、`pan`、`mute`、`solo`、`route`、`instrument`、`effects`、`clips`、`automation`，`effects` 总是写出（空时 `"effects": [],`）；v1–v4 可读并迁移（15.4） |
| 8.5 / 13.3 / 14.2 迁移 | 迁移到 v4，只写 v4；`version` 不是 1..4 报错 | 迁移到 v5，只写 v5；`version` 不是 1..5 报错 |
| 9.2 `RenderSnapshot` / `RenderTrack` | `RenderTrack` 到 `samplerSourceIndex` 为止 | `RenderTrack` 末尾增加 `effects`（`std::vector<core::Effect>`，拷贝）；`buildRenderSnapshot` 校验效果参数（15.5） |
| 9.5「renderBlock 规则」 | 逐 sample：… → 轨道按 `trackIndex` 升序求和写出 | 在求和之前增加「每轨效果链」（post-fader，15.5） |
| 9.3 `Voice`/`TrackMix` | 无效果 | 不修改；效果是轨道级后处理，独立于 voice 池 |

原文在第 8、9、12、13、14 节与 `docs/requirements.md` v0.2.0–v0.8.0 节保持不动（作为历史描述）；本节是 v0.9.0 起生效的增量定义，冲突处以本节为准。

### 15.1 `Effect` 模型与参数表

`EffectKind`（`core/include/daw/core/document.hpp`）：

| 枚举值 | JSON 字符串 | 中文说明 |
|---|---|---|
| `EffectKind::Eq` | `"eq"` | 三频段均衡（低架 + 峰值 + 高架） |
| `EffectKind::Compressor` | `"compressor"` | 立体声峰值压缩器 |
| `EffectKind::Delay` | `"delay"` | 立体声延迟 |
| `EffectKind::Reverb` | `"reverb"` | 立体声混响（Freeverb 风格） |

辅助函数 `effectKindName(EffectKind) -> std::string_view`（`"eq"`/`"compressor"`/`"delay"`/`"reverb"`）与 `parseEffectKind(std::string_view) -> std::optional<EffectKind>`（其他输入返回 `std::nullopt`）。

`EffectParameter` 与 `Effect`：

| 结构 | 字段（英文） | 中文说明 | 类型 | 默认值 | 约束 |
|---|---|---|---|---|---|
| `EffectParameter` | `name` | 参数名 | string | 必填 | 必须是所属 `kind` 参数表中的名字 |
| | `value` | 参数值 | double | `0.0` | 有限且在该参数范围内 |
| `Effect` | `id` | 效果 ID，格式 `f` + 序号 | string | 必填 | `IdKind::Effect = 'f'`，`f` 前缀 + 正整数、无前导零、全工程序号唯一、不复用；由 `Project.nextId` 分配 |
| | `kind` | 效果种类 | `EffectKind` | `Eq` | `eq`/`compressor`/`delay`/`reverb` |
| | `enabled` | 是否启用 | bool | `true` | `false` 时在链中旁路（输出等于输入，不更新状态） |
| | `parameters` | 参数表 | `std::vector<EffectParameter>` | 空（无效，校验要求完整） | 恰好包含该 `kind` 的全部参数名，按 `name` 字符串字典序严格升序 |

- `Track` 在 `automation` 之后追加 `std::vector<Effect> effects;`（带默认值；`Track.effects` 的数组顺序即插入链顺序，第 0 个最先处理；`sortProject` **不**排序 `effects`；既有 `Track{...}` 聚合初始化继续合法——`effects` 位置在最后）。
- 参数表是 `core` 的公开常量函数：`struct EffectParameterSpec { std::string_view name; double defaultValue; double minValue; double maxValue; };` 与 `const std::vector<EffectParameterSpec>& effectParameterSpecs(EffectKind kind);`（每个 kind 的列表按 `name` 字典序升序）。15.2 的表是该函数的权威内容。
- 校验（`validateProject`，路径 `/tracks/<ti>/effects/<ei>/...`；**唯一规范顺序**，FR-1 直接引用本节）：
  1. `checkId(effect.id, IdKind::Effect, base + "/id")`：空 ID `ID must not be empty`；非空但非法 `invalid ID '<id>'`；序号重复 `duplicate ID sequence in '<id>'`；共享全局 `nextId` 与 `maxSequence_`。
  2. 逐参数（`pi` 从 0 递增）的检查按下列顺序对每个参数做：先名字有效性（`name` 不在该 `kind` 参数表中，含空名 → `effect parameter '<name>' is not valid for <kind>`，`base + "/parameters/" + pi + "/name"`），再数值（`!std::isfinite(value)` → `effect parameter '<name>' must be finite`；否则 `value < min || value > max` → `effect parameter '<name>' out of range <min>..<max>`，`.../value`；`<min>`/`<max>` 用最短往返形式写出，如 `0..0.95`、`-18..18`、`0.1..10`）。
  3. 顺序与重复（`pi` 从 1 递增，在参数表为空的边界下不执行）：`parameters[pi].name == parameters[pi-1].name` → `effect parameter '<name>' is duplicated`（`base + "/parameters/" + pi`）；否则 `parameters[pi].name < parameters[pi-1].name` → `effect parameters must be sorted by name`（`base + "/parameters/" + pi`）。
  4. 缺失（按该 `kind` 参数表的 `name` 字典序逐个检查）：参数表中存在而 `parameters` 中没有的名字 → `effect parameter '<name>' is missing`（`base + "/parameters"`）。
  - `checkTrack` 内的位置：`effects` 排在 `instrument` 之后、`clips` 之前（与 Track JSON 键序一致）；`checkTrack` 顺序为 `checkId` → name → channel → gain/pan → route → instrument（含采样器源引用）→ `effects` → `clips` → `automation`。
  - `effects` 不要求按 ID 排序（链顺序即数组顺序）；`Track.effects` 可为空。
- 命令与查询：5 个效果命令（`docs/requirements.md` v0.9.0 FR-2）；`QueryJson::track`/`tracks` 输出 Track 的 `effects` 数组；`core::query` 不新增函数；`ProjectSummary` 不增加效果计数。

### 15.2 效果参数表（权威内容，与 `effectParameterSpecs` 一致）

| `kind` | `name` | 默认值 | 范围 | 含义 |
|---|---|---|---|---|
| `eq` | `highFreqHz` | 6000 | 1000..16000 | 高架中心频率（Hz） |
| `eq` | `highGainDb` | 0 | -18..18 | 高架增益（dB） |
| `eq` | `lowFreqHz` | 120 | 20..2000 | 低架中心频率（Hz） |
| `eq` | `lowGainDb` | 0 | -18..18 | 低架增益（dB） |
| `eq` | `midFreqHz` | 1000 | 100..10000 | 峰值中心频率（Hz） |
| `eq` | `midGainDb` | 0 | -18..18 | 峰值增益（dB） |
| `eq` | `midQ` | 0.70710678 | 0.1..10 | 峰值 Q（只影响峰值段） |
| `compressor` | `attackMs` | 10 | 0.1..1000 | 起音时间（毫秒） |
| `compressor` | `makeupGainDb` | 0 | 0..24 | 补偿增益（dB） |
| `compressor` | `ratio` | 4 | 1..20 | 压缩比（1 = 不压缩） |
| `compressor` | `releaseMs` | 100 | 1..5000 | 释放时间（毫秒） |
| `compressor` | `thresholdDb` | -18 | -60..0 | 阈值（dB） |
| `delay` | `delayMs` | 250 | 1..2000 | 延迟时间（毫秒） |
| `delay` | `feedback` | 0.3 | 0..0.95 | 反馈量 |
| `delay` | `mix` | 0.5 | 0..1 | 湿声比例（0 干声、1 湿声） |
| `reverb` | `damping` | 0.2 | 0..0.9 | 高频阻尼（comb 反馈低通系数） |
| `reverb` | `mix` | 0.33 | 0..1 | 湿声比例 |
| `reverb` | `roomSize` | 0.5 | 0..0.98 | 房间大小（comb 反馈基数） |
| `reverb` | `width` | 1.0 | 0..1 | 立体声宽度（1 全立体声、0 左右相同） |

### 15.3 四个内置效果的 DSP 定义（引擎口径）

所有效果零延迟（不引入输出延迟）；每声道独立处理（压缩器的增益由左右峰值共同决定、混响的 `wet` 跨声道混合是仅有的跨声道耦合）；状态初值全为 0，除非注明；全部用 `double` 运算，公式中每步按书写顺序求值；系数在 `Renderer::prepare` 中按 `Fs = RenderConfig.sampleRate` 计算一次。

**`eq`**：三个 RBJ biquad 串联：低架（`lowFreqHz`、`lowGainDb`）→ 峰值（`midFreqHz`、`midGainDb`、`midQ`）→ 高架（`highFreqHz`、`highGainDb`）。每段、每声道是直接 I 型：
```text
y[n] = b0·x[n] + b1·x[n−1] + b2·x[n−2] − a1·y[n−1] − a2·y[n−2]      // b0..a2 已除以 a0 归一化
```
三段各有自己的 `x1, x2, y1, y2`（初值 0），前一段的输出是后一段的输入。每段系数（`g = gainDb`、`f = freqHz`、`A = 10^(g/40)`、`w0 = 2π·f/Fs`、`c = cos(w0)`、`s = sin(w0)`；`alpha_shelf = s/2·√2`、`alpha_peak = s/(2·Q)`）：

```text
低架（Q = 1/√2，alpha = alpha_shelf，S = 1）：
  b0 = A·((A+1) − (A−1)·c + 2·√A·alpha)
  b1 = 2·A·((A−1) − (A+1)·c)
  b2 = A·((A+1) − (A−1)·c − 2·√A·alpha)
  a0 = (A+1) + (A−1)·c + 2·√A·alpha
  a1 = −2·((A−1) + (A+1)·c)
  a2 = (A+1) + (A−1)·c − 2·√A·alpha
高架：
  b0 = A·((A+1) + (A−1)·c + 2·√A·alpha)
  b1 = −2·A·((A−1) + (A+1)·c)
  b2 = A·((A+1) + (A−1)·c − 2·√A·alpha)
  a0 = (A+1) − (A−1)·c + 2·√A·alpha
  a1 = 2·((A−1) − (A+1)·c)
  a2 = (A+1) − (A−1)·c − 2·√A·alpha
峰值（Q = midQ，alpha = alpha_peak）：
  b0 = 1 + alpha·A
  b1 = −2·c
  b2 = 1 − alpha·A
  a0 = 1 + alpha/A
  a1 = −2·c
  a2 = 1 − alpha/A
归一化：b0 /= a0; b1 /= a0; b2 /= a0; a1 /= a0; a2 /= a0。
```
**恒等段规则**：`gainDb == 0`（`A == 1.0`）的段在 `prepare` 中按恒等段处理（`b0 = 1`、`b1 = b2 = a1 = a2 = 0`，`y = x`，不更新该段历史），避免直接 I 型递推在 `b1/a0 == a1/a0` 时因浮点结合顺序产生尾数级误差；三段全为恒等段时整条 EQ 精确旁通（输出逐位等于输入）。

**`compressor`**：状态只有每轨一个 `gainDb`（初值 0.0）。每采样点：
```text
peak = max(|xL|, |xR|)
peakDb = 20·log10(max(peak, 1e-9))
over = peakDb − thresholdDb
targetDb = (over > 0) ? −over·(1 − 1/ratio) : 0          // ratio == 1 时恒 0
coef = (targetDb < gainDb) ? attackCoef : releaseCoef
gainDb = targetDb + coef·(gainDb − targetDb)
g = 10^((gainDb + makeupGainDb)/20)
yL = xL·g;  yR = xR·g
attackCoef = exp(−1/(attackMs·0.001·Fs));  releaseCoef = exp(−1/(releaseMs·0.001·Fs))
```
（`targetDb < gainDb` 即需要更多衰减时用 `attackCoef`，否则用 `releaseCoef`。）

**`delay`**：每声道独立：环形缓冲 `buf[0..maxFrames−1]`（`maxFrames = max(1, ceil(2.0·Fs))`，初值全 0）、写指针 `w`（初值 0）、延迟帧数 `D = clamp(llround(delayMs·0.001·Fs), 1, maxFrames)`（参数上限 2000 ms 保证 `D ≤ maxFrames`）。每采样点（每声道用各自的 `x`、缓冲、`w`）：
```text
r = (w + maxFrames − D) % maxFrames
wet = buf[r]
y = (1 − mix)·x + mix·wet
buf[w] = x + feedback·wet
w = (w + 1) % maxFrames
```

**`reverb`**（Freeverb 风格）：每声道 4 个并联 comb 后接 2 个串联 allpass。
- comb 长度（帧）：`base = {1116, 1188, 1277, 1356}`，左声道 `L_i = max(1, floor(base_i·Fs/44100))`，右声道 `L_i = max(1, floor((base_i + 23)·Fs/44100))`；allpass 长度：`base = {556, 441}`，右声道同样 +23 帧。
- 每声道 4 个 comb 与 2 个 allpass 各有缓冲（初值全 0）、指针 `idx`（初值 0）；comb 另有低通状态 `store`（初值 0）。`damping` 直接作为 15.3 公式里的系数使用（不额外乘 Freeverb 原实现的 0.4 缩放）；缓冲元素为 `double`。
- 每采样点：
```text
inL = xL·0.015;  inR = xR·0.015
roomFeedback = 0.7 + 0.28·roomSize
// 每声道：4 个 comb 并联
sum = 0
for 每个 comb（长度 L，缓冲 buf，指针 idx，低通 store）:
    out = buf[idx]
    store = out·(1 − damping) + store·damping
    buf[idx] = in + store·roomFeedback
    idx = (idx + 1) % L
    sum += out
// 2 个 allpass 串联（长度 L，缓冲 buf，指针 idx）
signal = sum
for 每个 allpass:
    bufout = buf[idx]
    out = −signal + bufout
    buf[idx] = signal + bufout·0.5
    idx = (idx + 1) % L
    signal = out
wetL = 左声道的 signal;  wetR = 右声道的 signal
// width 混合
wet1 = width/2 + 0.5;  wet2 = (1 − width)/2
outL = wet1·wetL + wet2·wetR
outR = wet1·wetR + wet2·wetL
yL = (1 − mix)·xL + mix·outL
yR = (1 − mix)·xR + mix·outR
```

**旁路与链**：`enabled == false` 的效果不调用上述步骤、不更新其状态，输入原样传给下一个效果。每轨按 `effects` 数组顺序执行；`effects` 为空时 `(yL, yR) = (xL, xR)`。

**`prepare` 与 `locate`**：`prepare` 按 `Fs` 计算所有系数、按 `maxFrames` 与 reverb 长度表预分配缓冲并把全部状态置初值；`locate(frame)` 把所有效果状态复位到初值（等价于重建缓冲为 0、指针 0、`gainDb = 0`、`store = 0`、`idx = 0`）。`renderBlock` 不分配。

### 15.4 `daw.project` v5

在 v4（14.2 节）基础上只改 Track：

- Track 键序：`id`、`name`、`channel`、`gain`、`pan`、`mute`、`solo`、`route`、`instrument`、`effects`、`clips`、`automation`。
- `effects` 总是写出：空数组 `"effects": [],`；非空时每个效果一个对象（起始 8 空格缩进，字段 10 空格缩进，`parameters` 元素 12 空格缩进）：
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
  `value` 用 `formatNumber`（最短往返）；`enabled` 写 `true`/`false`；`kind` 写 `"eq"`/`"compressor"`/`"delay"`/`"reverb"`；参数按 `name` 字典序。
- 解析（v5）：Track 的 `effects` 可省略（空）；存在时必须为数组（`tracks[<ti>].effects must be an array`），元素必须为对象（`tracks[<ti>].effects[<ei>] must be an object`），元素字段 `id`/`kind`/`enabled`/`parameters` 必填：`id` 字符串（`...effects[<ei>].id must be a string`，缺失同）；`kind` 字符串且为四个枚举之一（非字符串报 `...effects[<ei>].kind must be a string`；字符串但不在四个枚举中报 `...effects[<ei>].kind is not a known effect kind: <kind>`）；`enabled` 布尔（`...enabled must be a boolean`）；`parameters` 数组（`...parameters must be an array`），元素对象（`...parameters[<pi>] must be an object`）、`name` 字符串（`...parameters[<pi>].name must be a string`，缺失同）、`value` 有限数（`...parameters[<pi>].value must be a number` / `must be a finite number`）；未知字段忽略；全部读入后统一 `validateProject` 校验（参数集合/顺序/范围、ID）。
- 解析（v1–v4）：Track 不解析 `effects`（旧文档中若出现 `effects` 按未知字段丢弃、迁移后为空数组）；其余按各版本原规则；v2/v3/v4 各自的解析路径在末尾调用一次 `validateProject`（v1 走 `migrateV1` 后校验）。
- 加载器分支：`version == 5` → `parseV5`（`sourceVersion = 5`）；`version == 4` → `parseV4`（`sourceVersion = 4`，Track 无 `effects`）；`version == 3/2/1` → 既有分支（`sourceVersion = 3/2/1`）；其他 → `unsupported version N`。只写 v5。
- `kProjectVersion = 5`、`ProjectJson::kVersion = 5`；`LoadResult::sourceVersion` 为读入的 `version`（1..5）；CLI 迁移提示 `note: migrated project from version <sourceVersion> to version 5`。

v5 例子（Track 节选，`nextId = 14`）：一首轨道带一个 `eq`（`f12`）与一个 `delay`（`f13`）：

```json
    {
      "id": "t1",
      "name": "Piano",
      "channel": 0,
      "gain": 1.0,
      "pan": 0.0,
      "mute": false,
      "solo": false,
      "route": "master",
      "instrument": { "id": "builtin.synth", "preset": "default" },
      "effects": [
        {
          "id": "f12",
          "kind": "eq",
          "enabled": true,
          "parameters": [
            { "name": "highFreqHz", "value": 6000.0 },
            { "name": "highGainDb", "value": 0.0 },
            { "name": "lowFreqHz", "value": 120.0 },
            { "name": "lowGainDb", "value": 3.0 },
            { "name": "midFreqHz", "value": 1000.0 },
            { "name": "midGainDb", "value": 0.0 },
            { "name": "midQ", "value": 0.9 }
          ]
        },
        {
          "id": "f13",
          "kind": "delay",
          "enabled": false,
          "parameters": [
            { "name": "delayMs", "value": 250.0 },
            { "name": "feedback", "value": 0.3 },
            { "name": "mix", "value": 0.5 }
          ]
        }
      ],
      "clips": [],
      "automation": []
    }
```

### 15.5 `RenderSnapshot` 与 `Renderer` 的效果模型

- `RenderTrack` 末尾追加 `std::vector<core::Effect> effects;`（在 `samplerSourceIndex` 之后；`operator==` 仍 `= default`）。
- `buildRenderSnapshot`（两个重载）：把 `track.effects` 按原顺序拷贝进 `RenderTrack.effects`；对每个效果按 15.1 的规则校验，错误消息只有两条：参数名无效/重复/未排序/缺失 → `std::invalid_argument("render snapshot: effect '<id>' has invalid parameters")`（ID 仅用于消息，不校验 ID 格式）；值非有限**或**越界 → `std::invalid_argument("render snapshot: effect '<id>' parameter '<name>' is out of range")`（**非有限值在引擎层同样报 `out of range`**，与 `validateProject` 的 `must be finite` 不同；引擎只定义这两条消息）。检查顺序：按 `tracks` 顺序 → 每轨 `effects` 顺序 → 每效果按 15.1 的第 2 步顺序（逐参数先名字后数值）→ 第 3 步（重复/未排序）→ 第 4 步（缺失），即 15.1 的 2→3→4 步；遇到第一条错误立即抛出。校验放在既有轨道校验（gain/pan/instrument）之后、该轨 `clips` 展开之前（与 `checkTrack` 顺序一致）。
- `Renderer::prepare` 校验（`std::invalid_argument`，失败保留旧的 prepared 状态）：对每个 `RenderTrack.effects` 的效果重复 15.1 的 2→3→4 步校验，消息前缀为 `RenderSnapshot: `：`RenderSnapshot: effect '<id>' has invalid parameters`（名字无效/重复/未排序/缺失）、`RenderSnapshot: effect '<id>' parameter '<name>' is out of range`（非有限或越界，同 15.5 的约定）、`RenderSnapshot: effect '<id>' has unknown kind`（`static_cast<int>(kind)` 不在 0..3 时，仅手构快照可能触发）。效果校验放在既有音频校验（`audioClips`/`audioSources`/`samplerSourceIndex`/clip 字段与 gain）**之后**、任何状态修改之前。系数与缓冲在 `prepare` 中构建（15.3），`renderBlock` 不分配；缓冲元素类型为 `double`（与 15.3 的 double 运算一致）；新效果状态在 `prepare` 中全部构建成功后才提交（失败保留旧的 prepared 状态）。
- `renderBlock` 逐采样点（在 v0.8.0 ①–⑥ 之后）：⑦ 每轨效果链：对 `t = 0..tracks−1` 升序，`(L, R) = (trackLeft_[t], trackRight_[t])`，按 `RenderTrack.effects` 顺序执行 15.3 的状态机（`enabled == false` 旁路不更新状态），结果写回 `(trackLeft_[t], trackRight_[t])` → ⑧ 按 `trackIndex` 升序求和写出 master（与 v0.8.0 相同）。无效果轨道的值不变。
- `totalFrames`：不加效果尾音（与 v0.8.0 相同）。
- `locate(frame)`：既有清 voice、恢复通道状态之外，把全部效果状态复位到初值（15.3）。
- `PlaybackSession`：`RenderProgram` 使用同一 `Renderer`；`updateSnapshot` 后新程序 `locate(position)`（效果状态为初值）；循环回绕 `locate(loop.startFrame)` 同样复位；无循环/节拍器/定位时流式与 `renderOffline` 逐样本一致。
- 无效果工程（所有 `RenderTrack.effects` 为空）：输出与 v0.8.0 逐字节一致。

### 15.6 不变量与边界

- 效果链按 `tracks` 顺序、`effects` 数组顺序处理；`effects` 不被 `sortProject` 排序；`f` ID 与其它对象共享全局 `nextId`，undo/redo 不回退。
- 效果作用于轨道 post-fader 信号（含轨道 gain/pan/automation 与通道增益），在 master 求和之前；效果输出不再乘任何增益。
- `enabled == false` 的效果不更新任何状态（旁路）；`audible == false` 的轨道输入为 0 时效果状态按 0 输入推进（压缩器 `gainDb` 向 0 释放、延迟/混响缓冲被 0 填充）。
- 参数在 `prepare` 时固定；效果参数不参与 automation；效果无尾音延长；四种效果均零延迟。
- `show` 行、`get_project_summary`、`session` 行协议与 `help` 不变；`QueryJson::summary`/`showLine` 字段不变；Track JSON 的 `effects` 出现在 `instrument` 与 `clips` 之间；查询 op 仍 10 个，命令 op 47 个。
- 既有 42 个命令与 10 个查询 op 的行为除 Track JSON 增加 `effects` 外不变；无效果工程输出与 v0.8.0 逐字节一致。

### 15.7 例子

工程：120 BPM、PPQ 960、48 kHz（每 tick 25 帧）；轨道 `t1` gain 1.0、pan 0、instrument `builtin.synth/default`；素材为一个音符（pitch 60，vel 100，0..480 tick）或直接给 `renderBlock` 的输入。

- **delay**：`delayMs 10`（`D = llround(0.010 × 48000) = 480` 帧）、`feedback 0.5`、`mix 1.0`。输入为单位冲激（第 0 帧 `xL = xR = 1`，其余 0）：第 0 帧 `wet = buf[(0 + maxFrames − 480) % maxFrames] = 0` → 输出 0，`buf[0] = 1 + 0.5·0 = 1`；第 480 帧 `wet = buf[0] = 1` → 输出 1，`buf[480] = 0 + 0.5·1 = 0.5`；第 960 帧 `wet = buf[480] = 0.5` → 输出 0.5，`buf[960] = 0.25`；第 1440 帧输出 0.25，…… 即每隔 480 帧幅度按 `0.5^k` 衰减（1, 0.5, 0.25, 0.125, …）。`mix = 0` 时输出等于输入（干声）。
- **compressor**：恒定输入 `xL = xR = 0.5`（`peakDb = 20·log10(0.5) = −6.02060`）、`thresholdDb −18`、`ratio 4`、`makeupGainDb 0`：`over = 11.97940`、`targetDb = −11.97940·(1 − 0.25) = −8.98455 dB`；稳态 `gainDb → −8.98455`，增益 `g = 10^(−8.98455/20) ≈ 0.355445`，稳态输出 `0.5·g ≈ 0.17772`（测试容差 ±1e-4）。第 1 帧（`gainDb` 初值 0）：`gainDb = targetDb + attackCoef·(0 − targetDb)`，例如 `attackMs 10`、`Fs 48000` 时 `attackCoef = exp(−1/480) ≈ 0.99792`。
- **eq**：`lowGainDb = 6`、其余 0：对 120 Hz 以下信号有约 +6 dB 提升（稳态正弦幅度测试，容差按实现公式的逐样本参考）；`lowGainDb = midGainDb = highGainDb = 0` 时输出逐样本等于输入。
- **reverb**：`roomSize 0.5` → `roomFeedback = 0.7 + 0.28·0.5 = 0.84`；`damping 0`；`mix 1`；`width 1`（`wet1 = 1`、`wet2 = 0`）。48 kHz 下左声道 comb 长度 `floor(1116·48000/44100) = 1214`、`floor(1188·48000/44100) = 1293`、`floor(1277·48000/44100) = 1389`、`floor(1356·48000/44100) = 1475`；allpass `floor(556·48000/44100) = 605`、`floor(441·48000/44100) = 480`；右声道各加 `floor(23·48000/44100) = 25` 帧（`1239/1318/1414/1500`、`630/505`）。allpass 的输出为 `out = −in + bufout`，输入有直通项，因此左声道首个非零输出出现在第 **1214** 帧（最短 comb 延迟处，值为 `0.015 × 0.84` 经 allpass 直通路径处理后的结果，按 15.3 逐行模拟），不是各延迟之和；测试以 15.3 的逐行参考实现断言首个非零帧与逐帧数值。
- **链**：`delay`（`mix 1`、`delayMs 10`）→ `compressor`（`thresholdDb -60`、`ratio 20`、`attackMs 0.1`、`releaseMs 1`、`makeupGainDb 0`）：压缩器的输入是延迟器输出（下降沿与回声都被压缩），与反序不同。

### 15.8 已确认的设计点（2026-12-29 冻结）

1. v0.9.0 只做内置效果（`eq`/`compressor`/`delay`/`reverb`）+ 每轨插入链 + `daw.project` v5 + 渲染；发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象推迟到 v0.10.0（ADR-0008 决策 1）。
2. `Effect { id, kind, enabled, parameters }`，`parameters` 是 `{ name, value }` 表，每种 `kind` 有固定参数表（名称、默认值、范围见 15.2），按 `name` 字典序严格升序、完整、无重复；`f` 前缀 ID；`Track.effects` 顺序即链顺序、不排序（ADR-0008 决策 2）。
3. `daw.project` 升到 v5：Track 在 `instrument` 与 `clips` 之间增加 `effects`（空时 `"effects": [],`，总是写出）；v1–v4 自动迁移到 v5（Track 无 `effects`，旧 `effects` 字段丢弃）；只写 v5；`kProjectVersion = 5`；迁移提示 `to version 5`（ADR-0008 决策 3）。
4. 效果链位于轨道 post-fader 之后、master 求和之前；无效果轨道恒等；无效果工程与 v0.8.0 逐字节一致（ADR-0008 决策 4）。
5. 四个效果零延迟、无参数 automation、尾音不延长 `totalFrames`；状态在 `prepare` 初始化、`locate`/循环回绕/快照切换复位到初值；公式按 15.3 逐行（ADR-0008 决策 5）。
6. `buildRenderSnapshot` 与 `Renderer::prepare` 双层校验（`render snapshot: effect '<id>' has invalid parameters` / `... parameter '<name>' is out of range`；`RenderSnapshot: ...` 前缀 + `has unknown kind`）；引擎只拷贝效果进快照（ADR-0008 决策 6）。
7. 5 个命令（`add_effect`/`remove_effect`/`set_effect_enabled`/`set_effect_param`/`move_effect`）、`CommandResult.affectedEffects`、命令 JSON 47 个 op；不新增查询 op（Track JSON 增加 `effects`）；`show`/`summary`/`session` 协议与 `help` 不变（ADR-0008 决策 7）。
8. 既有测试只允许因 schema v5、迁移提示、Track JSON 增加 `effects`、未知版本 5→6 而更新；独立黑盒验收套件更新到 v0.9.0。

---

## 16. v0.9.1：审计修复数据模型（2026-12-30 冻结）

本节是 v0.9.1「审计修复」对已冻结文档的第 8、9、10、11、14、15 节的修订。v0.9.1 不改 `Project`、`Clip`、`Effect` 等任何数据结构，不改 `daw.project` schema（仍为 v5）、命令 JSON（仍 47 个 op）与查询 op（仍 10 个）；只修正 6 处实现与冻结文档不一致之处（来源：GitHub issue #111）：`PlaybackSession` 状态发布内存序、`Renderer::prepare` 强异常安全、`automation` lane 唯一性（8.4 补规格并同步实现）、文件读写的目录路径（首次写入目录规则）、`WavWriter` 的 `sampleRate` 上限、CLI `play` 对设备退出的观察。issue #111 其余条目的回应见 `docs/requirements.md` v0.9.1 节的逐条回应表与 `docs/decisions/0009-audit-fix-decisions.md`。

### 16.0 对第 8、9、10、11、14、15 节冻结条款的修订（v0.9.1 起生效）

| 位置 | 原冻结条款 | v0.9.1 起 |
|---|---|---|
| 8.4「v2 校验规则」中 `automation` 排序条款 | 「`automation` 按 `parameter` 升序」 | 「`automation` 按 `parameter` 严格升序（同一轨道中每个 `parameter` 至多一条 lane）」；新增错误 `automation parameter '<parameter>' is duplicated`（16.3） |
| 9.3 `Renderer::prepare` 的抛错语义 | 只在 `renderer.hpp` 注释写「any throw leaves the previous prepared state untouched」 | 提升为数据模型条款：任何抛错（含 `std::bad_alloc`）后保持调用前的 prepared 状态（16.2） |
| 9.4 `WavWriter` 校验 | `bitsPerSample != 16`、`channels != 2`、`sampleRate <= 0`、RIFF chunk size 溢出 | 增加 `sampleRate > 0x3FFFFFFF` 抛 `std::invalid_argument("WavWriter: sampleRate exceeds 32-bit byteRate limit")`（16.5） |
| 9.4 / 11.5 / 14.4 文件读写路径 | 仅 14.4 规定 `WavReader::readFile` 打不开报 `WAV: cannot open file: <path>`；其余入口未规定目录目标 | 所有文件读取入口对已存在的目录路径报与「不存在」相同的 `cannot open file: <path>`；写出入口对目录目标报错且保留目录（16.4；`WavWriter::save` 的既有行为保留） |
| 10.4 会话原子量的内存序 | 只规定控制线程 `release`、音频线程 `exchange(acq_rel)` 取走请求；音频线程对状态原子的 store 未写内存序 | 音频线程对 `playing_`/`finished_`/`positionFrames_`/`totalFrames_` 的每次 store 必须是 `release`，与控制线程 getter 的 `acquire` 配对（16.1） |
| 10.2 / 10.4 的 COM 约束 | 未规定 | 设备对象必须在 MTA（`COINIT_MULTITHREADED`）控制线程创建与调用；STA 控制线程（未来 UI）不在支持范围（16.6 说明；不改 WASAPI 实现） |
| v0.4.0 FR-8 CLI `play` 结束路径 | 「三条结束路径（`--seconds` 到时、播完、Ctrl+C）都先 `device.stop()` 再销毁会话与设备，退出码 0」 | 增加第 4 条：设备线程先退出（`device->running()` 变为 false）时也停止会话与设备并返回 0；新增可测试入口 `daw::cli::runPlay`（16.6） |

原文在第 8、9、10、11、14、15 节保持不动（作为历史描述）；本节是 v0.9.1 起生效的增量定义，冲突处以本节为准。

### 16.1 `PlaybackSession` 状态发布的内存序（10.4 修订）

10.4 的会话原子状态表与「内存序记号」段补充如下规则（实现见 `engine/src/playback.cpp`）：

- 音频线程（`render`）与构造函数对 **`playing_`、`finished_`、`positionFrames_`、`totalFrames_`** 的每一次 `.store` 都使用 `std::memory_order_release`；控制线程的 `playing()`、`finished()`、`positionFrames()`、`totalFrames()` 保持 `std::memory_order_acquire`。
- 因此控制线程读到 `finished() == true`（或在同一线程先前读到过任意一个状态的 acquire 读）后，读到的是与该次 `render` 写入配对的 `positionFrames_` 值；ARM64 等弱内存序目标上不再依赖未定义顺序的普通原子读。
- 构造函数的 `totalFrames_` 初值写入同样用 `release`（与后续 `acquire` 读配对；对象构造完成后才发布给其他线程，不依赖该配对也成立，写 `release` 只为统一规则）。
- `sampleRate_` 构造后不再写，保持 `relaxed`。请求标志 `playRequested_`/`stopRequested_`/`locateRequest_`/`metronomeResetRequest_`、`pending_`、`retiredHead_`、循环与节拍器开关的既有内存序不变（10.4 与 ADR-0003 决策 5）。
- 10.4 关于 `setLoop`/`clearLoop` 三原子量可能被读到混合区间的文字**不变**（已明确为「允许的、下一个块边界自愈」）。
- 可观察行为不变：本次修订只改内存序，不改任何数值、位置、输出或状态转换。

### 16.2 `Renderer::prepare` 强异常安全（9.3 修订）

`Renderer::prepare(const RenderConfig& config)`（`engine/include/daw/engine/renderer.hpp`）的异常保证提升为数据模型条款：

- **保证**：`prepare` 抛任何异常（`std::invalid_argument`、`std::bad_alloc` 或 `TempoMap` 构造抛错）之后，`Renderer` 的全部已准备状态与调用前完全相同：`prepare` 成功过则保持上一次成功的 prepared 状态（`positionFrames()`、`totalFrames()`、`renderBlock()` 的行为与输出、`locate`/`frameForTick` 均按旧状态），此前从未成功 prepare 则保持「未准备」（`frameForTick` 仍抛 `std::logic_error`、`totalFrames() == 0`、`renderBlock` 返回 0、`positionFrames() == 0`、`ignoredNoteOns() == 0`）。
- **实现方式**：`prepare` 内所有可能抛出的步骤（配置校验、事件/音频/效果校验、构造 `TempoMap`、构建 `TrackVoiceParams`/`TrackMix`、`PreparedAudioClip` 表、`EffectProcessor` 表、`scheduled_` 及其兜底合成事件与排序、`totalFrames_` 计算、pedal/gain/bend 点表、`trackLeft_`/`trackRight_` 分配、`tempoMap_` 拷贝）先在局部变量中完成；全部成功后再以不抛出的移动/交换/赋值一次性写入 `Impl`。旧的「先改 `impl` 再分配」的提交顺序废弃。
- 校验顺序、校验消息、`prepare` 成功后的行为与输出与 v0.9.0 逐字节一致；公开 API 不变。
- 测试支持：`tests/allocation_hook.hpp` 提供分配失败注入（`failAllocationsAfter(std::size_t allowed)` / `clearAllocationFailure()`），仅测试使用；`tests/engine/renderer_prepare_exception_test.cpp` 对每个分配点逐一注入验证本条款（见 `docs/requirements.md` v0.9.1 FR-2）。

### 16.3 `automation` lane 唯一性（8.4 修订）

- 同一轨道内，每个 `parameter`（当前允许值为 `gain`、`pan`）至多一条 `AutomationLane`；`automation` 数组按 `parameter` **严格升序**（`gain` 在 `pan` 之前）。
- `validateProject`（`core/src/document.cpp` 的 `Validator::checkTrack`）对轨道 `automation` 的检查（路径 `/tracks/<ti>/automation/<ai>`，`<ti>` 为轨道下标、`<ai>` 为 lane 下标，均从 0 起，与 JSON 数组下标一致）：
  - `lane.parameter == track.automation[ai - 1].parameter` → 新增错误 **`automation parameter '<parameter>' is duplicated`**（路径 `/tracks/<ti>/automation/<ai>`；`<parameter>` 为该重复的参数名）；
  - 否则 `lane.parameter < track.automation[ai - 1].parameter` → 既有错误 `automation must be sorted by parameter`（路径 `/tracks/<ti>/automation/<ai>`）；
  - 两项检查仍在 `checkAutomationLane(lane, laneBase)` 之前；`checkAutomationLane` 自身不变。
- 依据：8.4 只写「`automation` 按 `parameter` 升序」，未区分重复；而命令 `add_automation_points`/`set_automation_point`/`remove_automation_lane` 按 `parameter` 查找/删除 lane（`core/src/commands.cpp`）、`core::findAutomationLane` 返回首条（`core/src/query.cpp`）、`Renderer::makeTrackMix` 对同名 parameter 后条覆盖前条（`engine/src/renderer.cpp`）——同 `parameter` 多 lane 时三者行为不一致。本版补规格为「每 parameter 至多一条、严格升序」。`sortAutomation`/`automationLaneLess` 不变。
- 影响：`daw.project` 的 v1–v5 全部经 `validateProject`，重复 lane 的文档在读取时被拒绝（错误进入 `validateProject` 的错误列表首条或经 `ProjectJsonError` 报告）。

### 16.4 文件读写的目录路径（9.4 / 11.5 / 14.4 修订；首次写入）

规则：当显式给出的文件路径是一个已存在的目录时：

- **读取**（`ProjectJson::loadFile`、`CommandJson::loadFile`、`SmfReader::readFile`、CLI `query` 读查询文件）在打开文件之前用 `std::filesystem::is_directory(path, ec)` 检查，为真则报与「文件不存在」相同的消息：
  - `ProjectJsonError`：`Project JSON: cannot open file: <path>`；
  - `CommandJsonError`：`Command JSON: cannot open file: <path>`；
  - `SmfParseError`：`SMF: cannot open file: <path>`；
  - CLI `query`：`error: cannot open file: <path>`（`docs/data-models.md` 11.5 既有消息，不带前缀）。
  - 用途：Linux 的 `std::ifstream` 打开目录会成功、读到空内容并报解析错误；统一检查后两平台报同一条 `cannot open file` 消息（与 `io::WavReader::readFile` 的既有规则一致：14.4「打不开报 `WAV: cannot open file: <path>`」）。
- **写出**（`ProjectJson::save`、CLI `writeBytesAtomically` 即 `json2midi` 输出）在创建 `.tmp` 临时文件之前用 `is_directory(path, ec)` 检查，为真则：
  - `ProjectJson::save` 抛 `ProjectJsonError("Project JSON: output path is a directory: <path>")`；
  - CLI `writeBytesAtomically` 抛 `std::runtime_error("output path is a directory: <path>")`（顶层 CLI 输出 `error: output path is a directory: <path>`、退出码 1）；
  - 两种情况下目录保持原样（不创建 `.tmp`、不调用 `remove(path)`、不删除/改写目录内容）。
  - 用途：`std::filesystem::remove(path)` 在目标为空目录时会把目录删掉（Windows 替换失败后的清理路径）。`WavWriter::save` 在 v0.3.0 实现时已选择保留目录并报 `WavWriter: output path is a directory: <path>`（`io/src/wav_writer.cpp`，此前未写入冻结文档），`ProjectJson::save` 与 CLI 原子写没有同样的保护；本节把该规则推广到其余入口。
- `WavWriter::save` 的目录行为与消息（`output path is a directory: <path>`，`std::runtime_error`）**不变**；`WavReader::readFile` 的目录行为（`WAV: cannot open file: <path>`）**不变**。
- 其他 IO 失败（父目录不存在、无权限等）的既有消息不变。三处原子写/读取实现保持独立（本次不重构为公共 helper，只统一行为）。

### 16.5 `WavWriter` 的 `sampleRate` 上限（9.4 修订）

- 9.4 `WavWriter` 校验补一项：`sampleRate > 0x3FFFFFFF` 抛 `std::invalid_argument("WavWriter: sampleRate exceeds 32-bit byteRate limit")`。原因：WAV `fmt ` 块的 `byteRate` 是 32 位字段，`byteRate = sampleRate × channels × 2`（`channels == 2` 时 `sampleRate × 4`），`sampleRate > 0x3FFFFFFF` 时该乘积在 `uint32_t` 中回绕，写出的 `byteRate` 与 9.4 公式不符。
- 校验顺序（`io/src/wav_writer.cpp` 的 `validate`）：`bitsPerSample != 16` → `channels != 2` → `sampleRate <= 0` → `sampleRate > 0x3FFFFFFF` → `frameCount` 溢出检查；仍全部在读取 `interleaved` 缓冲之前（`frameCount == 0` 不解引用）。
- 边界：`sampleRate == 0x3FFFFFFF` 合法（`byteRate = 0xFFFFFFFC`）。`sampleRate` 合法范围内的既有输出逐字节不变。

### 16.6 CLI `play` 的设备退出与 `runPlay` 入口（10.2 / v0.4.0 FR-8 修订）

- `docs/data-models.md` 10.2：`running()` 在设备线程因错误退出（如 `AUDCLNT_E_DEVICE_INVALIDATED`）后为 false。CLI `play` 的等待循环条件为 `!session.finished() && gStopRequested == 0 && device->running()`；因设备线程先退出（`running()` 变为 false）离开循环时，仍执行 `session.stop()` 与 `device->stop()`，恢复信号处理并返回退出码 0（与播完路径相同；不额外打印错误）。
- 可测试入口（`cli/cli_app.hpp` 声明）：`int daw::cli::runPlay(const std::filesystem::path& projectPath, bool hasSeconds, double seconds, AudioDeviceFactory deviceFactory);`。行为等价于顶层 `play <project.json> [--seconds N]` 参数解析后的流程：加载工程（输出迁移提示）→ 读被引用音频源（相对工程文件目录）→ `buildRenderSnapshot` → `device = deviceFactory()`（返回空指针时输出 `error: audio device factory returned null` 返回 1）→ 读取设备 `info()` → `RenderConfig` 与 `PlaybackSession` → `device->start` → `session.play` → stdout 两行 `device:`/`playback:` 摘要 → 等待循环 → 停止 → 返回 0。任何一步抛异常时在 `runPlay` 内捕获并输出 `error: <message>` 到 `std::cerr`、返回 1（不输出 `device:`/`playback:` 行，已创建设备时先 `device->stop()` 再销毁，与 `playProject` 既有规则一致）。`run()` 的 `play` 分支在参数解析成功后调用 `runPlay(路径, hasSeconds, seconds, &daw::platform::createDefaultAudioDevice)`；命令行语法、摘要行与既有三条结束路径不变。
- COM 约束记录（不改 WASAPI 实现）：`platform` 的 WASAPI 设备对象必须在 MTA（`COINIT_MULTITHREADED`）控制线程创建并调用 `start`/`stop`；设备线程自身也以 MTA 初始化 COM。当前 CLI 主线程为 MTA，满足该约束；STA 控制线程（未来 UI）不在支持范围，需要时另行设计。
- `10.5` `ClickTrack`、循环、节拍器、快照切换规则不变。

### 16.7 issue #111 回应索引

issue #111 各条的逐条结论见 `docs/requirements.md` v0.9.1 节「对 issue #111 各条的回应」表（已修复：P0-2、P0-4b、P1-1、P1-4（补规格）、P1-5（读侧契约违背、写侧补规格）、P1-9，对应 FR-1..FR-6；已解决：README v4 笔误；未实现：P1-2 `Waveform` 非正弦波形；设计：P0-1、P0-3、P0-4a、P0-4c、P1-3、P1-6a、P1-6b、P1-7、P1-8a、P1-8b、P1-8c、P2 多变速时长、P2 fadeOut 末帧、P2 SMF 同 tick 顺序、P2 CI；规格缺口：P2 split/merge 与循环 clip、P2 SMF 导出的窗口/循环；工程建议：性能、LICENSE）。决策记录见 `docs/decisions/0009-audit-fix-decisions.md`。

### 16.8 已确认的设计点（2026-12-30 冻结）

1. v0.9.1 只修「实现与冻结文档不一致」的 6 项（FR-1..FR-6），不改数据结构、schema、命令/查询接口、正常输入的输出；issue #111 的其余条目保持原设计或另行立项（ADR-0009 决策 1）。
2. `PlaybackSession` 音频线程对 `playing_`/`finished_`/`positionFrames_`/`totalFrames_` 的写入为 `release`、getter 为 `acquire`；循环区间的三个独立原子量与混合区间读取保留（10.4 已明示允许）（ADR-0009 决策 2）。
3. `Renderer::prepare` 局部构建、成功后一次提交；任何抛错保留旧的 prepared 状态或未准备状态；公开 API 不变，测试通过分配失败注入逐点验证（ADR-0009 决策 3）。
4. 同一轨道每个 `parameter` 至多一条 `automation` lane；`validateProject` 用严格升序并新增 `automation parameter '<parameter>' is duplicated at /tracks/<ti>/automation/<ai>`（8.4 补规格 + 同步实现；ADR-0009 决策 4）。
5. 显式目录路径：读取入口报 `cannot open file: <path>`（各前缀同现有）；写出入口报 `output path is a directory: <path>` 并保留目录、不创建 `.tmp`；不改其他 IO 失败消息，不重构原子写/读实现（ADR-0009 决策 5）。
6. `WavWriter` 要求 `sampleRate <= 0x3FFFFFFF`（超出抛 `WavWriter: sampleRate exceeds 32-bit byteRate limit`）；校验顺序在 `sampleRate <= 0` 之后、`frameCount` 溢出检查之前（ADR-0009 决策 5）。
7. CLI `play` 等待循环观察 `device->running()`，设备线程退出按播完路径返回 0；新增 `daw::cli::runPlay` 测试入口；WASAPI COM 约束写进文档但不改实现（ADR-0009 决策 6）。
---

## 17. v0.9.2：测试反馈修复数据模型（2026-12-31 冻结）

本节是 v0.9.2「测试反馈修复」（来源：GitHub issue #128，基于 v0.9.1 `d8174ff` 的 16 项测试反馈）对已冻结文档的第 1、3、8、9、12、13、14、15 节与第 16 节的修订。v0.9.2 不改 `Project`、`Clip`、`Effect` 等数据结构，不改 `daw.project` schema（仍为 v5）、命令 JSON（仍 47 个 op）与查询 op（仍 10 个）。12 项为契约违背或先补规格再修的问题（`docs/requirements.md` v0.9.2 FR-1..FR-12），4 项为冻结设计取舍或只补文档约束的问题（17.13）。issue #128 各条回应见 `docs/requirements.md` v0.9.2 节表格与 `docs/decisions/0010-test-feedback-fix-decisions.md`。

### 17.0 对已冻结条款的修订（v0.9.2 起生效）

| 位置 | 原冻结条款 | v0.9.2 起 |
|---|---|---|
| 16.4 写出目录规则（`ProjectJson::save`/`writeBytesAtomically`/`WavWriter::save`） | 在创建 `.tmp` 之前检查 `is_directory`；三处各自实现 | 三处统一：先查目录（三处都在创建临时文件前），再以独占创建方式写唯一临时文件（17.1）；`WavWriter::save` 也改为创建临时文件前检查目录（不再在 `rename` 失败后检查） |
| 3.3 / v0.1.0 FR-3 原子写 | 「先写临时文件再原子替换」 | 临时文件名必须唯一且独占创建（`<目标文件名>.<N>.tmp`，`N` 从 1 递增，Windows `_wfopen(..., L"wbx")`、其他平台 `std::fopen(..., "wbx")`；`std::filesystem::path` 拼接临时路径），只清理本次创建的文件；替换不先删除旧目标（17.1） |
| 14.3 相对路径基准（`audioSources[].path`） | 「相对路径相对工程 JSON 文件目录解析」 | 补：`edit` 与 `session save` 跨目录另存时，落盘的 `path` 重算为相对新输出目录的路径（绝对路径不变、同目录不改、基准为原工程文件目录）（17.2） |
| 1.5 `FF 03` Track Name / v0.1.0 FR-2 轨道名 | 「文本，放进 `SmfTrack.name`」；无名字用 `"Track N"` | `SmfReader` 仍保留原始字节；`importSmf` 对非法 UTF-8 轨道名替换为默认名 `Track <N>` 并写 warning `SMF track <N>: non-UTF-8 track name replaced with "Track <N>"`（17.3） |
| `editor.hpp` 事务语义 / NFR-6 | 「任何命令失败 leave project, version and both stacks untouched」 | 扩展到历史栈分配失败：`executeBatch`/`undo`/`redo` 任何抛出（含 `std::bad_alloc`）后状态完全不变；先完成可抛的历史存储再提交（17.4） |
| 8.3/8.4 `nextId` 上限 | 「上限 `0xFFFFFFFF`（序号耗尽时分配失败）」「`nextId` 在 `1..0xFFFFFFFF` 且大于所有已有序号」 | 明确：最大可分配序号为 `0xFFFFFFFE`；`nextId == 0xFFFFFFFF` 时 `allocateId` 抛 `std::out_of_range("ID sequence exhausted")` 且不改 `nextId`；`nextId == 0xFFFFFFFF` 的工程合法、可保存（17.5） |
| 3.3 JSON 读取 / 11.1 命令查询 JSON 读取 | 未规定原始 NUL 字节 | 三个 JSON 入口在解析前发现原始 `0x00` 字节 → 各层报 `<前缀> invalid JSON: raw NUL byte in input`；字符串内 `\u0000` 转义与末尾空白合法（17.6） |
| 15.2/15.3 `eq` 频段频率 | 静态参数表范围（`lowFreqHz` 20..2000、`midFreqHz` 100..10000、`highFreqHz` 1000..16000），未与采样率关联 | `EffectProcessor::prepare` 对 `eq` 的每个非恒等频段要求 `freqHz < sampleRate/2`，否则抛 `std::invalid_argument(prefix + "effect '<id>' parameter '<name>' is out of range for sampleRate")`（按 low → mid → high 首个违规项）；恒等段不检查（17.7） |
| 8.6 导入片段 `lengthTicks` | 「内容跨度（最大结束 tick − `startTick`，零跨度时为 0，截断到 `0x0FFFFFFF - startTick`）」 | 内容跨度中每个控制事件占 `[tick, tick+1)`：`lengthTicks = min(max(音符结束跨度, 最后控制事件相对 tick + 1), kMaxTick - startTick)`；v1 迁移（8.5）同公式（17.8） |
| 11.5 `session` 的 `active` 与 `play` | 「`active` 是会话层标记……`active` 且未 `finished` → `error: already playing`」 | 补：每次处理会话命令前若 `active` 且 `device->running()` 为 false，先清理为 `inactive`（不输出 `stopped`、保留 loop/metronome 配置），该行命令按 `inactive` 处理（17.9） |
| 9.5 tick → sample（`TempoMap`） | 「`TempoMap` 内部累计秒用 `long double`……`framesForTick` 内部用 `long double` 精确秒数 `llround`」 | 改为 64 位精确整数累计（微秒·tick 单位）后做整数 `llround` 半离零；`tick > kMaxTick` 夹取到 `kMaxTick`；等价分段（相邻同速事件）对所有 tick 结果完全一致（17.10）；`secondsForTick` 是精确值的 `double` 投影；`framesPerTick` 不变（17.10） |
| 15.3 效果 `reset`/`locate` | 「`locate(frame)` 把所有效果状态复位到初值」 | 补：`enabled == false`（旁路）的效果状态恒为初值，`EffectProcessor::reset()` 对旁路直接返回；`locate` 对旁路效果不写缓冲（17.11） |
| 1.3/1.4 SMF 通道消息数据字节 | 「`data1`/`data2` 0..127」（只描述范围，未规定解析时校验） | `SmfReader` 读数据字节时 `>= 0x80` 抛 `SmfParseError("SMF: data byte out of range: 0xNN")`（两位小写十六进制）；显式状态与 running status 共用；元事件/SysEx/系统消息/VLQ 不套用（17.12） |
| v0.1.0 FR-6 往返保证 | 「JSON → MIDI → JSON：对满足约束的 `Project`，得到的 `Project` 逐字段相等」 | 写明约束：同一轨道同一通道同一音高不得嵌套/重叠（SMF 普通 NoteOff 不带音符实例 ID）；超出该约束时不做无损保证（17.13） |

原文在第 1、3、8、9、12、13、14、15 节与第 16 节保持不动（作为历史描述）；本节是 v0.9.2 起生效的增量定义，冲突处以本节为准。

### 17.1 原子写：唯一临时文件与不先删旧目标（3.3 / 16.4 修订）

三处写入口（`io/src/project_json.cpp` 的 `ProjectJson::save`、`io/src/wav_writer.cpp` 的 `WavWriter::save`、`cli/cli_app.cpp` 的 `writeBytesAtomically`）使用同一规则（各自实现，不抽公共 helper）：

1. **目录检查**（三处都在创建临时文件之前）：`std::error_code ec; if (std::filesystem::is_directory(path, ec))` → 抛各入口既有「output path is a directory: <path>」消息（`ProjectJsonError("Project JSON: ...")`、`std::runtime_error("WavWriter: ...")`、`std::runtime_error("...")`），不创建任何临时文件、不改动目录。`WavWriter::save` 由「`rename` 失败后再检查目录」改为与其余两处相同的「创建临时文件前检查」。
2. **独占创建唯一临时文件**：`tempPath = path.parent_path() / (path.filename() + "." + std::to_string(N) + ".tmp")`（`std::filesystem::path` 拼接，不经窄字符串转换），`N` 从 1 递增到 32；独占打开：Windows 用 `_wfopen(tempPath.c_str(), L"wbx")`（`std::filesystem::path` 在 Windows 上 `c_str()` 为 `wchar_t*`，非 ASCII 路径安全），其他平台用 `std::fopen(tempPath.c_str(), "wbx")`（`"wbx"` 为 C11 独占创建模式，文件已存在则失败、不截断）；写入用 `std::fwrite` + `std::fflush` + `std::fclose` 并检查返回值。32 次都失败 → 抛既有「cannot open output file: <tempPath>」类消息（`tempPath` 为最后尝试路径）。命名只依赖目标路径与目录现状，不用随机数、不引入新依赖；预先存在的 `<目标>.tmp` 不受影响，并发写同一目标的两次调用会拿到不同临时文件。
3. **写失败**：只删除本次创建的那一个临时文件（`std::filesystem::remove(tempPath, ec)`），抛既有「failed to write output file: <tempPath>」类消息；不触碰目标与任何其他 `.tmp`。
4. **替换**：`std::filesystem::rename(tempPath, path, ec)`；成功即完成（POSIX 与 Windows `MOVEFILE_REPLACE_EXISTING` 都能直接替换已存在的普通文件）。失败时：
   - 目标在检查后变成目录（`is_directory(path, ec2)` 为真）→ 删除本次临时文件，抛 `output path is a directory: <path>`（各入口前缀同上），不删除目录；
   - 其他失败 → 删除本次临时文件，**不**调用 `remove(path)`（旧目标保留），抛既有「failed to replace output file: <path>」类消息。
5. 成功路径不留下临时文件；任何失败不留下本次临时文件、不改动旧目标；消息、异常类型与既有测试兼容。

### 17.2 跨目录另存时的音频源路径重算（14.3 修订）

- `Project.audioSources[].path` 的解析基准始终是「工程 JSON 文件所在目录」（14.3）。为了在该基准变化（`edit <in> <commands> <out>` 或 `session save <out>` 把工程写到不同目录）后仍指向同一批源文件，CLI 在写盘前重算相对路径：
  - 旧基准 `oldBase`：`edit` 为输入工程文件 `in` 的父目录；`session save` 为会话的当前基准——初始为创建会话时 `session <project.json>` 的父目录（`runSession` 公开签名不变，由 `run()` 传入内部上下文）；**直接调用公开 `runSession`（无工程文件路径）时跳过重算、不改任何 `path`**。新基准 `newBase`：输出路径 `out` 的父目录（为空按进程当前目录）。两边都以 `std::filesystem::absolute(base).lexically_normal()` 规范化后按 `std::filesystem::path` 比较；相同则不改任何路径（相对/绝对写法不同的同一目录也算相同）。
  - 对每个 `AudioSource.path`：若 `std::filesystem::path(stored).is_absolute()` 为真 → 不改；否则 `abs = (oldAbs / stored).lexically_normal()`，`rel = abs.lexically_relative(newAbs)`；`rel` 为空（不同盘符等）→ 写 `abs.generic_string()`（`/` 分隔的 UTF-8 文本）；`rel == "."` → 保留原字符串；否则把 `path` 设为 `rel.generic_string()`。写入的是内存工程的一个副本，不改 `Project` 原对象。
  - 重算在 `loadProject`/编辑之后、`ProjectJson::save` 之前作用于一个**局部工程副本**（不修改 `Editor` 手中的 `Project`——架构红线 1：文档对象只经命令修改，且没有任何命令能改 `audioSources[].path`）：`ProjectJson::save(copy, out)`；保存成功后，会话的当前基准更新为 `newBase`（后续再次 `save` 以新基准为旧基准重算，内存工程的 `audioSources[].path` 保持原字符串不变）；保存失败时当前基准与内存工程均不变。
- `render`/`play`/`session play` 的源解析规则、`session` 相对路径按进程 CWD（v0.8.0 FR-5）不变。

### 17.3 SMF 非 UTF-8 轨道名（1.5 修订）

- `SmfReader`（解析层）不变：`SmfTrack.name` 是 `FF 03` 的原始字节串。
- `importSmf` 生成 `Track.name` 时：若 `smfTrack.name` 非空且是合法 UTF-8（按 RFC 3629 严格校验：禁止过长编码、`U+D800..U+DFFF` 代理码位、超过 `U+10FFFF`、截断序列、孤立续字节），使用原名；否则使用默认名 `Track <N>`（`N` 为源轨道序号，从 1 起），并追加 warning：`SMF track <N>: non-UTF-8 track name replaced with "Track <N>"`。对空名沿用既有默认名规则且不写该 warning。
- 导入器不做编码转换；其他元事件文本（`FF 01`/`FF 05` 等）不进入 `Project`，不受影响。

### 17.4 `Editor` 历史栈分配失败时状态不变（`editor.hpp` 事务语义）

- `executeBatch`：命令在局部 `Project result = project_` 上执行（执行失败丢弃 `result`，`project_` 不变，既有行为）；成功后若 `undoLimit_ > 0`，先把事务前的 `project_` 拷贝入 `undo_`（`undo_.push_back(project_)`，可能抛 `std::bad_alloc`；抛错时 `project_`、`version_`、两栈均未改）；入栈成功后提交：`project_ = std::move(result)`、`++version_`、`redo_.clear()`（无论 `undoLimit_` 是否为 0，成功事务都清空 `redo_`，v0.2.0 FR-2）、按 `undoLimit_` 裁剪 `undo_`（`pop_front` 不抛）；提交段全部不抛。
- `undo`：`undo_` 为空返回 false；先把当前 `project_` 拷贝入 `redo_`（`redo_.push_back(project_)`，可能抛 `std::bad_alloc`；抛错时 `project_`、`version_`、两栈均未改）；入栈成功后提交：先算 `nextId = std::max(undo_.back().nextId, project_.nextId)`（恢复目标与当前工程的较大值，`project_` 此时仍是 pre-undo），再 `project_ = std::move(undo_.back())`、`undo_.pop_back()`、`project_.nextId = nextId`、`++version_`（全部不抛）。
- `redo`：`redo_` 为空返回 false；读旧 `nextId = std::max(project_.nextId, redo_.back().nextId)`；若 `undoLimit_ > 0` 先把当前 `project_` 拷贝入 `undo_`（可能抛；`undoLimit_ == 0` 时不入栈、不分配）；入栈成功后提交：`project_ = std::move(redo_.back())`、`redo_.pop_back()`、`project_.nextId = nextId`、`++version_`（全部不抛）。
- 成功路径的语义（版本 +1、栈内容、`nextId = max` 规则、redo 清空时机、`undoLimit_ == 0` 时成功事务仍清空 `redo_`）不变。

### 17.5 `nextId` 上限与 `allocateId`（8.3/8.4 修订）

- `kMaxIdSequence = 0xFFFFFFFF` 不变。`allocateId(project, kind)`：`project.nextId < 1 || project.nextId >= kMaxIdSequence` → 抛 `std::out_of_range("ID sequence exhausted")`，不修改 `nextId`；否则返回 `formatId(kind, project.nextId++)`。
- 因此可分配的最大序号是 `0xFFFFFFFE`；分配后 `nextId == 0xFFFFFFFF`（合法：`Validator` 要求 `1 <= nextId <= kMaxIdSequence` 且 `nextId > 最大已用序号`，此时最大已用序号 `0xFFFFFFFE` 满足）。工程 `nextId == 0xFFFFFFFF` 可保存、可加载；任何再分配失败且 `Editor` 整批回滚（FR-4 规则保证历史不变）。
- `Validator` 既有消息不变（`nextId must not exceed the maximum ID sequence (4294967295) at /nextId` 只在加载 `nextId > 0xFFFFFFFF` 的非法文档时出现）。

### 17.6 JSON 入口拒绝原始 NUL 字节（3.3 / 11.1 修订）

- `ProjectJson::read(std::string_view)`、`CommandJson::parse(std::string_view)`、`QueryJson::run(const Project&, std::string_view)` 在调用 JSON 解析器之前扫描整个输入：若 `json.find('\0') != std::string_view::npos`，不调用解析器，抛各层既有 `invalid JSON` 错误：`ProjectJsonError("Project JSON: invalid JSON: raw NUL byte in input")`、`CommandJsonError("Command JSON: invalid JSON: raw NUL byte in input")`、`QueryJsonError("Query JSON: invalid JSON: raw NUL byte in input")`。
- 该检查先于其他字段检查（与「JSON 解析失败」同一层）；未含原始 NUL 的输入行为不变（尾部普通垃圾仍由 JSON 解析器报既有 `invalid JSON:` 消息）；JSON 字符串内的 `\u0000` 转义（ASCII 字符序列，不含原始 `0x00`）与文档末尾空格/换行/制表符仍合法。
- 所有经过这三个入口的路径（`loadFile`、`ProjectJson::load`/`deserialize`、CLI `show`/`edit`/`query`/`midi2json`/`json2midi` 的加载等）自动生效。

### 17.7 `eq` 频段频率按采样率校验（15.2/15.3 修订）

- 15.2 参数表范围不变（仍由 `validateProject`/`buildRenderSnapshot` 按静态表校验）。
- `EffectProcessor::prepare(effect, sampleRate, prefix)` 在计算 `eq` 系数时，对每个 **gain 不为 0**（非恒等）的频段，要求 `2.0 * freqHz < sampleRate`（等价 `freqHz < Fs/2`，用乘法避免除法误差）；不满足 → 抛 `std::invalid_argument(prefix + "effect '" + effect.id + "' parameter '<name>' is out of range for sampleRate")`，`<name>` 为 `lowFreqHz`/`midFreqHz`/`highFreqHz`，按 low → mid → high 顺序取首个违规项。gain 为 0 的频段是恒等段（15.3「恒等段精确旁通」），不检查频率；三个 gain 全 0 的 `eq` 在任何合法参数下通过。
- 调用方：`Renderer::prepare` 先 `validateEffect(effect, "RenderSnapshot: ")`（静态表范围，既有消息），再 `EffectProcessor::prepare(effect, config.sampleRate, "RenderSnapshot: ")`（按采样率检查，新消息）；失败按 v0.9.1 FR-2 保留旧 prepared 状态。快照构建 `buildRenderSnapshot` 无采样率参数，不增加该检查。
- 48 kHz 下 15.2 的全部合法频率都 `< 24000`，既有行为与输出不变；低于 32 kHz 的 `RenderConfig.sampleRate` 下，超出 `Fs/2` 的非恒等频段由 `prepare` 拒绝。

### 17.8 导入片段 `lengthTicks` 覆盖最后一条控制事件（8.5/8.6 修订）

- `importSmf`（`io/src/midi_importer.cpp` 的 `clipContentLength`）：内容跨度 = `max(所有 note.startTick + note.durationTicks, 所有 control.tick + 1)`（没有任何事件时为 0）；`clip.lengthTicks = min(内容跨度, kMaxTick - clipStart)`。理由：播放窗口是半开区间 `[startTick, startTick + lengthTicks)`（12.1），控制事件只占其 tick 点；最后一条控制事件位于右端点时会被丢弃（典型：导入 MIDI 末尾的 CC64 松踏板）。
- v1 迁移（`ProjectJson` 的 `migrateV1`，8.5 第 1 条）同公式：`lengthTicks = max(max(note.startTick + durationTicks), max(control.tick + 1)) - clipStart`，零跨度仍取 1，上限 `kMaxTick - clipStart` 不变。
- 用户显式 `resize_clip` 或手工构造的工程仍按 12.1 半开窗口过滤（窗口外事件隐藏但保留）；本修订只改导入器与 v1 迁移生成的 `lengthTicks`。仅含音符的轨道结果与修订前相同（音符结束 tick 作端点，窗口外没有需要覆盖的额外 tick）。

### 17.9 `session` 的设备退出清理（11.5 修订）

- `runSession` 在每行命令（非空行）处理之前检查：若会话 `active` 且 `playback.device->running() == false`，执行清理：`device->stop()`（幂等）、销毁 `PlaybackSession` 与设备、`active = false`；不向 `out`/`err` 输出任何内容；`SessionPlaybackConfig`（`loop` 起止/开关、`metronome` 开关）保留。之后该行命令按 `inactive` 处理：`status` 第二行 `playback: inactive loop=... metronome=...`（读会话配置）；`play` 走正常启动路径重新调用 `deviceFactory()` 并重新应用配置；`stop` 输出 `not playing`；`batch`/`undo`/`redo` 不输出 `snapshot: updated`；`loop`/`metronome` 只更新会话配置；`quit`/EOF 收尾不变。
- 设备 `running()` 为 true 时行为不变（既有 `FakeDevice` 播放测试不受影响）；`PlaybackSession` 不新增 API；`startPlayback` 的启动顺序（先建设备再读 WAV）不变。

### 17.10 `TempoMap` 精确累计（9.5 修订）

- 9.5 的 `secondsForTick`/`framesForTick` 定义改为精确整数计算（只用 64 位整数，不依赖 GCC 专用扩展）：
  - `tick` 夹取：`< 0` → 0（既有规则），`> kMaxTick` → `kMaxTick`（新增，保证 `U` 不溢出）；
  - 段 `s`（起始 tick `s.tick`、速度 `s.us` 微秒/四分音符）：`U(tick) = startU[s] + (tick − s.tick) × s.us`，`startU[s] = Σ_{i<s} (next(i).tick − i.tick) × i.us` 在构造函数里对事件数组逐段累加；`U ≤ kMaxTick × 0xFFFFFF ≈ 4.50e15 < 2^52`；
  - 精确秒数 `= U / D`，`D = ppq × 1e6 = 960 000 000`；`secondsForTick` 返回该精确值的正确舍入 `double`（误差 ≤ 1 ULP）；
  - `framesForTick(tick, sampleRate) = llround_half_away(U × sampleRate / D)`，只用 64 位整数：`U = q·D + r`（`q = U / D ≤ 4.7e6`，`r = U % D < D < 2^30`）；`whole = q × sampleRate`（`≤ 4.7e6 × (2^31−1) ≈ 1.0e16 < 2^54`）；`round = (2·r·sampleRate + D) / (2·D)` 的整数除法（分子 `< 2^62`；`D` 为偶数，与 `llround` 半离零等价，恰半帧向上）；返回 `whole + round`（`< 2^55`，不溢出）；`sampleRate <= 0` 仍抛 `std::invalid_argument`；
  - `framesPerTick(tick, sampleRate)` 不变（该段 `sampleRate × us / (ppq × 1e6)` 的 `double`）；`tickForSeconds` 契约不变（负/NaN → 0；有限正数按段线性外推；`llround` 半离零）。
- **等价分段不变性**：在任意 tick 插入一个 `microsecondsPerQuarter` 与所在段相同的事件不改变任何 `tick` 的 `U`，因此 `secondsForTick`/`framesForTick`/`framesPerTick` 结果完全相同。
- `TempoMap` 构造校验不变（首项 tick 0、严格升序、`us` 范围）。

### 17.11 旁路效果不参与 `locate` 的重置（15.3 修订）

- `enabled == false` 的效果：`process` 不更新状态（既有）、`prepare` 后状态即初值且此后不变；据此 `EffectProcessor::reset()`（`noexcept`）在 `bypassed_ == true` 时直接返回，不再清零 delay/reverb 缓冲（`locate` 经 `Renderer::locate` 调用 `reset()`）。`Renderer::locate` 的其余复位（voice、通道状态、automation 游标、`currentSample_`/事件游标）不变。
- `enabled == true` 的效果 `reset()` 语义不变（仍然全部清零）。输出与确定性不变（旁路效果对信号无影响；`locate(0)` 后从 0 渲染与从头渲染逐字节一致）。不引入其他优化。

### 17.12 SMF 通道消息数据字节的 7 位校验（1.3/1.4 修订）

- `SmfReader` 读取通道消息的数据字节（两字节消息的 `data1`、`data2`，单字节消息的 `data1`；显式状态与 running status 同路径）时：若字节 `>= 0x80`，抛 `SmfParseError("SMF: data byte out of range: 0xNN")`（`NN` 为两位小写十六进制，如 `0x80`、`0xff`）；整次 `parse`/`readFile` 失败，不产生部分结果。
- 不检查：元事件与 SysEx 的数据与长度、系统消息（`0xF1`/`0xF2`/`0xF3`）跳过的数据（既有路径）、VLQ delta time（高位是延续位）、状态字节本身（`>= 0x80`，按既有状态分派）。`data byte without running status`（既有）在数据字节读取之前。

### 17.13 往返保证范围与设计取舍记录（v0.1.0 FR-6 / issue #128 第 13、14、15、16 项）

- **往返保证范围**（v0.1.0 FR-6 补充）：`JSON → MIDI → JSON` 无损保证以「同一轨道内同一通道同一音高不出现嵌套或重叠的音符」为约束——SMF 普通 `NoteOff` 不带音符实例 ID，嵌套同音高音符在导出/导入后无法恢复各自的时长（导入按 FIFO 配对，v0.1.0 FR-2）。超出该约束时导出不报错，但不保证往返逐字段相等；README 写明该范围。
- **第 13 项（静音轨占 voice）**：9.5 冻结规则（`NoteOn` 找空闲 `Voice`，满 64 忽略并计数；`audible` 在混音阶段生效）保持不变；「`audible == false` 的轨道不分配 voice」是后续规格改进候选（会改 `ignoredNoteOns` 与抢占语义），v0.9.2 不改。
- **第 14 项（同 tick 同控制器重排）**：8.2 的 `controlEvents` 规范顺序（`tick → type → channel → number → value → program` 升序）保持不变；保留同 tick 同控制器的写入先后需引入顺序字段并修改排序/校验/导出/快照，属规格变更，v0.9.2 不改。
- **第 16 项（`merge_clips` 恢复窗口外隐藏事件）**：13.5 的合并语义（`lengthTicks = first + second`，事件按相对位置移入）与「窗口外内容保留但隐藏」模型保持不变；实现与文档一致，v0.9.2 不改。

### 17.14 已确认的设计点（2026-12-31 冻结）

1. v0.9.2 修 12 项（FR-1..FR-12）：7 项契约违背直接修（FR-1、FR-4、FR-5、FR-6、FR-10、FR-11、FR-12），FR-3 为契约违背并补编码规则，4 项规格缺口先补规格再同步实现（FR-2、FR-7、FR-8、FR-9）；issue #128 第 13/14/16 项为冻结设计取舍不改，第 15 项只补往返保证范围文档（ADR-0010 决策 1、决策 6）。
2. 三处原子写各自实现但行为一致：独占创建 `<目标文件名>.<N>.tmp`（`N` 1..32，Windows `_wfopen(..., L"wbx")`、其他平台 `fopen(..., "wbx")`；`std::filesystem::path` 拼接）、失败只清理自己创建的文件、替换不先 `remove(path)`、目录检查在创建临时文件之前（ADR-0010 决策 2）。
3. 跨目录另存（`edit`/`session save`）重算 `audioSources[].path` 相对新输出目录；绝对路径不变、同目录不改；`runSession` 公开签名不变（ADR-0010 决策 3）。
4. 非 UTF-8 轨道名在 `importSmf` 替换为默认名并写 warning（不转码）；`SmfReader` 解析层保留原始字节（ADR-0010 决策 4）。
5. `Editor` 三个入口先完成可抛的历史存储再提交状态（包含 `std::bad_alloc`）；`allocateId` 在 `nextId == 0xFFFFFFFF` 拒绝分配（ADR-0010 决策 5）。
6. 三个 JSON 入口对原始 NUL 字节报各层 `invalid JSON: raw NUL byte in input`；不修改第三方库（ADR-0010 决策 6）。
7. `eq` 按 `sampleRate` 校验非恒等频段 `freqHz < Fs/2`；恒等段不检查（ADR-0010 决策 7）。
8. 导入器与 v1 迁移的 `lengthTicks` 覆盖最后一条控制事件（`tick + 1`），上限截断不变；用户裁剪的窗口语义不变（ADR-0010 决策 8）。
9. `session` 每条命令前清理已退出的设备（不输出 `stopped`、保留 loop/metronome 配置）；`TempoMap` 精确累计、等价分段不变；旁路效果 `reset` 直接返回；SMF 数据字节 7 位校验（ADR-0010 决策 9）。

---

## 18. v0.10.0：Android 音频后端与自动保存数据模型（2027-01-01 冻结；已实现并发布 v0.10.0）

本节是 v0.10.0「Android 音频后端」（`docs/roadmap.md` 阶段 8 的库级部分）对第 10 节 `AudioDevice` 契约的增量与新增的 AAudio 函数表、自动保存槽、字节入口、生命周期约定与 NDK 交叉编译说明。v0.10.0 不改 `Project`、`Clip`、`Effect` 等任何数据结构，不改 `daw.project` schema（仍 v5）、命令 JSON（仍 47 个 op）与查询 op（仍 10 个）；不改 WASAPI 后端、`PlaybackSession`、`Renderer`、`ClickTrack`、`core`。需求见 `docs/requirements.md` v0.10.0 节，决策见 `docs/decisions/0011-android-audio-decisions.md`。

### 18.0 对已冻结条款的修订（v0.10.0 起生效）

| 位置 | 原冻结条款 | v0.10.0 起 |
|---|---|---|
| 10.2 `AudioDevice` 工厂 `createDefaultAudioDevice` | 「Windows 返回默认输出设备的 WASAPI 后端；其他平台抛 `std::runtime_error`（v0.4.0 没有其他平台后端，Android 后端属阶段 8）」 | `ANDROID` 构建返回 AAudio 后端（`createAaudioAudioDevice(realAaudioApi())`，18.2）；Windows 仍为 WASAPI；其他平台仍抛 `std::runtime_error`；AAudio 函数表 `AaudioApi` 与 `createAaudioAudioDevice` 在所有平台可用（18.1） |
| 10.2 `running()` 语义 | 「`start` 成功后为 true；`stop` 后或设备线程因错误退出后为 false」 | 不变；AAudio 后端的具体触发条件见 18.2（错误回调把 `running` 置 false；断连后由调用方 `stop()` 并重建设备） |
| 10.2 `bufferFrames` | 「`start` 前是请求值（Windows 后端取 `llround(0.02 × sampleRate)`），`start` 成功后更新为设备实际缓冲帧数（`GetBufferSize()`）」 | 不变；AAudio 后端 `start` 前取 `max(1, llround(0.02 × sampleRate))`；`start` 在 `requestStart` 之前取 `AAudioStream_getBufferSizeInFrames(stream)`（> 0 用它，≤ 0 用请求值）更新 `info().bufferFrames`（此后不变）（18.2） |
| 10.2「音频线程每次回调传入的 `frames` 满足 `1 <= frames <= info().bufferFrames`」 | WASAPI 满足该条件 | AAudio 数据回调的 `numFrames` 可大于 `info().bufferFrames`：`AaudioDevice` 按 `bufferFrames_` 分块调用宿主回调（每块 `1 <= chunk <= bufferFrames_`），因此宿主回调看到的 `frames` 仍满足 10.2 契约（18.2） |
| `docs/roadmap.md` 阶段 8 退出标准 | 「真机播放；NDK 交叉编译通过；切后台/回前台状态正确；恢复后工程可继续编辑」 | 库级可验证部分见 `docs/requirements.md` v0.10.0「退出标准说明」：NDK 交叉编译（`android-arm64` preset）、自动保存恢复后可继续编辑、假 AAudio 函数表上的错误回调/重建；真机播放与前后台切换留待未来的 Android 壳验收（ADR-0011 决策 1） |

原文在第 10 节保持不动（作为历史描述）；本节是 v0.10.0 起生效的增量定义，冲突处以本节为准。

### 18.1 `AaudioApi` 函数表与 AAudio 常量（新公开头文件）

头文件 `platform/include/daw/platform/aaudio_device.hpp`（`daw_platform` 公开头，所有平台编译；不含 `<aaudio/AAudio.h>`，不依赖 NDK）：

- 句柄与标量类型：`using AaudioBuilderHandle = void*; using AaudioStreamHandle = void*; using AaudioResult = std::int32_t; using AaudioDataCallbackResult = std::int32_t; using AaudioStreamState = std::int32_t;`（真实句柄是不透明结构体指针，用 `void*` 表示；数值类型与 AAudio 的 `aaudio_result_t`/`aaudio_data_callback_result_t`/`aaudio_stream_state_t` 同为 32 位有符号整数）。
- 回调类型（与 AAudio 的 `AAudioStream_dataCallback`/`AAudioStream_errorCallback` 签名一致）：
  - `using AaudioDataCallback = AaudioDataCallbackResult (*)(AaudioStreamHandle stream, void* userData, void* audioData, std::int32_t numFrames);`
  - `using AaudioErrorCallback = void (*)(AaudioStreamHandle stream, void* userData, AaudioResult error);`
- 常量（与 NDK 28.2.13676358 的 `<aaudio/AAudio.h>` 枚举值一致；`platform/src/audio_device_aaudio.cpp` 用 `static_assert` 核对）：
  - `kAaudioOk = 0`；`kAaudioErrorBase = -900`；`kAaudioErrorDisconnected = -899`（供测试与调用方识别断连错误码；`AaudioDevice` 自身不引用该常量，只判断 `error != 0`）；
  - `kAaudioDirectionOutput = 0`（`AAUDIO_DIRECTION_INPUT = 1`）；
  - `kAaudioFormatPcmFloat = 2`（`INVALID = -1`、`UNSPECIFIED = 0`、`PCM_I16 = 1`）；
  - `kAaudioSharingModeShared = 1`（`EXCLUSIVE = 0`）；
  - `kAaudioPerformanceModeLowLatency = 12`（`NONE = 10`、`POWER_SAVING = 11`）；
  - 流状态：`kAaudioStateOpen = 2`、`kAaudioStateStarting = 3`、`kAaudioStateStarted = 4`、`kAaudioStateStopping = 9`、`kAaudioStateStopped = 10`、`kAaudioStateClosing = 11`、`kAaudioStateClosed = 12`（其余状态值与 NDK 头一致，不在本版本使用）；
  - 回调结果：`kAaudioCallbackContinue = 0`、`kAaudioCallbackStop = 1`；
  - `kAaudioUnspecified = 0`。
- `struct AaudioApi`（函数指针表；每个字段都可以为空，但 18.1 列出的「必填」字段为空的表会被 `createAaudioAudioDevice` 拒绝）：

| 字段（英文） | 等价 AAudio 函数 | 签名 |
|---|---|---|
| `createStreamBuilder` | `AAudio_createStreamBuilder` | `AaudioResult (*)(AaudioBuilderHandle* outBuilder)` |
| `builderDelete` | `AAudioStreamBuilder_delete` | `AaudioResult (*)(AaudioBuilderHandle builder)` |
| `setDirection` | `AAudioStreamBuilder_setDirection` | `void (*)(AaudioBuilderHandle builder, std::int32_t direction)` |
| `setSharingMode` | `AAudioStreamBuilder_setSharingMode` | `void (*)(AaudioBuilderHandle builder, std::int32_t mode)` |
| `setFormat` | `AAudioStreamBuilder_setFormat` | `void (*)(AaudioBuilderHandle builder, std::int32_t format)` |
| `setChannelCount` | `AAudioStreamBuilder_setChannelCount` | `void (*)(AaudioBuilderHandle builder, std::int32_t channels)` |
| `setSampleRate` | `AAudioStreamBuilder_setSampleRate` | `void (*)(AaudioBuilderHandle builder, std::int32_t sampleRate)` |
| `setPerformanceMode` | `AAudioStreamBuilder_setPerformanceMode` | `void (*)(AaudioBuilderHandle builder, std::int32_t mode)` |
| `setDataCallback` | `AAudioStreamBuilder_setDataCallback` | `void (*)(AaudioBuilderHandle builder, AaudioDataCallback callback, void* userData)` |
| `setErrorCallback` | `AAudioStreamBuilder_setErrorCallback` | `void (*)(AaudioBuilderHandle builder, AaudioErrorCallback callback, void* userData)` |
| `openStream` | `AAudioStreamBuilder_openStream` | `AaudioResult (*)(AaudioBuilderHandle builder, AaudioStreamHandle* outStream)` |
| `streamClose` | `AAudioStream_close` | `AaudioResult (*)(AaudioStreamHandle stream)` |
| `requestStart` | `AAudioStream_requestStart` | `AaudioResult (*)(AaudioStreamHandle stream)` |
| `requestStop` | `AAudioStream_requestStop` | `AaudioResult (*)(AaudioStreamHandle stream)` |
| `waitForStateChange` | `AAudioStream_waitForStateChange` | `AaudioResult (*)(AaudioStreamHandle stream, AaudioStreamState inputState, AaudioStreamState* nextState, std::int64_t timeoutNanoseconds)` |
| `getState` | `AAudioStream_getState` | `AaudioStreamState (*)(AaudioStreamHandle stream)` |
| `getSampleRate` | `AAudioStream_getSampleRate` | `std::int32_t (*)(AaudioStreamHandle stream)` |
| `getChannelCount` | `AAudioStream_getChannelCount` | `std::int32_t (*)(AaudioStreamHandle stream)` |
| `getFormat` | `AAudioStream_getFormat` | `std::int32_t (*)(AaudioStreamHandle stream)` |
| `getBufferSizeInFrames` | `AAudioStream_getBufferSizeInFrames` | `std::int32_t (*)(AaudioStreamHandle stream)` |
| `convertResultToText` | `AAudio_convertResultToText` | `const char* (*)(AaudioResult result)` |

  - **必填字段**：`createStreamBuilder`、`builderDelete`、`setDirection`、`setSharingMode`、`setFormat`、`setChannelCount`、`setSampleRate`、`setPerformanceMode`、`setDataCallback`、`setErrorCallback`、`openStream`、`streamClose`、`requestStart`、`requestStop`、`waitForStateChange`、`getState`、`getSampleRate`、`getChannelCount`、`getFormat`、`getBufferSizeInFrames`。可选字段：`convertResultToText`（文本取 `convertResultToText(result)`；函数表该项为空或其返回为空指针/空串时，错误消息省略 `: <text>`）。
  - 常量与结构体在 `namespace daw::platform` 中；头文件只依赖 `<cstdint>`、`<memory>`、`"daw/platform/audio_device.hpp"`。
- 工厂：`std::unique_ptr<AudioDevice> createAaudioAudioDevice(const AaudioApi& api);`——先检查必填字段全非空（任一为空抛 `std::invalid_argument("aaudio: API function table is incomplete")`），再创建设备（18.2）。
- 真实 AAudio 适配：`platform/src/audio_device_aaudio.cpp`（仅 `ANDROID` 编译）包含 `<aaudio/AAudio.h>`，把上表每个函数包成薄适配函数（`reinterpret_cast` 不透明句柄；回调类型直接兼容），`static_assert` 核对 18.1 全部常量与 AAudio 枚举相等，并定义 `createDefaultAudioDevice()` 返回 `createAaudioAudioDevice(realAaudioApi())`。

### 18.2 `AaudioDevice` 行为（10.2 的 Android 实现，使用函数表，所有平台编译）

实现位于 `platform/src/aaudio_device.cpp`，类 `AaudioDevice final : public AudioDevice`（内部类型，不导出头文件）；设备对象在 `start` 前与 `stop` 后由控制线程操作，回调由 AAudio 线程调用（AAudio 保证数据回调与错误回调不会并发；对 MMAP 流 `streamClose` 返回后不再调用回调，但 AAudio 对 legacy 流不保证这一点——关闭返回时可能仍有在飞回调。因此本实现不依赖 AAudio 的关闭保证，而是用原子计数 `inCallback_` 与 `stop()` 中无上界的等待确保 10.2「`stop` 返回后不再调用回调」）。

- **创建（工厂 `createAaudioAudioDevice`）**：
  1. `api.createStreamBuilder(&builder)` → 失败抛 `aaudio: createStreamBuilder failed: <text>`；
  2. 依次设置：`setDirection(builder, kAaudioDirectionOutput)`、`setSharingMode(builder, kAaudioSharingModeShared)`、`setFormat(builder, kAaudioFormatPcmFloat)`、`setChannelCount(builder, 2)`、`setSampleRate(builder, kAaudioUnspecified)`（设备默认采样率）、`setPerformanceMode(builder, kAaudioPerformanceModeLowLatency)`；
  3. `setDataCallback(builder, &AaudioDevice::dataCallbackThunk, device.get())`、`setErrorCallback(builder, &AaudioDevice::errorCallbackThunk, device.get())`；
  4. `api.openStream(builder, &stream)` 后**总是**调用 `api.builderDelete(builder)`；`openStream` 失败抛 `aaudio: openStream failed: <text>`；
  5. 读取格式：`getSampleRate(stream)` 必须 `> 0`、`getChannelCount(stream)` 必须 `== 2`、`getFormat(stream)` 必须 `== kAaudioFormatPcmFloat`；任一不满足：`streamClose(stream)` 后抛 `std::runtime_error("aaudio: device format is not float32 stereo")`（与 WASAPI 一致：不做格式转换、不做采样率转换）；
  6. 启动前 `info()` 为 `{sampleRate, 2, requestFrames}`，`requestFrames = std::max(1, static_cast<int>(std::llround(0.02 * sampleRate)))`（恒 ≥ 1；与 WASAPI 20 毫秒请求同口径）；`bufferFrames_` 初始化为 `requestFrames`，`running()` 为 false。
  - 错误消息文本：`<text>` 取 `api.convertResultToText(result)`；函数表该项为空或其返回为空指针/空串时省略 `: <text>`，消息为 `aaudio: <operation> failed`。`<operation>` 只取会检查返回值并抛错的调用：`createStreamBuilder`、`openStream`、`requestStart`（`requestStop`/`streamClose` 的返回值在 `stop()` 中忽略）。
- **`start(AudioRenderCallback callback, void* context)`**：
  - 每个设备实例只能尝试 `start` 一次（与 WASAPI `startedOnce_` 同序：先判 once-only 标记，再置位，再查空回调）：已尝试过（无论前次成功、失败、空回调或已 `stop`）→ 抛 `std::runtime_error("aaudio: device can only be started once")`；
  - `callback == nullptr` → 抛 `std::runtime_error("aaudio: callback must not be null")`（该次调用已消耗唯一机会，再次 `start` 报 `can only be started once`）；
  - 保存 `callback`/`context` → 在 `requestStart` 之前读取 `size = getBufferSizeInFrames(stream)`，`size > 0` 取 `size`，否则取 `requestFrames`，写入 `bufferFrames_` 与 `info().bufferFrames`（此后不变；AAudio 保证 `requestStart` 之前没有数据回调，因此 `bufferFrames_` 对数据回调线程的发布发生在 `requestStart` 之前，数据回调读取时 `bufferFrames_ >= 1`）→ `api.requestStart(stream)`；失败则抛 `aaudio: requestStart failed: <text>`，`running()` 保持 false，once-only 标记保持置位（不能再 `start`，设备可供析构时关闭流）；
  - 成功后 `running()` 为 true。
  - 关于「实际缓冲帧数」：`info().bufferFrames` 取 `getBufferSizeInFrames` 作为 10.2 契约中的实际缓冲帧数（`AAudioStream_getFramesPerDataCallback` 返回的是 AAudio 回调缓冲大小，可能为 `AAUDIO_UNSPECIFIED` 且与 `getBufferSizeInFrames` 不一致，本实现不使用它）。
- **数据回调**（`dataCallbackThunk` → `dataCallback(AaudioStreamHandle stream, void* audioData, std::int32_t numFrames)`）：
  - 入口把在飞计数 `inCallback_` 加 1（`memory_order_acq_rel`），出口减 1；
  - 若 `stopping_` 为真或 `error_` 非零或 `numFrames <= 0`：把 `audioData` 的 `numFrames × 2` 个 float 写 0，返回 `kAaudioCallbackStop`，不调用宿主回调；
  - 否则 `float* out = static_cast<float*>(audioData)`，按 `bufferFrames_` 分块（不变量 `bufferFrames_ >= 1`，由构造与 `start` 保证）：`remaining = numFrames`，循环 `chunk = min(remaining, bufferFrames_)`（恒 ≥ 1）→ `callback(context, out + offset, chunk)` → `offset += chunk * 2`、`remaining -= chunk`，直到 `remaining == 0`；返回 `kAaudioCallbackContinue`。`numFrames <= bufferFrames_` 时宿主回调只被调用一次且收到原指针与 `numFrames`；
  - 数据回调内不分配、不加锁、不做 IO、不抛异常（红线 3）；只用原子量与固定字段。
- **错误回调**（`errorCallbackThunk`）：`error_.store(error, release)` 并 `running_.store(false, release)`；不调用任何 AAudio 控制函数（AAudio 禁止在错误回调里 `requestStop`/`streamClose`/`waitForStateChange`）。此后 `running()` 为 false，数据回调进入「已出错」分支（补零 + `STOP`）。
- **`running()`**：`running_.load(acquire)`；`start` 成功后为 true，`stop()` 开始后与错误回调后为 false；`start` 前为 false。
- **`stop()`（`noexcept`，幂等，可在 `start` 前调用）**：
  1. `stopping_.store(true, release)`、`running_.store(false, release)`（数据回调此后只补零并返回 `STOP`）；
  2. 若已有流：`api.requestStop(stream)`（忽略返回值）→ 轮询状态：`state = getState(stream)`，当 `state != kAaudioStateStopped && state != kAaudioStateClosed && state != kAaudioStateStopping` 时 `waitForStateChange(stream, state, &state, 100 ms)`（忽略返回值与错误；至多 50 次，超时后继续下一步）；
  3. 等待在飞回调退出：`while (inCallback_.load(std::memory_order_acquire) != 0) std::this_thread::yield()`（**无上界**；仅当确有回调卡死时才会一直等待。不能加超时后继续 `streamClose`，否则 `stop()` 返回后回调仍可能访问宿主会话，违反 10.2「`stop` 返回后不再调用回调」与 10.6「先 `device.stop()` 再销毁 `PlaybackSession`」；正常在 `waitForStateChange` 后 `inCallback_` 已为 0）；
  4. `api.streamClose(stream)`（忽略返回值；把流指针置空，之后不再调用该流的任何函数）；
  5. `stopping_`/`running_` 保持 false；`stop` 之后析构不再访问流。
  析构函数调用 `stop()`（若尚未 `stop`）。
- **设备断连/重建**：错误回调后设备对象仍持有已关闭前的流；调用方按 18.5 与 10.6 的对象生命周期约束：`device->stop()`（幂等、安全，等待回调退出）必须返回后才能销毁会话与设备（`session->stop()` 可选，在其前后皆可），然后重新调用 `createDefaultAudioDevice()` 或 `createAaudioAudioDevice(api)` 得到一个新的独立设备实例。同一 `AaudioApi` 函数表可以被任意多个设备复用（函数表只读、无状态；假实现测试在函数表拉起的模拟流上区分句柄）。
- 与 WASAPI（10.2）的差异记录：WASAPI 每块最多 `bufferFrames` 帧由接口本身保证（`GetCurrentPadding`/事件驱动），AAudio 数据回调的 `numFrames` 由 AAudio 决定可大可小，所以 `AaudioDevice` 在回调里按 `bufferFrames_` 分块以保证 10.2「宿主回调每次 `frames <= info().bufferFrames`」的契约。

### 18.3 自动保存槽文件格式（`io::AutoSave`）

- 槽文件是 UTF-8 JSON，顶层键序固定：`format`、`version`、`generation`、`savedAtEpochSeconds`、`project`：
  ```json
  {
    "format": "daw.autosave",
    "version": 1,
    "generation": 3,
    "savedAtEpochSeconds": 1798761600,
    "project": "{\n  \"format\": \"daw.project\",\n  \"version\": 5,\n  ..."
  }
  ```
  - 字段定义：
    - `format`：字符串，固定 `"daw.autosave"`；
    - `version`：整数 `1`（`AutoSave::kVersion`）；
    - `generation`：整数，范围 `1 .. UINT64_MAX`（`18446744073709551615`）；
    - `savedAtEpochSeconds`：整数，范围 `0 .. INT64_MAX`；`write` 时取 `std::max<std::int64_t>(0, std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count())`；
    - `project`：字符串，内容为 `ProjectJson::serialize(project)` 的完整文本（必须能经 `ProjectJson::read` 成功解析）。
- `write` 的代际号：旧槽存在且可被 `read` 成功读取时 `generation = 旧 generation + 1`（旧代际号为 `UINT64_MAX` 时抛 `AutoSaveError("AutoSave: generation overflow")`）；否则（不存在、不是文件、读失败或损坏）`generation = 1`（损坏的旧槽被覆盖）。
- `read` 的校验顺序与错误消息（唯一目录；`docs/requirements.md` FR-2 引用此处，实现与测试逐条对照）：
  1. 槽文本含原始 `0x00` → `AutoSave: invalid JSON: raw NUL byte in input`（与 17.6 同规则；`\u0000` 转义合法）；
  2. 不是合法 JSON → `AutoSave: invalid JSON: <解析器消息>`（与 `ProjectJson` 同措辞）；
  3. 顶层不是对象 → `AutoSave: root must be an object`；
  4. 按固定顺序检查 5 个键 `format` → `version` → `generation` → `savedAtEpochSeconds` → `project`；未知的额外顶层键忽略；第一个失败的检查决定错误消息：
     - 键缺失 → `AutoSave: <key> is required at /<key>`；
     - 类型错 → `AutoSave: <key> must be a string at /<key>`（`format`/`project`）或 `AutoSave: <key> must be an integer at /<key>`（`version`/`generation`/`savedAtEpochSeconds`）。布尔、null、数组、对象、浮点数（含 `1.5`）以及超过 `UINT64_MAX` 被 JSON 解析器存为 double 的整数都算「非整数」；
     - 值域：`format != "daw.autosave"` → `AutoSave: unsupported format`；`version != 1` → `AutoSave: unsupported version <n>`（`n` 为槽中十进制整数）；`generation < 1`（含 `0` 与负整数）→ `AutoSave: generation must be at least 1 at /generation`；`savedAtEpochSeconds < 0` → `AutoSave: savedAtEpochSeconds must not be negative at /savedAtEpochSeconds`；`savedAtEpochSeconds` 为大于 `INT64_MAX`（`> 9223372036854775807`，解析器存为 uint64）的整数 → `AutoSave: savedAtEpochSeconds is out of range at /savedAtEpochSeconds`；
  5. `project` 字符串经 `ProjectJson::read` 解析失败 → `AutoSave: invalid project: <ProjectJsonError::what()>`（原样保留 `Project JSON: ` 前缀）。
- 读取输入完整性：见上文第 (1) 条（原始 `0x00` 拒绝；`\u0000` 转义合法）。
- 槽写入的原子规则与读写目录规则沿用 17.1（`AutoSave` 自行实现同一规则，不抽公共 helper）：目录写目标 `AutoSave: output path is a directory: <path>`，`AutoSave: cannot open output file: <tempPath>`（`<N>.tmp` N 1..32、Windows `_wfopen(..., L"wbx")`、其他 `fopen(..., "wbx")`）、`AutoSave: failed to write output file: <tempPath>`、`AutoSave: failed to replace output file: <path>`；目录或打不开的读目标 `AutoSave: cannot open file: <path>`。任何失败不留下本次临时文件、不删除旧槽；`write` 的工程校验（`ProjectJson::serialize`）在触碰槽文件之前，非法工程抛既有 `ProjectJsonError` 且不改槽。
- 槽是独立文件，不进入 `Project`、`daw.project`、命令/查询接口；`AutoSave::kVersion` 与 `daw.project` 版本独立。

### 18.4 `ProjectJson` 字节入口（SAF 预备）

`io/include/daw/io/project_json.hpp` 增加：

- `static std::vector<std::uint8_t> toBytes(const core::Project& project);` — 返回 `serialize(project)` 文本的 UTF-8 字节数组（与 `serialize` 逐字节相同，无 BOM、无尾随换行以外的字节）；非法工程抛 `ProjectJsonError`（同 `serialize`）。
- `static core::Project fromBytes(std::span<const std::uint8_t> bytes);` — 以 `std::string_view` 视图调用 `read` 的同一实现与同一错误（`Project JSON: ...`）；空数组报既有 `invalid JSON: ...` 错误（与 `read("")` 相同）。
- 用途：Android 壳用 SAF 拿到字节流后调用 `fromBytes`/`toBytes` 读写工程，不经过 `std::filesystem` 路径；`serialize`/`deserialize`/`save`/`loadFile`/`load`/`read` 既有行为与签名不变。

### 18.5 库级生命周期约定（壳的调用契约，非库代码）

Android 壳（不在本仓库）负责应用生命周期、音频焦点、权限与前台服务；本仓库库侧提供下列约定，壳必须按此调用：

1. **设备错误/断连**（AAudio 错误回调，例如 `AAUDIO_ERROR_DISCONNECTED`）：`AaudioDevice` 只把 `running()` 置 false，不在错误回调里停止或关闭流（AAudio 文档禁止）。壳在控制线程观察到 `device->running()` 为 false 后，按 10.6 的对象生命周期约束停止并销毁：`device->stop()`（等待回调退出、关闭流，幂等）必须返回后才能销毁 `PlaybackSession` 与设备（因为设备回调的 `context` 指向会话）；`session->stop()` 可选，在 `device->stop()` 之前或之后皆可（如 CLI 的 `play` 先 `session.stop()` 再 `device->stop()`，`session` 的 `stopPlayback()` 先 `device->stop()` 再销毁会话）。需要继续播放时重新 `createDefaultAudioDevice()` 得到新设备、重新构造 `PlaybackSession`，可先 `locateFrame(上次 positionFrames())` 恢复位置再 `play()`。库不自动重建设备/会话。CLI 的 `play` 等待循环观察 `device->running()`；`session` 在每条命令前清理已退出设备（17.9），不主动重建。
2. **音频焦点丢失/打断（电话、其他应用）**：AAudio 可能使流暂停或断开并触发错误回调。壳应把当前播放视为已停止：记录 `session->positionFrames()`，然后按 (1) 的对象生命周期约束停止并销毁（`device->stop()` 必须返回后才能销毁会话与设备；`session->stop()` 可选，在其前后皆可）；若库仍显示 `running() == true`（焦点丢失未导致错误回调），壳也主动调用上述停止流程，不依赖库自动变 false。焦点恢复后按 (1) 的方式重建设备与会话并 `locateFrame` 到记录位置。
3. **前后台切换**：库不感知前后台、不自动暂停/恢复播放。后台继续播放由壳负责（启动前台服务、持有 `PARTIAL_WAKE_LOCK`、保证进程不被回收）；壳切到后台并选择暂停时按 (2) 停止；切回前台继续时按 (1) 恢复。`daw-core` 无 Android 生命周期 API。
4. **进程被杀与恢复**：壳在每次成功编辑（`Editor::version()` 变化）后调用 `AutoSave::write(slot, editor.project())`（槽路径与时机由壳决定；建议 `<project>.autosave` 或壳的私有目录；SAF 场景用 `ProjectJson::toBytes`/`fromBytes` 经壳的字节存储）；下次启动时若 `AutoSave::exists(slot)` 且 `AutoSave::read(slot)` 成功，壳向用户提供恢复；恢复后以槽内工程构造 `Editor` 继续编辑，`AutoSave::remove(slot)` 清除已恢复的槽。磁盘写槽失败时 `AutoSave::write` 抛 `AutoSaveError`，壳应向用户提示（旧槽保留）。
5. 库侧保证（由 18.2/18.3 与测试覆盖）：`stop()` 幂等且 `noexcept`、返回后宿主回调不再被调用；错误回调后 `stop()`/析构安全；`createAaudioAudioDevice(api)` 用同一函数表可重复调用得到彼此独立的设备实例（假函数表单测覆盖；Android 的 `createDefaultAudioDevice()` 适配层由 `android-arm64` 交叉编译验证，Windows 的 WASAPI 实现保持既有测试）；`AutoSave::read` 只接受完整有效的工程文档。

### 18.6 CLI `autosave` 命令（11.4 / v0.10.0 补充）

| 命令 | 行为 | 输出 |
|---|---|---|
| `daw_cli autosave save <project.json> <slot>` | 参数个数 5（程序名 + `autosave` + `save` + 2 实参）；`loadProject(project.json)`（含迁移提示到 stderr）→ `AutoSave::write(slot, project)` | stdout `autosave: generation=<g>\n`；失败 `error: <message>`、退出码 1 |
| `daw_cli autosave recover <slot> <out.json>` | 参数个数 5；`AutoSave::read(slot)` → `ProjectJson::save(project, out.json)`（原子写、目录规则同 `edit`） | stdout `recovered: generation=<g> tracks=<t> notes=<n> controlEvents=<e>\n`（计数取 `core::summarizeProject`）；失败 `error: <message>`、退出码 1、不写输出 |

- `printUsage` 增加两行：`daw_cli autosave save <project.json> <slot>` 与 `daw_cli autosave recover <slot> <out.json>`（追加在 `session` 行之后）。
- `autosave` 的命令行解析顺序（`run()` 中按顶层命令 `autosave` 单独处理）：
  1. `args.size() < 3`（即裸 `daw_cli autosave`）→ stderr 打印 usage，退出码 2；
  2. `args[2]` 不是 `save`/`recover` → 与顶层未知命令一致：stderr 打印 `unknown command: <sub>` 与 usage，退出码 2；
  3. 子命令参数个数 `args.size() != 5`（例如 `autosave save a`、`autosave save a b c`）→ stderr 打印 usage，退出码 2；
  4. 以上通过后才执行 `loadProject`/`AutoSave::read`，失败走 `error: <message>`、退出码 1。
- 校验顺序与既有命令一致：先上述命令行检查，再 `loadProject`/`AutoSave::read`，再写槽/输出；失败不写槽（`save` 的非法工程在 `AutoSave::write` 的序列化阶段失败，不触碰槽）也不写输出（`recover` 在 `AutoSave::read` 失败时）。
- `autosave recover` 不按 17.2 重算（槽内不含原工程目录）；输出工程中的相对 `audioSources[].path` 原样保留，即按 `out.json` 所在目录解析（与 `edit` 的规则不同，此点由 CLI 文档与测试固定）。

### 18.7 Android NDK 交叉编译（CMake preset）

- `CMakePresets.json`（version 6）增加：
  - configure preset `android-arm64`：`generator: "Ninja"`、`binaryDir: "${sourceDir}/build/android-arm64"`、`cacheVariables`：`"CMAKE_TOOLCHAIN_FILE": "$env{ANDROID_HOME}/ndk/28.2.13676358/build/cmake/android.toolchain.cmake"`、`"ANDROID_ABI": "arm64-v8a"`、`"ANDROID_PLATFORM": "android-26"`、`"ANDROID_STL": "c++_static"`、`"CMAKE_BUILD_TYPE": "Debug"`；
  - build preset `android-arm64`：`configurePreset: "android-arm64"`。
- 顶层 `CMakeLists.txt`：`if(NOT ANDROID)` 才 `add_subdirectory(cli)` 与 `add_subdirectory(tests)`；`core`/`io`/`engine`/`platform` 始终加入。`MINGW` 静态链接选项只在 `MINGW` 生效（不变）。
- `platform/CMakeLists.txt`：`if(ANDROID)` → `src/aaudio_device.cpp` + `src/audio_device_aaudio.cpp` + `target_link_libraries(daw_platform PRIVATE aaudio)`；`elseif(WIN32)` → WASAPI 源 + `src/aaudio_device.cpp` + `ole32 avrt uuid`；`else()` → `src/audio_device.cpp` + `src/aaudio_device.cpp`。
- 不在 `.github/workflows/ci.yml` 增加 job（CI 仍只跑 `ubuntu-latest` `dev` preset，ADR-0011 决策 4）。
- 环境依赖：`ANDROID_HOME` 环境变量指向 Android SDK（本机 `D:\dev\android-sdk`，NDK `28.2.13676358`）；`CLAUDE.md` 记录该 preset 与命令。

### 18.8 已确认的设计点（2027-01-01 冻结）

1. v0.10.0 只做阶段 8 的库级部分（AAudio 后端、自动保存与含字节入口的恢复、生命周期约定、NDK 交叉编译 preset）；真机播放与前后台切换留待未来的 Android 壳验收（ADR-0011 决策 1）。
2. 音频后端选 NDK 自带 AAudio（API 26+），不引入 Oboe 或其它依赖；AAudio C API 以可注入函数表 `AaudioApi` 形式暴露，`AaudioDevice` 在所有平台编译并用假函数表单测，真实适配层仅 `ANDROID` 编译（ADR-0011 决策 2）。
3. AAudio 数据回调按 `bufferFrames_` 分块调用宿主回调以维持 10.2「宿主回调 `frames <= info().bufferFrames`」契约；错误回调只置 `running()` 为 false；断连后由调用方 `stop()` 并重新创建设备（ADR-0011 决策 3）。
4. 不在 CI 增加 Android NDK job；由开发机的 `android-arm64` preset 验证交叉编译（ADR-0011 决策 4）。
5. 自动保存是独立槽文件（`format: "daw.autosave"`、`version: 1`、代际号、时间戳、完整 `daw.project` 文本），写用 17.1 原子规则，读只接受完整有效工程；不持久化 undo 历史（ADR-0011 决策 5）。
6. `ProjectJson::toBytes`/`fromBytes` 字节入口供 SAF 等壳层使用；`daw.project` JSON 与 schema 不变（ADR-0011 决策 6）。
7. 生命周期约定为壳的调用契约（18.5），库不自动暂停/恢复/重建；`stop()` 幂等、返回后不再调用宿主回调、错误回调后安全；`createAaudioAudioDevice(api)` 可重复创建独立设备（假函数表单测）；库侧只保证设备对象行为与自动保存 API（ADR-0011 决策 7）。
8. CLI 增加 `autosave save`/`autosave recover` 以便黑盒验收；不改命令 JSON 与查询 op（ADR-0011 决策 8）。
