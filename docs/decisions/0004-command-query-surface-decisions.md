# ADR-0004：命令/查询入口完善（v0.5.0）的关键决策

- 状态：草案（2026-12-26 第 2 稿，待评审确认后冻结）
- 背景：`docs/roadmap.md` 第 3 阶段（v0.5.0 命令/查询入口完善）把 v0.2.0 留下的查询接口、v0.4.0 决策 6 留到本阶段的 `daw_cli session` 交互式会话，以及 gateway 预留一起收口。数据模型见 `docs/data-models.md` 第 11 节。

## 决策 1：查询请求文件是独立格式 `daw.query`（schema 1），命令 JSON 保持不变

- `daw.query`：`{ "schema": 1, "queries": [ { "op": "...", "args": { ... } }, ... ] }`；结果为同序 JSON 数组。
- 命令 JSON 保持 v0.2.0 形状：`{ "schema": 1, "baseVersion": N, "commands": [ { "op", "args" }, ... ] }`，31 个 op 的字段与校验不变。
- 查询与命令**不**共用同一个文件：查询文件没有 `baseVersion`、不产生 undo；命令文件没有查询。
- 解析/执行入口 `io::QueryJson::run(const core::Project&, std::string_view)`；错误类型 `io::QueryJsonError`。改动文件是现有 `io/include/daw/io/query_json.hpp` 与 `io/src/query_json.cpp`（不新建文件、不改 `io/CMakeLists.txt`）。

理由：命令文件是一次事务（`baseVersion` 校验、整批回滚），查询是只读；把两者硬塞进同一个信封要么让查询也带 `baseVersion`（语义错），要么让命令文件失去事务信封（破坏 v0.2.0 兼容与 `tests/cli_test.cpp` 的 22 个用例、2288 检查的验收套件）。独立格式能零破坏地补齐查询入口。

被否方案：
- 命令 JSON 升 schema 2 统一信封（`daw.request`，`kind: "command"|"query"`）：破坏既有命令文件、`tests/cli_test.cpp` 的 22 个用例与 v0.3.0 验收套件（2288 检查基于 `schema 1` 的 `edit` 输出格式），收益只是“一个文件”；不划算。
- 复用 `edit` 命令行加 `--query` 开关：命令行形态分叉，参数校验变复杂，且 `query` 没有输出工程文件；分开的命令更直白。

## 决策 2：查询 op 覆盖现有 `core::query` 全部函数族，不新增 C++ 查询函数

- 8 个查询 op：`get_project_summary`、`list_tracks`、`get_track`、`get_clip`、`get_clip_notes`、`get_clip_control_events`、`get_track_automation`、`get_timeline`。
- 每个 op 直接映射到现有 `core::query` 函数（`summarizeProject`/`listTracks`/`findTrack`/`findClip`/`notesOfClip`/`controlEventsOfClip`/`automationOfTrack`/`timelineOf`）；不新增 C++ 查询函数。
- 结果形状沿用现有 `QueryJson` 输出与 `daw.project` v2 字段（8.4 节），不发明新字段；`summary` 的键序 `ppq, tracks, clips, notes, controlEvents`。

理由：v0.2.0 的 C++ 查询接口已经完整，缺的只是 JSON 入口；映射现有函数保证 CLI、JSON、C++ 三层语义完全一致，测试可直接逐字符比对。

被否方案：为每个查询 op 设计新的响应包装（如 `{data: ...}`）：多一层无意义嵌套，且与现有 `QueryJson` 输出不一致。

## 决策 3：查询层把未知 ID 当错误；`core::query` 的 C++ 语义不变

- `core::query` 的 C++ 函数继续按 `core/include/daw/core/query.hpp` 注释：`find*` 返回 `std::nullopt`，`notesOfClip` 等父对象不存在返回 `std::nullopt`，`listClips` 对未知 `trackId` 返回空数组。
- `daw.query` 的 `get_track`/`get_clip`/`get_clip_notes`/`get_clip_control_events`/`get_track_automation` 在 ID 不存在时失败（`QueryJsonError`，消息 `clip '<id>' does not exist` / `track '<id>' does not exist`），CLI 退出码 1、stdout 为空。
- 错误检查顺序：解析 JSON → 顶层信封（`schema`、`queries`）→ 每项先查 `op`（未知 op 先报）→ 再查 `args` 与字段 → 最后查 ID 存在性。

理由：与 CLI `notes`/`controls` 对未知 `clipId` 的输出 `error: clip '<id>' does not exist` 一致（v0.2.0 已定）；请求层要给出“明确错误”而不是让调用方猜空数组的含义；C++ 层返回值类型不变以保持现有查询测试（`tests/core/query_test.cpp`）不动。

被否方案：查询层也返回空/`null`：调用方无法区分“空 clip”与“ID 写错”，对 agent/脚本不友好。

## 决策 4：`QueryJson` 只做补齐，不改既有函数

