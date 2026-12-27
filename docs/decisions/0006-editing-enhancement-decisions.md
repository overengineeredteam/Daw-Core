# ADR-0006：编辑增强（v0.7.0）的关键决策

- 状态：已确认（2026-12-27 冻结）
- 背景：`docs/roadmap.md` 第 4 节阶段 5「编辑增强」（v0.7.0）列出五项：量化/吸附、clip 切分/合并/循环、轨道分组/总线、marker、撤销栈上限。数据模型与命令语义见 `docs/data-models.md` 第 13 节与 `docs/requirements.md` v0.7.0 节。v0.2.0 把「量化/吸附等编辑算法」列为非目标，`Project` 中也没有 marker 与分组/总线字段（ADR-0001 决策 1 为非目标）；本节确定范围收窄与实现规则。

## 决策 1：v0.7.0 只做四项；clip 循环与轨道分组/总线推迟

- v0.7.0 做：量化（`quantize_notes`）、clip 切分/合并（`split_clip`、`merge_clips`）、marker、撤销栈上限（`Editor::setUndoLimit`）。
- 推迟：
  - **clip 循环**（clip 内重复播放或循环次数）：需要在 `Clip` 上加循环字段、`buildRenderSnapshot` 展开重复事件，并改 `totalFrames`/`locate` 语义——它和阶段 6 的音频 clip（源引用、偏移、长度、循环/淡入淡出）是同一个时间线模型，放在阶段 6 一起设计，避免 `Clip` 字段与快照语义改两遍。
  - **轨道分组/总线**：轨道分组（把若干轨道标记为一个组以便批量操作，不改混音路由）本身可以独立做，但总线（多轨汇入一个公共混音通道，需要改 `Track.route`——当前固定 `"master"`、`validateProject`、`RenderSnapshot` 求和与 JSON schema）属于混音架构变更；它和阶段 7 的效果/插件（发送/返回、插入链）是同一个混音架构话题，放在阶段 7 一起设计。
- 理由：v0.7.0 的四项都只改 `core` 与 `io`（模型加 `markers`、命令、查询、schema v3），不改 `engine`/`platform`、不影响渲染语义，风险最小，能在不改先前渲染/播放/MIDI 语义的前提下独立发布；把跨模块的大改留给对应的能力阶段，符合 v0.3–v0.6 以来「一个版本一个边界」的节奏。
- 被否方案：五项全做（同一版本同时改编辑层、引擎层与 schema，范围膨胀）；只做量化与切分（漏掉 marker 与撤销栈上限这两项纯增量，阶段 5 不完整）。

## 决策 2：`daw.project` 升到 schema v3，只增加 `markers`；v1、v2 自动迁移到 v3，只写 v3

- `daw.project` `version` 从 2 升为 3；v3 在 v2 基础上只在顶层 `keySignatures` 与 `tracks` 之间增加 `markers` 数组；其余字段与校验规则不变。
- 加载器：`version == 3` 按 v3 严格解析；`version == 2` 按 v2 规则解析后补空 `markers`（v2 文档中的 `markers` 字段按 v2「未知字段忽略」规则丢弃）；`version == 1` 先按 8.5 的 v1→v2 规则迁移再补空 `markers`；其他版本报 `unsupported version N`。写出始终为 v3（`ProjectJson::kVersion = 3`）。
- `LoadResult::migratedFromV1`（布尔）删除，改为 `int sourceVersion`（读入文档的 `version`：1、2 或 3；未迁移时为当前版本 3；默认值可用命名空间常量 `kProjectVersion`，因为 `LoadResult` 定义在 `ProjectJson` 之前）；CLI 在 `sourceVersion < ProjectJson::kVersion` 时输出 `note: migrated project from version <sourceVersion> to version 3`（v1 输入为 `version 1 to version 3`，v2 输入为 `version 2 to version 3`）。
- 理由：marker 是工程级的新对象类型，`Project` 增加 `markers` 后 v2 无法无损表达（继续只写 v2 需要把 markers 藏在未知字段里，违背「schema 显式版本化、不暴露内部布局」）；沿用 v0.2.0 的 v1→v2 做法：读旧版本自动迁移、只写当前版本、CLI 提示。`migratedFromV1` 布尔无法区分 v1/v2 来源，迁移提示需要源版本号，所以改成 `sourceVersion`。
- 被否方案：`markers` 放进 `tracks` 级或复用 `keySignatures`（语义不符）；`daw.project` 保持 v2 并把 markers 放到可选未知字段（旧版本加载器会静默丢弃 marker，不可接受）；维持 `migratedFromV1` 再加一个 `migratedFromV2` 布尔（两个互斥布尔不如一个源版本整数）。
- 说明：v3 加载器对缺失 `markers` 按空数组处理（与 v2 的 `keySignatures` 对称）；旧版本加载器读到 `version: 3` 报 `unsupported version 3`，不会静默丢弃 markers；写出时总是写 `markers` 数组。

