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
- `muted` 轨道的控制事件仍改通道状态，因此影响同通道的 audible 轨道（通道状态与 `audible` 无关）。
- 混音顺序：voice 输出 → 轨道静态 gain/pan（与 automation）→ 通道增益；`audible == false` 轨道仍贡献 0。
- 理由：MIDI 的 CC/Pitch Bend 本来就是通道级消息（一个通道一个控制值），与「轨道」无关；如果按轨道存状态，同一通道的两条轨道会得到不同 CC 值，违背 MIDI 语义。
- 被否方案：按轨道隔离控制状态（与 MIDI 语义不符，且两个轨道同一通道时行为无法定义）。

## 决策 3：CC7/CC11 用 5 毫秒一阶平滑，`locate` 直接置目标值

- 通道增益目标 = `(CC7 / 127) × (CC11 / 127)`，默认 1.0。
- 平滑系数 `gainSmoothing = 1 − exp(−1 / (0.005 × sampleRate))`（5 毫秒一阶）；每采样点 `channelGain += gainSmoothing × (target − channelGain)`，在事件所在采样点的平滑步里用新目标。
- `locate(frame)`：`volume`/`expression` 取定位点之前（严格小于 `frame`）最后一个 CC7/CC11 的值，`channelGainTarget = volume × expression`，`channelGain = channelGainTarget`（不重建平滑历史）。
- 理由：直接跳变会爆音；5ms 是常见去拉链（zipper，音量突变时的咔嗒声）时间常数；`locate` 直接把 `channelGain` 置为 `channelGainTarget` 是为了让定位后的状态由目标值确定、不需要为每通道保存平滑轨迹。代价是 CC7/CC11 平滑过渡期间 `locate` 之后的重放与「从 0 离线渲染到该点再继续」不逐样本一致（离线在定位点处仍在平滑途中，`locate` 直接到目标值）。
- 被否方案：无平滑（爆音）；`locate` 从 1.0 重新平滑（与定位点之前已发生的 CC7/CC11 不符）；为每个通道保存完整平滑轨迹并在 `locate` 时重放到定位点（内存/复杂度不划算，且本仓库 `locate` 的既有语义就是「不重建历史、直接到状态」）。

## 决策 4：CC64 阈值 64、不做半踏板；未抬起时在工程最后一个 NoteOff 的 sample 视为抬起

- `value >= 64` 视为按下，否则抬起。
- `NoteOff` 时踏板按下 → voice 标记 `sustained = true`，不进入释放（包络按 age 继续）；踏板抬起 → 该通道所有 `active && !releasing && sustained` 的 voice 进入释放；其他通道不受影响。
- 踏板一直未抬起：在工程最后一个 NoteOff 的 sample 视为抬起。实现上不产生快照事件（不进入 `snapshot.events`）；`prepare` 在内部 `scheduled_` 末尾追加一条合成 `ControlChange(64, 0)`（`sample = 工程最后一个 NoteOff 的 sample`）再 `stable_sort`，渲染与总帧数都走同一路径。
- 理由：标准 MIDI 踏板语义；不做半踏板（半踏板是音源/DAW 扩展，非标准）；兜底保证总帧数有限。
- 被否方案：不做兜底（踏板永不抬起时总帧数无穷）；按轨道状态延音（违背决策 2）。

## 决策 5：Pitch Bend 固定 ±2 半音、立即生效

- `ratio = std::exp2(((static_cast<double>(value) − 8192.0) / 8192.0) × 2.0 / 12.0)`，`value` 0..16383、中心 8192 → 1.0、范围约 ±2 半音（`value = 16383` 时为 `2^(0.999877…×2/12) ≈ 1.1224462`，不是恰好 `2^(2/12)`；分母固定为 8192）；立即生效（不平滑）。
- 所有正在发声与后续新起的该通道 voice 每采样点 `phase += phaseIncrement × ratio`。
- 理由：±2 半音是 MIDI 默认范围（RPN 0 可改，但本仓库不做 RPN）；立即生效符合弯音轮直觉。
- 被否方案：让 preset/轨道配置弯音范围（引入新模型字段与命令，超出本阶段）；平滑弯音（与 MIDI 弯音轮即时响应不符）；把分母改成 8191 以让 16383 恰为 `2^(2/12)`（破坏中心 8192 与 0..16383 范围的不对称，且与常见实现不一致）。

