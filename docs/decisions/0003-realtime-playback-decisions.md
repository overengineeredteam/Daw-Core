# ADR-0003：实时播放（v0.4.0）的关键决策

- 状态：已确认（2026-12-25 冻结）
- 背景：`docs/roadmap.md` 第 2 阶段（v0.4.0 实时播放）要把 `Project` 实时送到音频设备播放。数据模型见 `docs/data-models.md` 第 10 节。

## 决策 1：实时播放复用 `Renderer` 与 `RenderSnapshot`，不建第二套渲染路径

- `PlaybackSession` 内部持有 `RenderProgram { RenderSnapshot snapshot; ClickTrack click; Renderer renderer; RenderProgram* retireNext; }`（声明顺序保证 `renderer` 先析构、引用的 `snapshot` 后析构）。
- `Renderer` 只新增 `locate(frame)`、`frameForTick(tick)`、`positionFrames()` 三个方法；`prepare` 额外把 `TempoMap` 保存为成员；`renderBlock`、合成、混音、automation、`totalFrames` 语义不变。
- 流式结果与 `renderOffline` 逐样本一致（无循环、无节拍器、无定位时）。

理由：路线图设计原则“实时与离线复用同一条块渲染路径”；离线测试已经钉住渲染语义，实时层只负责调用节奏。

被否方案：实时单独实现一套调度（两套语义漂移，测试翻倍）。

## 决策 2：`AudioDevice` 抽象放 `platform`，Windows 用 WASAPI 共享模式，其他平台抛错

- `platform/include/daw/platform/audio_device.hpp`：`AudioDeviceInfo`、`AudioRenderCallback`、`AudioDevice`（纯虚方法 + 虚析构）、`createDefaultAudioDevice()`；只依赖标准库与 OS API。
- Windows 后端（只在 Windows 编译）：WASAPI 共享模式、事件驱动、float32 双声道交错；`start` 顺序 `Initialize`（20 ms）→ `GetBufferSize()` 更新 `info().bufferFrames` → `SetEventHandle` → 按 `bufferFrames` 预填首个缓冲 → `Start` → 启动设备线程（线程循环先查停止标志，再 `WaitForSingleObject(hEvent, 100 ms)`（有限超时；超时后回到循环顶重查停止标志），事件返回后再查一次停止标志，然后按 `GetCurrentPadding` 可用帧数回调，`frames` 可为 1..`bufferFrames`）；Pro Audio 线程优先级（失败可忽略）；混音格式非 float32/双声道/32 位时 `start` 抛 `std::runtime_error`；`stop` 置停止标志、`SetEvent` 唤醒、join 线程后不再回调；`stop` 后再 `start` 抛错；析构自动 `stop`。
- 非 Windows：`createDefaultAudioDevice()` 抛 `std::runtime_error`；Linux CI 可编译（Windows 源文件不参与编译），测试用假设备（`FakeDevice`）驱动 `PlaybackSession::render`。
- **Android 后端与 NDK 交叉编译挪到阶段 8（Android 音频后端）**；CI 保持 `ubuntu-latest`，不加 Windows job（Windows 后端由开发机 `cmake --build --preset dev` 编译 + `daw_cli play` 手工听音验证）。

理由：Windows 是当前开发环境；共享模式无需管理员权限；接口抽象让后续 Oboe 后端不改 engine/CLI 上层。

被否方案：放进 `engine`（违反架构红线 9：`platform` 只依赖标准库和 OS API、不依赖 core/engine/io，依赖方向不得反向）；v0.4 一起做 Android/NDK（需要装 NDK，属全局依赖，且与实时逻辑正确性无关）。

## 决策 3：走带/循环/节拍器是会话状态，不进 `Document`

- `PlaybackSession` 的播放/停止/位置/循环/节拍器开关都是会话原子状态；不进 `Document`、undo、工程 JSON、`RenderSnapshot`。
- 控制线程用请求标志（`playRequested_`、`stopRequested_`）与 `locateRequest_` 请求动作；音频线程在 `render` 块边界处理请求并写块级状态（`playing_`、`finished_`、`positionFrames_`）；`playing_`/`finished_`/`positionFrames_`/`totalFrames_` 只由音频线程写（单写者），`play()` 只置 `playRequested_`、不改 `finished_`；音频线程在块边界按当时的 `finished_` 决定重新开始还是继续。控制线程不直接调用 `active_` 程序的 `Renderer`；`play()` 重新开始时由音频线程在块边界用 `frameForTick` 计算循环起点。
- 循环点用 tick（音乐时间），每次渲染用当前程序 `Renderer::frameForTick` 换成帧；`endFrame` 截到 `totalFrames`；位置在循环区间外时块边界跳到 `startFrame`。
- `ClickTrack` 与 `Renderer` 同在 `RenderProgram` 内，由控制线程 `prepare`（可分配）；音频线程只做 `reset`/`mix`。节拍器不进入 `renderOffline` 与 WAV。

