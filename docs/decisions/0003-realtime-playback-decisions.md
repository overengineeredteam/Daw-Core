# ADR-0003：实时播放（v0.4.0）的关键决策

- 状态：草案（待确认后冻结）
- 背景：`docs/roadmap.md` 第 2 阶段（v0.4.0 实时播放）要把 `Project` 实时送到音频设备播放。数据模型见 `docs/data-models.md` 第 10 节。

## 决策 1：实时播放复用 `Renderer` 与 `RenderSnapshot`，不建第二套渲染路径

- `PlaybackSession` 内部持有 `RenderProgram { RenderSnapshot, prepare 过的 Renderer }`。
- `Renderer` 只新增 `locate(frame)`、`frameForTick(tick)`、`positionFrames()` 三个方法；`renderBlock`、合成、混音、automation、`totalFrames` 语义不变。
- 流式结果与 `renderOffline` 逐样本一致（无循环、无节拍器、无定位时）。

理由：路线图设计原则“实时与离线复用同一条块渲染路径”；离线测试已经钉住渲染语义，实时层只负责调用节奏。

被否方案：实时单独实现一套调度（两套语义漂移，测试翻倍）。

## 决策 2：`AudioDevice` 抽象放 `platform`，Windows 用 WASAPI 共享模式，其他平台抛错

- `platform/include/daw/platform/audio_device.hpp`：`AudioDeviceInfo`、`AudioRenderCallback`、`AudioDevice`、`createDefaultAudioDevice()`；只依赖标准库与 OS API。
- Windows 后端：WASAPI 共享模式、事件驱动、float32 双声道交错、缓冲请求 20 ms、Pro Audio 线程优先级（失败可忽略）。
- 非 Windows：`createDefaultAudioDevice()` 抛 `std::runtime_error`；Linux CI 可编译，测试用假设备（`FakeDevice`）驱动 `PlaybackSession::render`。
- **Android 后端与 NDK 交叉编译挪到阶段 8（Android 音频后端）**；CI 保持 `ubuntu-latest`，不加 Windows job（Windows 后端由开发机 `cmake --build --preset dev` 编译 + `daw_cli play` 手工听音验证）。

理由：Windows 是当前开发环境；共享模式无需管理员权限；接口抽象让后续 Oboe 后端不改 engine/CLI 上层。

被否方案：放进 `engine`（违反“平台 API 不进 engine”与依赖方向红线）；v0.4 一起做 Android/Ndk（需要装 NDK，属全局依赖，且与实时逻辑正确性无关）。

## 决策 3：走带/循环/节拍器是会话状态，不进 `Document`

- `PlaybackSession` 的 `playing`、`finished`、`positionFrames`、`loop`、`metronomeEnabled` 都是会话/原子状态；不进 `Document`、undo、工程 JSON、`RenderSnapshot`。
- 循环点用 tick（音乐时间），每次渲染用当前程序 `Renderer::frameForTick` 换成帧；`endFrame` 截到 `totalFrames`。
- 节拍器 `ClickTrack` 是音频线程内状态：控制线程 `prepare` 生成拍点与波形，音频线程 `reset`/`mix`；不进入 `renderOffline` 与 WAV。

理由：走带与保存/监听不进撤销栈（`docs/roadmap.md` 第 5 节设计原则）；工程 JSON 保持纯音乐内容。

被否方案：把循环与节拍器写进 `Project`（污染模型、每个会话不同状态要进 undo）。

## 决策 4：不追音、不淡入淡出；停止/定位立即截断

- `Renderer::locate(frame)`：清空 `Voice` 池、滤波状态、automation 游标，事件游标移到第一个 `sample >= frame`；正在响的音符直接停止，不补触发。
- `PlaybackSession` 的停止、定位、循环回绕、快照切换都用 `locate`；不做 fade-in/fade-out、不做交叉淡化。
- 快照切换保持 `positionFrames`；新程序 `locate(positionFrames)`。

理由：先保证正确性（状态复位、位置保留、确定性）；淡化与 note chase 是独立后续功能。

被否方案：v0.4 做交叉淡化/note chase（拖长验收，且需要新数据模型）。

## 决策 5：线程边界与无锁退役

- 控制线程：构造会话、`play`/`stop`/`locateFrame`/`setLoop`/`clearLoop`/`setMetronomeEnabled`/`updateSnapshot`/`collectRetired`、状态查询。
- 音频线程：`PlaybackSession::render`（设备回调调用）；独占 `active` 程序与 `ClickTrack` 内部状态；只做原子交换、无锁退休栈入栈（CAS 循环），不分配、不加锁、不 I/O、不抛异常、不 delete。
- `pending` 原子指针发布新程序；音频线程 `exchange(nullptr)` 取走；被替换的旧 pending 由控制线程释放；旧 `active` 压入 `retiredHead` 栈，控制线程 `collectRetired()` 取走并释放。
- 设备 `stop()` join 音频线程后才能销毁会话、设备与快照。

理由：`CLAUDE.md` 架构红线 3、8（实时线程纪律、线程边界）；对象生命周期由控制线程管理，避免音频线程 delete 导致未定义行为。

被否方案：互斥锁保护程序切换（音频线程加锁违反红线）；智能指针原子共享（引用计数在音频线程释放可能触发 delete）。

## 决策 6：CLI 只加最小 `play`；`session` 交互式命令留到阶段 3

- `daw_cli play <project.json> [--seconds N]`：加载工程 → 快照 → 会话（`RenderConfig` 取设备 `sampleRate` 与 `bufferFrames`）→ `createDefaultAudioDevice` → `start`；`--seconds` 到时停止；Ctrl+C 退出。
- 不做 `daw_cli session` 的 `play`/`stop`/`loop`/`metronome` 交互命令（阶段 3「命令/查询入口完善」与 CLI 完善一起做）。

理由：`play` 足够手工验证 WASAPI 与实时会话；交互式命令要等命令/查询入口统一设计。

被否方案：v0.4 直接做 `session` 全套（范围膨胀，且阶段 3 会重构 CLI 入口）。