- 新增 `summary`、`tracks`、`automation`、`run` 与 `QueryJsonError`；保留 `showLine`、`notes`、`controlEvents`、`track`、`clip`、`timeline` 原样（含键序）。
- `QueryJson::run` 返回紧凑单行 JSON（`ordered_json::dump()`），键序固定，结果确定性逐字节一致。

理由：既有 `tests/io/query_json_test.cpp` 与 CLI `show`/`notes`/`controls` 的输出逐字断言依赖现有形状；补齐而不是改写可以把风险降到零。

被否方案：把 `QueryJson` 重构成统一 `toJson` 族：既有断言全部要改，且没有功能收益。

## 决策 5：`session` 是交互式编辑器 + 播放控制，不打印提示符，拆出可测试入口 `runSession`

- `daw_cli session <project.json>`：加载工程 → 内存 `core::Editor` → 逐行读 stdin 命令（`batch`/`undo`/`redo`/`status`/`show`/`notes`/`controls`/`automation`/`save`/`play`/`stop`/`loop`/`metronome`/`help`/`quit`/`exit`）→ 每行输出一行（或按 11.5 的表）。
- **不打印提示符**（如 `daw> `）：stdin 重定向脚本与测试捕获的输出干净可断言；交互使用时用户自己知道在输入。
- 行协议：去首尾空白、空行忽略、按第一个空白切命令名/参数、参数外层成对引号去掉（支持含空格路径）。`status` 第二行的三种字面模板、`help` 的固定文本、`batch` 的 `baseVersion`/`version` 语义与“脚本 → 期望输出”对照见 `docs/data-models.md` 11.5 节。
- 可测试入口：`int daw::cli::runSession(core::Editor&, std::istream& in, std::ostream& out, std::ostream& err, AudioDeviceFactory deviceFactory)`，`AudioDeviceFactory = std::function<std::unique_ptr<daw::platform::AudioDevice>()>`；`daw::cli::run` 只做加载工程与传 `std::cin`/`std::cout`/`std::cerr`/`createDefaultAudioDevice` 的装配。测试用 `std::istringstream` + `FakeDevice` 工厂（`tests/platform/fake_audio_device.hpp`），不打开真实设备。
- 播放状态用会话层标记 `active`（持有 `PlaybackSession` 且 `device->start` 已调用），不用 `PlaybackSession::playing()`（它要等下一次 `render` 才为 true）；`active` 且 `finished()` 时再次 `play` 先停止旧的再重新开始。
- `loop` 的两个 tick 在会话层按 `start >= 0`、`end > start`、`end <= 0x0FFFFFFF` 校验，不依赖 `PlaybackSession::setLoop` 的夹取（`setLoop` 会把超上限的 `endTick` 夹到 `kMaxTick` 后接受）。
- 错误写 stderr、格式 `error: <message>`、会话继续；`quit`/`exit`/EOF 先停播放再以退出码 0 结束。
- `Editor` 增加只读 `undoDepth()`、`redoDepth()`（`status` 行输出）。
- 播放中成功的 `batch`/`undo`/`redo` 自动 `buildRenderSnapshot` + `updateSnapshot` + `collectRetired`（成功 `snapshot: updated`，失败 stderr `error: snapshot: <message>`），与 v0.4 的 `PlaybackSession` 语义一致（块边界生效、不追音）。
- `loop`/`metronome` 是会话层状态，`stop` 后保留，下次 `play` 重新应用（重新 `setLoop`/`setMetronomeEnabled`）；不进入 `Project`、undo、工程 JSON。

理由：v0.4 决策 6 明确把 `session` 的 `play`/`stop`/`loop`/`metronome` 留到阶段 3；一次 `edit` 进程结束后 undo 历史就没了，连续编辑/撤销/试听需要会话；stdin 逐行脚本既服务人用手敲也服务自动化测试。
被否方案：把 `session` 做成带 readline/补全的全功能 REPL（引入终端依赖与跨平台差异，超出核心库范围）；把播放控制并进 `edit`（每次都要重新加载工程，做不到“播放中编辑”）。

## 决策 6：gateway 预留——只定义边界，不建目录、不写代码

- gateway（网关）是未来模块：外部请求（CLI、后续 MCP、本地 IPC、UI 适配器）→ 校验 → `Editor::executeBatch` / `core::query` 的统一入口；负责权限、确认、审计、速率限制等边界职责。
- 本版本只在 ADR 与 `docs/roadmap.md` 阶段 3 行定义其边界；不创建 `gateway/` 目录（`CLAUDE.md` 目录约定明示 `gateway/` 等未来模块暂不创建）、不新增 CMake target、不写代码。
- 现有 `daw_cli` 继续直接调用 `Editor`/`core::query`，协议形状（命令 JSON、`daw.query`）就是未来 gateway 的协议基础。

理由：v0.5.0 范围限定在“把入口补齐到可被外部稳定调用”；gateway 需要权限/确认/审计等产品决策，属于后续阶段，提前建空目录违反仓库“目录出现真实文件前不建”的约定。
被否方案：v0.5.0 一并实现 `gateway/` 模块：引入新的模块边界与依赖（`gateway → core`），但没有使用方（没有 MCP/UI），属于无效工作。