理由：走带与保存/监听不进撤销栈（`docs/roadmap.md` 第 5 节设计原则）；工程 JSON 保持纯音乐内容。

被否方案：把循环与节拍器写进 `Project`（污染模型、每个会话不同状态要进 undo）。

## 决策 4：不追音、不淡入淡出；`stop` 只停推进

- `Renderer::locate(frame)`：清空 `Voice` 池（含 `filterState`）、事件游标移到第一个 `sample >= 位置`、automation 游标复位到定位位置（可测试不变量见 10.3）；正在响的音符直接停止，不补触发。
- `PlaybackSession` 的定位、循环回绕、快照切换都调用 `locate`；`stop()` 不调用 `locate`：只停止推进、保留位置与 voice（保留停止时的 voice 状态），再 `play()` 从停止位置继续（无前序尾音时与离线切片一致）。
- 不做 fade-in/fade-out、不做交叉淡化；快照切换保持 `positionFrames`（不截断），新程序 `locate` 到该位置。

理由：先保证正确性（状态复位、位置保留、确定性）；淡化与 note chase 是独立后续功能。

被否方案：v0.4 做交叉淡化/note chase（拖长验收，且需要新数据模型）。

## 决策 5：线程边界与无锁退役

- 控制线程：构造/析构会话（析构释放 `active_`、`pending_` 与退休链）、`play`/`stop`/`locateFrame`/`setLoop`/`clearLoop`/`setMetronomeEnabled`/`updateSnapshot`/`collectRetired`、状态查询；`RenderProgram` 只在控制线程 `new`/`delete`。
- 音频线程：`PlaybackSession::render`（设备回调调用）；独占 `active_` 程序与 `ClickTrack` 内部状态；只调用 `Renderer::locate`/`renderBlock`、`ClickTrack::reset`/`mix`、原子交换与退休栈入栈，不分配、不加锁、不 I/O、不抛异常、不 delete。
- 原子协议：所有会话原子量均为 `is_always_lock_free` 的基本类型（`bool`、`int`、`std::uint64_t`、`core::Tick`、指针；`static_assert` 固定），不使用 `std::atomic<大结构体>`。
- `pending_`：控制线程 `exchange(newProgram, acq_rel)` 发布并释放返回的旧指针（非空时）；音频线程 `exchange(nullptr, acq_rel)` 取走。`retiredHead_`：音频线程 CAS 循环入栈（成功 `acq_rel`、失败 `relaxed`；节点只入栈一次、不复用，因此无需标签指针防 ABA）；控制线程 `exchange(nullptr, acq_rel)` 一次取走整条链释放。`locateRequest_`/`metronomeResetRequest_`/`playRequested_`/`stopRequested_` 由控制线程 `store(true)`/`store(帧号)`，音频线程 `exchange` 取走。
- 设备 `stop()` join 音频线程后才能销毁会话与设备（回调的 `context` 指向会话）；`PlaybackSession` 析构不调用设备 `stop`。

理由：`CLAUDE.md` 架构红线 3、8（实时线程纪律、线程边界）；对象生命周期由控制线程管理，避免音频线程 delete 导致未定义行为。

被否方案：互斥锁保护程序切换（音频线程加锁违反红线）；智能指针原子共享（引用计数在音频线程释放可能触发 delete）。

## 决策 6：CLI 只加最小 `play`；`session` 交互式命令留到阶段 3

- `daw_cli play <project.json> [--seconds N]`：加载工程 → 快照 → `createDefaultAudioDevice` → 读 `info()` → 构造 `RenderConfig{sampleRate, bufferFrames}` 与 `PlaybackSession` → `device.start(&PlaybackSession::renderCallback, &session)` → `session.play()`（`start` 成功后读更新后的 `info()`）；stdout 固定两行摘要（`device: ...`、`playback: ...`）；`--seconds N`（正浮点数，`N <= 0` 或非数字归参数错误）到时停止；未提供 `--seconds` 时等待播完或 Ctrl+C；三条结束路径都先 `device.stop()` 再销毁会话与设备。
- 不做 `daw_cli session` 的 `play`/`stop`/`loop`/`metronome` 交互命令（阶段 3「命令/查询入口完善」与 CLI 完善一起做）。

理由：`play` 足够手工验证 WASAPI 与实时会话；交互式命令要等命令/查询入口统一设计。

被否方案：v0.4 直接做 `session` 全套（范围膨胀，且阶段 3 会重构 CLI 入口）。