## 决策 6：事件顺序沿用枚举数值；总帧数按 `hasRelease`/`lastRelease` 规则

- 同一 **tick** 的处理顺序：`ControlChange` → `PitchBend` → `NoteOff` → `NoteOn`（`RenderEventKind` 数值 0..3 已定义）；`prepare` 的 `scheduled_` 只按 `sample` 稳定排序，所以同一 sample 内保持快照 `events` 顺序（`tick` 升序、同 tick 按 kind）；不同 tick 的事件被取整折叠到同一 sample 时按 tick 先后处理。
- 总帧数：按 12.4 的 `hasRelease[t]`/`lastRelease[t]` 规则：NoteOff 若被踏板延音不更新 `lastRelease`/`hasRelease`；踏板抬起时更新该轨 `lastRelease`/`hasRelease`；踏板未抬起时由 `prepare` 追加合成 `ControlChange(64, 0)`（`sample = 工程最后一个 NoteOff 的 sample`，不入快照）兜底，渲染与总帧数都走同一路径；`totalFrames = max over t with hasRelease[t] of (lastRelease[t] + releaseSamples)`；没有任何 NoteOff 的工程为 0。显式布尔量 `hasRelease` 不用 0 哨兵（避免 NoteOff 恰在 sample 0 时被误判）。
- 理由：同 tick 顺序是 v0.2.0 建模时就固定的；把 CC64 抬起排在 NoteOff 前，使「同 tick 的 CC64 抬起 + NoteOff」不再被延音，行为可预测；`lastRelease` 规则在无 CC64 时退化为 v0.3.0 的「最后 NoteOff + releaseSamples」。`prepare` 的兜底合成事件使渲染（12.3）与总帧数（12.4）两条路径一致，不出现「总帧数按释放算、渲染却硬截断」的差异。
- 被否方案：改变事件排序让 NoteOn 先于控制事件（破坏既有排序与测试）；把踏板延音的释放点算在「工程最后事件」而不是抬起 sample（总帧数偏长）；在 `renderBlock` 里每采样点判断兜底而不在 `prepare` 生成合成事件（渲染与 `locate` 点表两处要各自实现同一逻辑，易错）。

## 决策 7：不改模型/JSON/命令/CLI/合成器参数；SysEx 仍不进入模型

- 本版本 `engine` 内新增展开与通道状态；`Project`/`ControlEvent`/`daw.project` v2/命令 JSON/命令集/CLI/`SynthPreset` 都不变。
- `program_change`/`poly_pressure`/`channel_pressure` 的存储、往返、命令与查询已由 v0.2.0 提供（补测试已有），引擎不消费。
- **SysEx 不进入模型**：保持 v0.1.0 「跳过并计数（`sysexCount`/`sysexEvents` + warning）」；需要无损 SysEx 往返时另做模型升级（新事件类型、id 前缀、JSON 版本迁移），本版本不做。
- 实现方式：`buildRenderSnapshot` 的事件排序改为 `std::stable_sort`（同 tick 同 kind 的控制事件保持插入顺序）；`Renderer::Impl::ScheduledEvent` 新增 `controller`/`value` 字段；`Renderer::prepare` 校验进入 `scheduled_` 的全部事件（`trackIndex`、`channel`、`controller`、`value`），防止手工构造的 `RenderSnapshot` 越界。
- 理由：阶段 4 的范围是「引擎 MIDI 语义」；模型/JSON/命令在 v0.2.0 已覆盖这 5 种事件；SysEx 需要模型升级，成本大于收益。
- 被否方案：v0.6 一起做 SysEx 存储（模型 v3 + JSON 迁移 + 验收套件更新，范围膨胀）；给 Program Change 加预设切换（需要多 preset 与映射规则，属后续阶段）。