## 决策 3：marker 是工程级单点标记（`id`/`tick`/`name`），`m` 前缀 ID，不进引擎

- `Marker { id, tick, name }`：`id` 为 `m` 前缀 + 序号（`IdKind::Marker = 'm'`，与其他对象共享全局 `nextId`）；`tick` 为绝对工程 tick 0..`0x0FFFFFFF`；`name` 非空。规范顺序与 `clips` 同规则：`tick` 升序 → `id` 字典序升序；同 tick 可多个。
- 不做 region（起止范围）、颜色、注释；SMF 导出不写 marker meta、导入不产生 marker；marker 不进入 `RenderSnapshot`，不影响 `endTick`/总帧数/播放/节拍器。
- 理由：单点 marker 已能覆盖「段落标记/定位提示」的最小语义；region 与颜色属于时间线 UI 展示，等有明确消费者再加，避免提前定死字段；marker 只影响编辑与查询，不改引擎，符合「引擎只读快照」与阶段 5 的边界。
- 被否方案：带 region（需要 `endTick`/颜色等字段与更多校验，没有渲染或 UI 消费者）；把 marker 做成 clip 的附属（marker 是工程级时间线概念，不属于某个 clip）。

## 决策 4：量化网格从绝对 tick 0 对齐，半格进位，只改 `Note.startTick`，只校验工程 tick 范围

- `quantize_notes { clipId, gridTicks, noteIds? }`：`gridTicks` 为整数 1..`kMaxTick`（不引入 1/16、1/8 等预设名，也不按拍号换算；调用方按 PPQ 算好 tick）；取整以绝对 tick 为基准：`abs = clip.startTick + note.startTick`，`r = abs % gridTicks`，`2r >= gridTicks` 时进位到 `abs − r + gridTicks`，否则 `abs − r`，再减回 `clip.startTick`。
- 只改 `Note.startTick`（不改时长、力度、音高、通道）；结果只要求通过 `fitsInClip`（工程 tick 范围 0..`kMaxTick`），不要求落在 clip 播放窗口内（与 `move_notes` 一致：窗口外音符保留在模型内、不参与播放）。
- 不分配 ID；`affectedNotes` 计选中音符数（含 tick 未变者，与 `set_note_velocity` 口径一致）；`noteIds` 省略 = 整个 clip，空数组成功、受影响 0。
- 理由：网格从工程 tick 0 对齐是 DAW 惯例，也让结果与 clip 起点无关；半格进位（`>=`）避免「方向相关」的取整；只改起点、不碰时长，使量化是幂等且容易验证的操作；不做预设名称避免引入拍号/三连音规则。
- 被否方案：按 clip `startTick` 对齐网格（移动 clip 后同一音符会量化到不同位置，且同一工程不同 clip 的网格不统一）；同时量化时长（语义需要单独参数与更多边界，留后续）；按拍号换算 1/16 等预设（需要读 tempo/拍号表，超出本版本；网格参数更直接）。

## 决策 5：`split_clip` 把跨切点音符拆成左右两个音符；`merge_clips` 只接受同轨相邻、first 在前的两个 clip

- `split_clip { clipId, tick }`：`tick` 必须严格在 `(clip.startTick, clip.startTick + lengthTicks)` 内；原 clip 保留 ID（左半，`lengthTicks = tick − startTick`），同轨新建 clip（右半，新 `c` ID）。音符按绝对区间归属：`absEnd <= tick` 留左（不变），`absStart < tick < absEnd` 拆成两半（左半保留原 ID、截短到 `tick`；右半新 `n` ID、`startTick 0`、`durationTicks = absEnd − tick`），`absStart >= tick` 移入右（ID 不变）。控制事件按绝对 tick 归属，ID 不变。新 ID 顺序固定：新 clip 先，跨切点音符按原 clip 音符规范顺序。
- `merge_clips { firstClipId, secondClipId }`：同轨、不同 ID、`first.startTick + first.lengthTicks == second.startTick`（相邻且 first 在前）；first 保留 ID 与 `startTick`，`lengthTicks` 相加，second 的事件相对 tick 右移 `second.startTick − first.startTick`，删 second。不分配 ID。
- 理由：拆成两个音符保留两边的完整时值，不丢右半的声音；控制事件没有时长，只能按 tick 归属。合并要求严格相邻且按参数顺序，避免「按时间排序自动决定谁在左」的隐式规则与重叠 clip 的歧义（v2 允许同轨 clip 重叠，合并重叠 clip 会破坏时值语义，本版本不支持）。
- 被否方案：跨切点音符只截断（右半丢音）；跨切点音符只放右边（左半丢音）；合并允许重叠（需要定义合并后的音符/事件如何裁剪，超出范围）；合并自动选较早的 clip 在左（调用方无法控制，参数语义不明确）。

