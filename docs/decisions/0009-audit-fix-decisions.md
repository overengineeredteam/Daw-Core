# ADR-0009：审计修复（v0.9.1）的关键决策

- 状态：已确认（2026-12-30 冻结）
- 背景：GitHub issue #111（外部通读审计，基于 `main` `9f9dde5`）列出若干并发/内存序、实时平台、核心校验与 IO 层问题以及规格/性能建议。项目按「先冻结文档、再实现」的规则开发，因此先逐条判断每条属于哪一类：**实现是否偏离已冻结文档**（偏离才是 bug，归 v0.9.1 修）、**冻结文档明确选择的取舍**（不是 bug）、**文档未规定的规格缺口**（先补规格，不能直接改实现）、**还没做的功能**与**工程建议**。逐条回应见 `docs/requirements.md` v0.9.1 节与 `docs/data-models.md` 16.7。本 ADR 确定 v0.9.1 的范围与 6 项修复的取舍。

## 决策 1：v0.9.1 只修「实现与冻结文档不一致」的 6 项；其余条目保持原设计或另行立项

- v0.9.1 修（对应 `docs/requirements.md` v0.9.1 FR-1..FR-6，`docs/data-models.md` 第 16 节）：
  1. `PlaybackSession` 音频线程对 `playing_`/`finished_`/`positionFrames_`/`totalFrames_` 的 store 全部 `relaxed`，控制线程 getter 是 `acquire`——10.4 承诺「查询反映最近一次 `render` 之后的状态」，缺少配对；
  2. `Renderer::prepare` 抛错（含 `std::bad_alloc`）前已原地改写 `impl`，违背 `renderer.hpp` 注释与 14.6/15.5「失败保留旧的 prepared 状态」；
  3. 8.4 只写「`automation` 按 `parameter` 升序」未区分重复，而命令按 `parameter` 查/删 lane（`core/src/commands.cpp`）、`core::findAutomationLane` 取首条（`core/src/query.cpp`）、`Renderer::makeTrackMix` 后条覆盖前条（`engine/src/renderer.cpp`）对同 `parameter` 多 lane 行为不一致；`validateProject` 只查 `<` 不查相等，故本版补规格（16.3）并同步实现；
  4. 文件读写目录路径不一致：冻结文档此前只规定 `WavReader::readFile` 打不开报 `WAV: cannot open file: <path>`，未规定其余入口的目录目标；实现上 `WavWriter::save` 已选择保留目录并报 `output path is a directory`、`WavReader::readFile` 已拒目录，但 `ProjectJson::loadFile`/`CommandJson::loadFile`/`SmfReader::readFile`/CLI `query` 违背既有 `cannot open file` 约定（Linux 上打开目录成功、报解析错误），`ProjectJson::save` 与 CLI 原子写可能在目标为空目录时经 `remove(path)` 删掉目录；本版补规格（16.4）并统一实现；
  5. `WavWriter` 对 `sampleRate > 0x3FFFFFFF` 的 `byteRate`（32 位字段）计算回绕，写出的值与 9.4 公式不符；
  6. CLI `play` 等待循环不看 `device->running()`，设备线程退出后（未给 `--seconds`）永久挂死；10.2 已定义 `running()` 在设备线程因错误退出后为 false。
