# ADR-0005：MIDI 语义补全（v0.6.0）的关键决策

- 状态：草案（2026-12-26 初稿，待评审确认后冻结）
- 背景：`docs/roadmap.md` 第 4 阶段（v0.6.0 MIDI 语义补全）要补齐引擎对控制事件的消费；数据模型见 `docs/data-models.md` 第 12 节。模型（v0.2.0）已存储全部 5 种控制事件（`control_change`、`pitch_bend`、`program_change`、`poly_pressure`、`channel_pressure`），v0.3.0 明确引擎不消费（ADR-0002 决策 3），`RenderEventKind::ControlChange`/`PitchBend` 与 `controller`/`value` 字段已预留。

## 决策 1：只消费 CC7、CC11、CC64、Pitch Bend 四项；其余控制事件保持「存储但不消费」

- 进入 `events` 并消费的只有：`control_change` 的 `number == 7`/`11`/`64`，以及 `pitch_bend`。
- `program_change`、`poly_pressure`、`channel_pressure` 与其他 CC 编号保持 v0.3.0 行为：模型存储、JSON/SMF 往返、命令与查询可用，但 `buildRenderSnapshot` 不展开、引擎不响应。
- 理由：这四项都有**公认的唯一语义**且能直接落到现有 `SynthPreset`/`Voice` 能力上：
  - CC7（channel volume）× CC11（expression）→ 通道增益，落到「混音增益」；
  - CC64（延音踏板）→ NoteOff 后的释放时机与总帧数，落到「voice 生命周期」；
  - Pitch Bend → 频率乘数，落到 `phaseIncrement`。
  其余事件依赖尚未建好的底层：CC1/CC71/CC74 需要合成器有可调制参数（LFO、滤波包络、亮度）；Program Change 需要多 preset 的音色系统（v0.3 只有一个内置 preset）；压力（Channel/Poly Pressure）映射什么取决于合成器设计，没有公认唯一语义，提前定会写死未来的设计。
- 被否方案：一次消费所有 CC / 压力（无明确语义，需要为合成器加新参数，扩大范围且易写死设计）；把压力映射成音量（自创规则，与 MIDI 惯例不一致）。

## 决策 2：控制事件是通道级状态，跨轨道共享；轨道 gain/pan 与通道增益相乘

- 通道状态（踏板按下、弯音比率、CC7/CC11 目标与平滑增益）按通道下标 0..15 维护在 `Renderer` 内，**不按轨道分开**；同一通道上的所有轨道共享。
- `Track.channel` 只用于命令层给新音符事件默认通道（`add_notes` 省略 channel 时取它）；渲染按音符/控制事件携带的 `channel`。
- `muted` 轨道的控制事件仍改通道状态，因此影响同通道的 audible 轨道（与旧仓库的已确认行为一致）。
- 混音顺序：voice 输出 → 轨道静态 gain/pan（与 automation）→ 通道增益；`audible == false` 轨道仍贡献 0。
- 理由：MIDI 的 CC/Pitch Bend 本来就是通道级消息（一个通道一个控制值），与「轨道」无关；如果按轨道存状态，同一通道的两条轨道会得到不同 CC 值，违背 MIDI 语义。
- 被否方案：按轨道隔离控制状态（与 MIDI 语义不符，且两个轨道同一通道时行为无法定义）。

## 决策 3：CC7/CC11 用 5 毫秒一阶平滑，`locate` 直接置目标值

- 通道增益目标 = `(CC7 / 127) × (CC11 / 127)`，默认 1.0。
- 平滑系数 `gainSmoothing = 1 − exp(−1 / (0.005 × sampleRate))`（5 毫秒一阶）；每采样点 `channelGain += gainSmoothing × (target − channelGain)`，在事件所在采样点的平滑步里用新目标。
- `locate(frame)`：`volume`/`expression` 取定位点之前（严格小于 `frame`）最后一个 CC7/CC11 的值，`channelGainTarget = volume × expression`，`channelGain = channelGainTarget`（不重建平滑历史）。
- 理由：直接跳变会爆音；5ms 是常见去拉链（zipper）时间常数且与旧仓库 D-020 相同；`locate` 不重建历史是为了保持「定位后样本等于离线切片」的不变量。
- 被否方案：无平滑（爆音）；`locate` 从 1.0 重新平滑（定位后与离线不一致）。

