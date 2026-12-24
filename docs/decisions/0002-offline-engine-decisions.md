# ADR-0002：离线引擎（v0.3.0）的关键决策

- 状态：已确认（2026-12-24 冻结）
- 背景：`docs/roadmap.md` 第 1 阶段（v0.3.0 离线引擎）要把 `Project` 离线渲染成 WAV，数据模型见 `docs/data-models.md` 第 9 节。

## 决策 1：离线渲染只经 RenderSnapshot，不直接读 Project

- `buildRenderSnapshot(const Project&)` 生成只读、扁平的 `RenderSnapshot`：速度表归一化、轨道参数（`audible` 由 mute/solo 算好、`instrument` 查内置表解析成 `SynthPreset`）、automation 只留 `gain`/`pan`，音符展开为绝对 tick 的 `NoteOn`/`NoteOff`（按 Clip 播放窗口裁剪，带 `noteInstance`）。
- `Renderer` 与 `renderOffline` 只接收 `RenderSnapshot`，不接收 `Project`；引擎不写 `Project`。
- `buildRenderSnapshot` 遇到未知 `instrument.id`/`preset` 直接抛错；控制事件不进入快照。

理由：快照是控制线程与音频线程的边界；将来实时播放复用同一快照与同一 `Renderer`；引擎不依赖可编辑文档细节（Clip 窗口在构建时就裁剪掉）。

被否方案：引擎直接读 `Project`（实时路径要做字符串查找、结构容易变，无法保证不可变）；在 `prepare` 阶段再裁剪窗口（事件表在构建阶段就该定型）。

## 决策 2：tick → sample 用 TempoMap 绝对换算，与块大小无关

- `Renderer::prepare` 用 `core::TempoMap::framesForTick(tick, sampleRate)`（v0.2.0 已有的 `core/tempo_map.hpp`）把事件 tick 换成采样点位置；包络时间（秒）换采样数 `llround(seconds × sampleRate)`。
- 逐块渲染的所有状态（`phase`、`envelope`、`age`、事件游标、`Voice` 池）都跟绝对采样点位置走，不按块累加。
- 结果：同一快照、同一 `RenderConfig`，不同 `blockSize`（例如 32/64/512）渲染结果逐样本一致；相同输入重复渲染结果逐字节一致。

被否方案：按块累加时间（取整误差会漂移，且依赖块大小）。

## 决策 3：v0.3.0 只做一个内置 preset（`default`），控制事件不消费（留到阶段 4）

- 只内置 `builtin.synth` / `default`：正弦波、起音 5ms、衰减 80ms、保持 0.70、释放 50ms、不滤波。其他 preset 与 `track.instrument` 的未知值在快照构建时报错；更多 preset 以后作为纯数据扩展。
- 控制事件（`controlEvents`：CC、PitchBend 等）在 v0.3.0 不进入事件流、不消费；`RenderEventKind` 与 `RenderEvent.controller/value` 为阶段 4「MIDI 语义补全」预留（枚举数值顺序即同 tick 排序语义）。
- 混音：轨道静态 `gain`/`pan`（balance law，即声像平衡律）与 mute/solo（`audible`），无插入效果、无总线（bus）；每个 `Voice` 固定余量 0.1 为叠加留出余量；不做软削波（soft clip）。
- 自动化渲染：`gain`/`pan` 点按 sample 线性插值，覆盖静态值；首点前取首点、末点后取末点。
- 总帧数：最后一个 `NoteOff` 的采样点 + 该轨 `releaseSamples`，多轨取最大值；空工程 0 帧（WAV 仅 44 字节头）。

理由：先跑通「快照 → 调度 → 合成 → 混音 → WAV」骨架，让时间、事件配对、确定性、块大小无关这些结构性问题被测试钉住；CC 语义（踏板状态机、弯音、通道增益平滑）是一整批独立功能，留到阶段 4（MIDI 语义补全）。

被否方案：v0.3 一次做多个 preset 与 CC 消费（拖长验收，且和骨架正确性无关）。

## 决策 4：新建 `engine` 模块与 `io` 的 WAV 写出，`cli` 只做接线

- `engine/` 模块（当前为空，仅有 `.gitkeep`）新增 `render_snapshot` / `renderer` / `synth_preset`；只依赖 `core`，不做文件 I/O。
- `io/` 新增 `WavWriter`：16-bit PCM、立体声、44 字节 RIFF 头、小端；空工程写 44 字节头。
- `cli/` 新增 `render <project.json> <out.wav>`：读取工程（含 v1 迁移提示）→ 快照 → `renderOffline` → `WavWriter::save`；失败 `error: ...` 非 0。
- `core` 不改（`TempoMap` 已存在）；不改 `Project` 模型。

被否方案：把 WAV 写进 `engine`（违反“I/O 在边界”红线）；把 `renderOffline` 放 `io`（渲染不碰文件）。