- 不改（冻结设计取舍，原文已写明理由）：P0-1 循环三原子量的混合区间（10.4 明示「这是允许的、下一个块边界自愈」）；P0-3 快照切换后 `positionFrames()` 不截断（v0.4.0 FR-7 与 10.4 第 1 步明示保留原值）；P0-4a WASAPI COM 公寓模型（10.2 未规定；当前 CLI 主线程与音频线程均为 MTA，v0.9.1 只把「设备对象须在 MTA 线程创建与 start」写进 16.6，不改实现）；P0-4c 混音格式只接受 float32 双声道（10.2 与 v0.4.0 FR-1 明示不做格式转换）；P1-2 `Waveform` 非正弦值与 `phase` 不回绕：属**未实现**（9.5 波形公式固定 `sin(phase)`；v0.3.0 冻结的实现范围只有唯一预设 `builtin.synth/default`（`Sine`，ADR-0002 决策 3），其余三种波形的公式与预设未规定、未实现）；P1-3 `renderBlock` 不校验 `span` 长度（9.5 写明调用方前置条件）；P1-6a `TempoMap::tickForSeconds` 对无穷大/超大秒数（`tempo_map.hpp` 注明无穷大输入不支持，v0.2.0 FR-6 只定义负秒与有限秒）；P1-6b 32 位目标 `size_t` 截断（冻结目标平台为 64 位 Linux CI 与 Windows MinGW）；P1-7 `track.gain` 负值语义（8.3 只要求有限、9.5 automation clamp ≥0、14.1 audio clip 禁负，三处均为冻结文本）；P1-8a/b/c `session` 相对路径按 CWD、`startPlayback` 先建设备、`refreshSnapshot` 立即 `collectRetired()`（v0.8.0 FR-5 与 11.5 原文）；P2 多 tempo 时长口径（14.3 规定从 tick 0 起口径、v0.8.0 约束段说明是有意的口径）；P2 `fadeOut` 末帧（14.3 冻结公式）；P2 SMF 同 tick 顺序（8.6 冻结规则）；P2 CI 只跑 ubuntu（ADR-0003 决策 2）。
- 不改（规格缺口，留待后续设计决策）：`split_clip`/`merge_clips` 与循环 MIDI clip 的组合——13.5 为 v0.7.0 条款、`loopEnabled`/`loopTicks` 是 v0.8.0 新增，14.0 修订表未覆盖，文档未规定切分/合并产生的右半 clip 的循环字段（实现取默认 false/0）；SMF 导出是否裁剪 `clip.lengthTicks` 窗口或展开循环（8.6 未规定，实现 `exportSmf` 直接按绝对 tick 导出）。需先补设计决策，不在 v0.9.1 直接改。
- 不改（工程建议，另立项）：性能（逐字节读文件、按 ID 线性查找、`formatNumber` 临时 JSON）；CI 多平台/Clang/sanitizer；`LICENSE`。README 的「JSON v4」笔误已在 v0.9.0 发布 PR 修正（已解决）。
- 理由：项目的判断标尺是「实现有没有偏离已冻结文档」——偏离的是 bug（改实现并同步文档）；文档本身选定的取舍不是 bug（要改先改规格）；文档没写的先补规格；未实现的功能不是回归。v0.9.1 作为补丁版本只修契约违背，不混入规格变更与功能，避免用「审计修复」之名改行为。
- 被否方案：把 issue 全部条目都当 bug 修（要改 10.4 循环原子布局、快照切换位置语义、WAV/会话流程、WASAPI 格式等冻结行为，变成一次无设计评审的行为变更）；只回评论不动代码（P0-2/P0-4b/P1-1/P1-9 是明确的契约违背、P1-4/P1-5 是模型/文档不一致，不修会留真实缺陷）。

## 决策 2：`PlaybackSession` 状态发布改 `release`；循环三原子量保留

- 音频线程在 `render` 与构造函数对 `playing_`、`finished_`、`positionFrames_`、`totalFrames_` 的 store 改 `std::memory_order_release`；getter 保持 `acquire`。请求标志、`pending_`、`retiredHead_`、循环/节拍器开关的既有内存序不变。`sampleRate_` 不变（构造后只读）。
- 循环区间仍是 `loopEnabled_`/`loopStartTick_`/`loopEndTick_` 三个原子量，`setLoop` 写入顺序与「可能读到新旧混合区间、下一个块边界自愈」保留（10.4 原文）。
- 理由：`release`/`acquire` 配对是 10.4「查询是原子读」「反映最近一次 `render` 之后状态」在弱内存序目标（ARM64，Android 是长期目标）上成立的必要充分条件；改动只涉及内存序，不改变任何数值或时序。循环打包进单个 64 位原子会改 10.4 冻结的字段表与 `setLoop` 写入顺序，属于规格变更而非契约修复。
- 被否方案：循环区间也打包（改 10.4 冻结字段，且现有循环行为已被冻结为「允许混合」）；把所有原子都改成 `seq_cst`（不必要的全局栅栏，与 10.4 的内存序记号不符）。