## 决策 6：`Editor::setUndoLimit(limit)` 只裁剪最旧快照，不提供 CLI/会话入口

- 新增 `void Editor::setUndoLimit(std::size_t limit)`：设 `undoLimit_ = limit`，`undo_.size() > limit` 时从 `undo_.front()` 丢弃直到相等；`redo_`/`project_`/`version_` 不变，不抛异常。
- 理由：`Editor` 的构造参数与 `pushUndo` 已经有上限与丢弃最旧的逻辑；补一个运行时 setter 即可完成「撤销栈上限」的可配置性（`Editor::undoLimit()` 已有 getter）。CLI 的 `session` 行协议与 `help` 固定文本是 v0.5 冻结的，不因本版本改动。
- 被否方案：在 `session` 新增 `undo limit <n>` 命令（要改 `help` 固定文本与行协议，冻结输出会变）；新增 `set_undo_limit` 编辑命令（撤销上限不属于文档状态，不应进 `Project` 或 undo 栈）。

## 决策 7：既有输出形状不变；既有测试只改 schema 版本/迁移提示/`sourceVersion` 相关断言；验收套件更新到 v0.7.0

- 既有 31 个命令、8 个查询 op、`show` 行、`session status` 行、`get_project_summary` 字段、`session` 行协议与 `help` 文本都不变（不加 markers 计数）；`midi2json`/`json2midi` 输出 v3 JSON（版本号变）。
- 既有测试中只允许修改因 schema v3、`LoadResult::sourceVersion` 与迁移提示文本而必须变更的断言（`project_json_test`、`roundtrip_test`、`roundtrip_migration_test`、`cli_test`、`acceptance_test` 的对应断言）；其他既有断言不改并通过。`engine`/`platform` 测试不动。
- 独立黑盒验收套件本版本更新到 v0.7.0（版本号、迁移文案、markers 往返、`list_markers`、marker 命令、`quantize_notes`、`split_clip`、`merge_clips`），检查数在验收 PR 中记录；不像 v0.6.0 那样保持不更新，因为本版本的功能（新命令、marker 查询）只能通过 CLI 黑盒覆盖。
- 理由：保持既有命令/查询输出是「不破坏规格」的一部分；schema 升级必然使版本号与迁移提示断言变化，范围限定清楚便于评审。
- 被否方案：验收套件不更新（新功能没有黑盒覆盖，违背 NFR-3「每条 FR 验收有自动化测试」）；给 `show`/`summary` 加 markers 计数（破坏 v0.5 冻结的逐字输出与既有测试断言）。

## 影响

- 文档：`docs/requirements.md` 增加 v0.7.0 节；`docs/data-models.md` 增加第 13 节（13.0 对 8.x 的修订）；`docs/backlog.md` 增加 v0.7.0 表（N-1..N-6）；`docs/roadmap.md` 阶段 5 范围与当前状态；`CLAUDE.md` 当前状态；`README.md` 当前版本与 ADR-0006 链接。
- 代码：`core` 的 `document.hpp`/`document.cpp`（`Marker`、`markers`、`IdKind::Marker`、`markerLess`/`sortMarkers`、`validateProject`、`sortProject`）、`commands.hpp`/`commands.cpp`（6 个命令 + `CommandResult::affectedMarkers`）、`query.hpp`/`query.cpp`（`listMarkers`）、`editor.hpp`/`editor.cpp`（`setUndoLimit`）；`io` 的 `project_json.hpp`/`project_json.cpp`（v3、v1/v2 迁移、`sourceVersion`）、`command_json.cpp`（6 个 op）、`query_json.hpp`/`query_json.cpp`（`markers`、`list_markers`）；`cli` 的 `cli_app.cpp`（迁移提示文本）。
- 测试：新增 `tests/core/marker_test.cpp`、`tests/core/editing_commands_test.cpp`、`tests/io/project_json_v3_test.cpp`；`command_json_test.cpp`、`query_json_test.cpp`、`query_test.cpp`、`editor_test.cpp`、`cli_test.cpp` 追加；`project_json_test.cpp`、`roundtrip_test.cpp`、`roundtrip_migration_test.cpp`、`cli_test.cpp`、`acceptance_test.cpp` 中 schema 版本/迁移/`sourceVersion` 断言按 FR-6 更新；验收套件更新到 v0.7.0。