## 决策 4：CC64 阈值 64、不做半踏板；未抬起时在工程最后一个 NoteOff 的 sample 视为抬起

- `value >= 64` 视为按下，否则抬起。
- `NoteOff` 时踏板按下 → voice 标记 `sustained = true`，不进入释放（包络按 age 继续）；踏板抬起 → 该通道所有 `active && !releasing && sustained` 的 voice 进入释放；其他通道不受影响。
- 踏板一直未抬起：在工程最后一个 NoteOff 的 sample 视为抬起（仅影响渲染事件与总帧数，不产生新事件）。
- 理由：标准 MIDI 踏板语义；不做半踏板（半踏板是音源/DAW 扩展，非标准）；兜底保证总帧数有限。
- 被否方案：不做兜底（踏板永不抬起时总帧数无穷）；按轨道状态延音（违背决策 2）。

## 决策 5：Pitch Bend 固定 ±2 半音、立即生效

- `ratio = 2^(((value − 8192) / 8192) × 2 / 12)`，`value` 0..16383、中心 8192 → 1.0、范围 ±2 半音；立即生效（不平滑）。
- 所有正在发声与后续新起的该通道 voice 每采样点 `phase += phaseIncrement × ratio`。
- 理由：±2 半音是 MIDI 默认范围（RPN 0 可改，但本仓库不做 RPN）；立即生效符合弯音轮直觉。
- 被否方案：让 preset/轨道配置弯音范围（引入新模型字段与命令，超出本阶段）；平滑弯音（与 MIDI 弯音轮即时响应不符）。

## 决策 6：事件顺序沿用枚举数值；总帧数按 `lastRelease` 规则

- 同一 sample 的处理顺序：`ControlChange` → `PitchBend` → `NoteOff` → `NoteOn`（`RenderEventKind` 数值 0..3 已定义）。
- 总帧数：按每轨 `lastRelease[t]` 计算（12.4 节规则）：NoteOff 若被踏板延音不更新 `lastRelease`；踏板抬起时更新该轨 `lastRelease`；未抬起按兜底；`totalFrames = max(lastRelease[t] + releaseSamples)`；没有任何 NoteOff 的工程为 0。
- 理由：同 sample 顺序是 v0.2.0 建模时就固定的；把 CC64 抬起排在 NoteOff 前，使「同 sample 的 CC64 抬起 + NoteOff」不再被延音，行为可预测；`lastRelease` 规则在无 CC64 时退化为 v0.3.0 的「最后 NoteOff + releaseSamples」。
- 被否方案：改变事件排序让 NoteOn 先于控制事件（破坏既有排序与测试）；把踏板延音的释放点算在「工程最后事件」而不是抬起 sample（总帧数偏长）。

## 决策 7：不改模型/JSON/命令/CLI/合成器参数；SysEx 仍不进入模型

- 本版本 `engine` 内新增展开与通道状态；`Project`/`ControlEvent`/`daw.project` v2/命令 JSON/命令集/CLI/`SynthPreset` 都不变。
- `program_change`/`poly_pressure`/`channel_pressure` 的存储、往返、命令与查询已由 v0.2.0 提供（补测试已有），引擎不消费。
- **SysEx 不进入模型**：保持 v0.1.0 「跳过并计数（`sysexCount`/`sysexEvents` + warning）」；需要无损 SysEx 往返时另做模型升级（新事件类型、id 前缀、JSON 版本迁移），本版本不做。
- 与旧仓库的差别：旧仓库有 sustained voice/CC64 与 `locate` 恢复的先行实现（v0.4 时的旧代码），本仓库按冻结设计重写，不复用旧库代码。
- 理由：阶段 4 的范围是「引擎 MIDI 语义」；模型/JSON/命令在 v0.2.0 已覆盖这 5 种事件；SysEx 需要模型升级，成本大于收益。
- 被否方案：v0.6 一起做 SysEx 存储（模型 v3 + JSON 迁移 + 验收套件更新，范围膨胀）；给 Program Change 加预设切换（需要多 preset 与映射规则，属后续阶段）。