## 决策 3：`Renderer::prepare` 局部构建、成功后一次提交

- `prepare` 中所有可能抛出的工作（配置/事件/音频/效果校验、构造 `TempoMap`、构建各表、分配向量、拷贝 `tempoMap_`）先在局部对象完成；全部成功后以不抛出的移动/交换/赋值一次写入 `Impl`。任何抛错（含 `std::bad_alloc`）后 `Impl` 完全未动：保持上次成功的 prepared 状态，或（从未成功过）保持未准备。
- 测试通过 `tests/allocation_hook.hpp` 的分配失败注入（`failAllocationsAfter`/`clearAllocationFailure`）逐点验证每个分配失败点（`tests/engine/renderer_prepare_exception_test.cpp`）；默认关闭，既有分配计数断言不受影响。
- 理由：`renderer.hpp` 注释与 14.6/15.5 的「失败保留旧的 prepared 状态」是公开承诺；`PlaybackSession::updateSnapshot` 在 `prepare` 抛错时依赖旧程序不受影响，`Renderer` 直接被调用时（离线/测试）也应满足。只改提交时机，成功路径的校验顺序、消息与输出逐字节不变。
- 被否方案：只在头文件注释里把承诺降级为「基本异常安全」（违背既有冻结文档，且会让 `updateSnapshot` 的既有测试语义依赖的旧状态保留变得不保证）；逐字段 `try/catch` 回滚（复杂且易漏）。

## 决策 4：`automation` lane 每个 `parameter` 至多一条；校验新增 `is duplicated`

- `Validator::checkTrack`：对 `ai > 0`，`lane.parameter == prev.parameter` 报 `automation parameter '<parameter>' is duplicated at /tracks/<ti>/automation/<ai>`；`lane.parameter < prev.parameter` 保持 `automation must be sorted by parameter at /tracks/<ti>/automation/<ai>`；两项仍在 `checkAutomationLane` 之前，顺序为（顺序重复/逆序检查，再 lane 内部检查）与既有结构一致。`sortAutomation`/`automationLaneLess` 不变。
- 理由：命令按 `parameter` 查找/删除 lane（`core/src/commands.cpp`）、`core::findAutomationLane` 返回首条（`core/src/query.cpp`）、`Renderer::makeTrackMix` 后条覆盖前条（`engine/src/renderer.cpp`）——三者只有每 parameter 唯一才一致。8.4 原文「`automation` 按 `parameter` 升序」没有区分重复（同一措辞也用于允许重复键的 `notes`/`controlEvents`/`clips`），9.3/12.x 等冻结章节也没有 lane 查找规则；本版在 16.3 补规格为「每 parameter 至多一条、严格升序」并落实校验。新消息沿用 `effect parameter '<name>' is duplicated` 的句式；路径与既有排序错误一致（后出现那条的下标）。
- 被否方案：只加 `<=` 并复用 `automation must be sorted by parameter`（能拒绝，但「重复」与「逆序」两种原因共用一条消息，测试与用户难以区分）；在 `sortAutomation` 里合并重复 lane（会静默丢弃数据，且 `sortProject` 不校验，违背「不静默修正」原则）。

## 决策 5：目录路径与其他文件错误统一；`WavWriter` 的 `sampleRate` 上限

- 读取：`ProjectJson::loadFile`、`CommandJson::loadFile`、`SmfReader::readFile`、CLI `query` 读查询文件在打开前 `is_directory(path, ec)`，为真报与不存在相同的 `cannot open file: <path>`（`Project JSON: `、`Command JSON: `、`SMF: ` 前缀保持不变；CLI `query` 消息不带前缀，与 11.5 既有约定一致）。
- 写出：`ProjectJson::save` 报 `ProjectJsonError("Project JSON: output path is a directory: <path>")`；CLI `writeBytesAtomically` 报 `std::runtime_error("output path is a directory: <path>")`；两者都在创建 `.tmp` 之前检查，目录不被删除、不产生 `.tmp`。`WavWriter::save` 既有 `WavWriter: output path is a directory: <path>`（`std::runtime_error`）不变。
- 不把三处原子写/读抽成公共 helper（行为一致即可，重构不是本版本目的）。
- `WavWriter` 校验：在 `sampleRate <= 0` 之后、`frameCount` 溢出检查之前增加 `sampleRate > 0x3FFFFFFF` → `std::invalid_argument("WavWriter: sampleRate exceeds 32-bit byteRate limit")`；`0x3FFFFFFF` 合法（`byteRate = 0xFFFFFFFC`）。
- 理由：`is_directory` 在 Linux 上对 `ifstream` 是必需的前置检查（否则打开目录成功、读到空内容）；`remove(path)` 在空目录上会删除目录（Windows 替换失败的清理路径）。`WavWriter::save` 在 v0.3.0 实现时已选择保留目录并报 `output path is a directory`（未写入冻结文档），`WavReader::readFile` 已有 `cannot open file` 目录检查；本版把同一规则推广到其余入口并首次写入 16.4，读侧同时修复与既有 `cannot open file` 约定的偏离。`byteRate` 是 32 位字段，超出上限的 `sampleRate` 无法写出与 9.4 公式一致的头部。
- 被否方案：`byteRate` 用 64 位计算后截断（仍写出错误值且 RIFF 字段只有 32 位）；允许任意 `sampleRate` 并在 `uint32_t` 上回绕（违反 9.4 公式）；在 `save` 里先 `rename` 失败再判断是否目录（Windows 的行为，Linux 的 `rename` 会覆盖目录而报错，需要 `is_directory` 提前统一）。

## 决策 6：CLI `play` 观察设备退出；新增 `runPlay` 测试入口；WASAPI COM 约束写进文档不改实现

- `playProject` 等待循环条件加 `device->running()`；因设备线程先退出离开循环时仍 `session.stop()`、`device->stop()` 并返回 0（与播完路径相同）。
- 拆出 `int daw::cli::runPlay(const std::filesystem::path& projectPath, bool hasSeconds, double seconds, AudioDeviceFactory deviceFactory)`（`cli/cli_app.hpp` 声明），`run()` 的 `play` 分支在参数解析后调用它并传 `&daw::platform::createDefaultAudioDevice`；内部捕获异常输出 `error: <message>` 返回 1（已建设备先 `stop`）。顶层命令行语法、摘要行、既有三条结束路径不变。
- WASAPI COM 公寓约束（设备对象须在 MTA 控制线程创建与 `start`；音频线程自身 MTA）写入 16.6，不改 `audio_device_wasapi.cpp`。
- 理由：10.2 已把 `running()` 定义为「设备线程因错误退出后为 false」，CLI 未观察该状态是阻塞/挂死缺陷；当前 `playProject` 直接 `createDefaultAudioDevice()`，无法用 `FakeDevice` 自动化测试设备退出路径，新增与 `runSession` 同类的可测试入口（v0.5.0 已有先例）使 FR-6 可测。COM 公寓在 v0.4.0 冻结文本中未规定，CLI 主线程与设备线程当前均为 MTA，实现按此工作；改公寓模型（如设备线程自己 `Activate` 客户端）需要 Windows 真机验证且影响 WASAPI 结构，留待未来 UI（STA 控制线程）时设计。
- 被否方案：在 `playProject` 中内联 `createDefaultAudioDevice` 不拆入口（设备退出路径无法自动化测试，只能手测）；设备未运行时返回非 0 退出码（与「播完正常结束」语义冲突，且 v0.4.0 FR-8 三条结束路径均为 0；设备退出应按正常结束处理）。
