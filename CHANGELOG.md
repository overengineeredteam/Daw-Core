# Changelog

## v0.10.0 - 2027-01-01

### Added

- `platform`：Android AAudio 音频后端（v0.10.0 FR-1，`docs/data-models.md` 18.1–18.2）：新公开头 `platform/include/daw/platform/aaudio_device.hpp` 定义不含 NDK 头的 `AaudioApi` 函数表（21 个函数指针字段：必填 20 个、可选 `convertResultToText`；AAudio 常量含 `kAaudioOk`/`kAaudioErrorBase`/`kAaudioErrorDisconnected`/方向/格式/共享模式/性能模式/流状态/回调结果）与 `createAaudioAudioDevice(const AaudioApi&)`；`platform/src/aaudio_device.cpp` 实现 `AaudioDevice`（所有平台编译）：构造设置 OUTPUT/SHARED/PCM_FLOAT/2 声道/设备默认采样率/LOW_LATENCY 并校验 `getSampleRate > 0`、声道 2、`PCM_FLOAT`（否则 `aaudio: device format is not float32 stereo`），错误消息 `aaudio: <operation> failed[: <text>]`（`<operation>` 仅 `createStreamBuilder`/`openStream`/`requestStart`）；`start` once-only 与 WASAPI 同序（先判标记再置位再查空回调），`bufferFrames_` 初始化为 `max(1, llround(0.02 × sampleRate))` 并在 `requestStart` 前用 `getBufferSizeInFrames` 更新；数据回调按 `bufferFrames_` 分块（`1 <= chunk <= bufferFrames_`），停止/出错时补零返回 `kAaudioCallbackStop`；错误回调只置 `running()` 为 false；`stop()` 幂等 `noexcept`：`requestStop` → 轮询状态至 `STOPPED`/`CLOSED`/`STOPPING` → 无上界等在飞回调归零 → `streamClose` 后不再调用该流；析构自动 `stop()`；`platform/src/audio_device_aaudio.cpp`（仅 `ANDROID`）把 `<aaudio/AAudio.h>` 包装为 `AaudioApi`，`static_assert` 核对常量并实现 `createDefaultAudioDevice()`；`platform/CMakeLists.txt` 的 `ANDROID` 分支链接 `aaudio`，Windows/Linux 仅追加 `aaudio_device.cpp`。
- `io`：自动保存槽与工程字节入口（v0.10.0 FR-2，18.3–18.4）：新 `io/include/daw/io/autosave.hpp`、`io/src/autosave.cpp`（`AutoSaveError`、`AutoSaveInfo`、`AutoSaveLoad`、`AutoSave::write/read/exists/remove`，`kVersion = 1`）；槽为 UTF-8 JSON，顶层键序 `format`（`"daw.autosave"`）/`version`（1）/`generation`（≥1，成功写入自增，`UINT64_MAX` 溢出报 `AutoSave: generation overflow`）/`savedAtEpochSeconds`（夹零的非负整数）/`project`（`ProjectJson::serialize` 文本）；`write` 先经 `ProjectJson::serialize` 校验（非法工程抛 `ProjectJsonError` 不改槽）并按 17.1 规则本地实现独占临时文件原子写；`read` 按 18.3 唯一错误目录逐条校验（NUL/JSON/顶层对象/五键缺失、类型、值域/`project` 内非法工程）；`exists`/`remove` 不抛，`remove` 仅删普通文件；`ProjectJson::toBytes`/`fromBytes` 与 `serialize`/`read` 同实现同字节；`io/CMakeLists.txt` 加入源。
- `cli`：`daw_cli autosave save <project.json> <slot>`（stdout `autosave: generation=<g>`）与 `daw_cli autosave recover <slot> <out.json>`（stdout `recovered: generation=<g> tracks=<t> notes=<n> controlEvents=<e>`，不按 17.2 重算相对音频源路径），`printUsage` 追加两行，命令行解析顺序 `args.size()<3` → 未知子命令 → `args.size()!=5` 均退出码 2（v0.10.0 FR-3，18.6）。
- CMake：`CMakePresets.json` 增加 `android-arm64` configure/build preset（`$env{ANDROID_HOME}/ndk/28.2.13676358/build/cmake/android.toolchain.cmake`、`arm64-v8a`、`android-26`、`c++_static`、Ninja、Debug）；顶层 `CMakeLists.txt` 在 `ANDROID` 时跳过 `cli/` 与 `tests/`（v0.10.0 FR-5，18.7）；不改 CI。

### Changed

- 文档：`docs/requirements.md` v0.10.0 节（FR-1..FR-5、退出标准说明）、`docs/data-models.md` 第 18 节（18.0–18.8）、`docs/decisions/0011-android-audio-decisions.md`（8 条决策）、`docs/backlog.md` A-1..A-5、`docs/roadmap.md` 当前状态、`CLAUDE.md`（NDK 命令与 `ANDROID_HOME`、尚未实现项、历史）、`README.md`；生命周期约定（18.5）写入 `audio_device.hpp`/`aaudio_device.hpp` 注释（v0.10.0 FR-4）。`docs/requirements.md` FR-2 的 `AutoSave::remove` 措辞与 `is_regular_file` 跟随符号链接语义对齐。

### Tests

- `tests/platform/fake_aaudio_api.hpp` 与 `tests/platform/aaudio_device_test.cpp`（23 个用例）：构造参数与顺序、格式校验、失败消息、必填字段、`start` once-only 与 `getBufferSizeInFrames` 顺序、数据回调分块与补零、错误回调、`stop()` 顺序/幂等/在飞回调等待/关闭后零调用、同表重建等。
- `tests/io/autosave_test.cpp`（23 个用例）与 `tests/io/project_json_test.cpp` 追加字节入口用例：槽往返、代际号、键序、损坏槽逐条精确消息（含浮点/超界/NUL/字段顺序）、目录槽、原子写、`remove` 符号链接语义、恢复后继续编辑、`toBytes`/`fromBytes`。
- `tests/cli_test.cpp` 追加 6 个用例；独立黑盒验收套件追加 `testV010`（分组 `v0.10.0 android audio and autosave`，checks 3206→3259、failures 0）。
- 全部测试 856→910 个；`android-arm64` 开发机交叉编译（NDK 28.2.13676358）产出四个静态库、无警告、无 `cli`/`tests`。

## v0.9.2 - 2026-12-31

### Fixed

- `engine`：`eq` 按采样率校验非恒等频段频率（`effects.cpp` 的 `EffectProcessor::prepare`）：对 `lowGainDb`/`midGainDb`/`highGainDb` 不为 0 的频段按 low → mid → high 顺序检查 `2.0 * freqHz >= sampleRate`，不满足抛 `std::invalid_argument(prefix + "effect '<id>' parameter '<name>' is out of range for sampleRate")`（`<name>` 为 `lowFreqHz`/`midFreqHz`/`highFreqHz`）；恒等段（gain 为 0）不检查；15.2 静态参数表与 `validateEffectParameters`/`buildRenderSnapshot` 不变，静态表范围错误仍在采样率检查之前；失败保留旧 prepared 状态（`docs/data-models.md` 17.7）。

- `engine`：旁路效果不参与 `locate` 的重置开销（`effects.cpp` 的 `EffectProcessor::reset()`）：`bypassed_ == true` 时直接返回（旁路效果照常不更新状态，状态恒为 `prepare` 后的初值），`enabled == true` 的清零语义不变；`reset()` 仍 `noexcept`、零分配（`docs/data-models.md` 17.11）。

- `tests`：`tests/engine/render_snapshot_effects_test.cpp` 追加 `effectProcessorEqRejectsBandFrequenciesAtOrAboveNyquist`（16 kHz 高架 12000 拒绝与精确消息、8000/8001 拒绝、7999 与 48 kHz 16000 通过、中/低频段边界、多违规 low→mid→high 顺序、恒等段与全零 gain 通过、静态表错误仍在先、失败保留旧输出）与 `eqAt16kHighShelfImpulseStaysFinite`（16 kHz 合法高架单位脉冲 4096 帧有限且峰值 < 10）；`tests/engine/renderer_effects_test.cpp` 追加 `rendererPrepareRejectsEqBandsAtNyquistAndKeepsPriorState`、`rendererLocateBypassedEffectsMatchEmptyChain`、`rendererLocateBypassedChainDoesNotAllocate`、`rendererLocateBypassedDelayChainStaysWithinBudget`（8 个旁路 delay 1000 次 `locate` < 200 ms）、`rendererLocateStillResetsEnabledDelay`；`tests/engine/renderer_locate_test.cpp` 追加 `locateBypassedEffectsMatchEmptyChain`、`locateBypassedDelayChainWithinBudget`、`locateEnabledDelayStillResetsState`（819 测试）。

- `io`：三处原子写（`ProjectJson::save`、`WavWriter::save`、CLI `writeBytesAtomically`）改为独占创建唯一临时文件 `<目标文件名>.<N>.tmp`（`std::filesystem::path` 拼接；Windows `_wfopen(..., L"wbx")` 宽字符路径、其他平台 `std::fopen(..., "wbx")`，`N` 1..32；全部失败报既有 `cannot open output file: <tempPath>`），写失败只删本次临时文件；替换直接 `rename`，**任何**失败都不再 `remove(path)`（旧目标保留），失败后目标为目录时报 `output path is a directory: <path>`；三处都在创建临时文件前做目录检查（`WavWriter::save` 由 `rename` 失败后移到创建前）；预先存在的 `<目标>.tmp`/`<目标>.1.tmp` 不再被截断或删除，非 ASCII 目标路径可保存（`docs/data-models.md` 17.1）。

- `io`/`cli`：`ProjectJson::read`、`CommandJson::parse`、`QueryJson::run` 在解析前拒绝原始 `0x00` 字节，抛 `ProjectJsonError`/`CommandJsonError`/`QueryJsonError` 的 `invalid JSON: raw NUL byte in input`（`Project JSON: `/`Command JSON: `/`Query JSON: ` 前缀；`\u0000` 转义与末尾空白仍合法；不修改 nlohmann；`docs/data-models.md` 17.6）。

- `tests`：`tests/io/wav_writer_test.cpp`、`tests/io/project_json_test.cpp`、`tests/io/command_json_test.cpp`、`tests/io/query_json_test.cpp`、`tests/cli_test.cpp` 追加用例：预置 `.tmp`/`.1.tmp` 在成功与失败后保留、无编号临时文件残留、非 ASCII 目标路径保存、缺失父目录报 `.32.tmp` 路径、目录目标无临时文件；三个 JSON 入口对 `\0`/`\0garbage` 的精确错误消息、`\u0000` 转义仍可解析、普通垃圾消息不变；CLI `show`/`edit`/`query`/`json2midi` 的 NUL 输入（`edit` 不写输出）与 `json2midi`/`render`/`edit` 预置 `.tmp` 保留（新增 9 个用例）。

- `core`：`Editor` 历史栈分配失败强异常安全（`editor.cpp`）：`executeBatch` 先在局部工程上执行命令，成功后先把事务前工程拷贝入 `undo_`（可能抛 `std::bad_alloc`，抛错时 `project`/`version`/两栈均未改），再以不抛出的移动/标量赋值提交 `project`、`version`、清空 `redo_`（无论 `undoLimit` 是否为 0）与裁剪 `undo_`；`undo`/`redo` 先把当前工程拷贝入目标栈（`undo` 入 `redo_`、`redo` 入 `undo_`，`undoLimit_ == 0` 时不分配），成功后再移动恢复工程并按 `max(恢复目标 nextId, 当前工程 nextId)` 设置 `nextId`；私有 `pushUndo` 移除，公开 API 不变；`document.cpp` 的 `allocateId` 在 `nextId >= kMaxIdSequence` 时抛 `std::out_of_range("ID sequence exhausted")` 且不改 `nextId`（最大可分配序号 `0xFFFFFFFE`，`nextId == 0xFFFFFFFF` 合法可保存）（`docs/data-models.md` 17.4、17.5）。

- `tests`：`tests/core/editor_test.cpp` 追加 `editorHistoryAllocationFailureLeavesStateUnchanged`（`failAllocationsAfter` 对 `executeBatch`/`undo`/`redo` 逐分配点注入，`project() == 原工程`、`version`/两栈深度不变，之后继续编辑结果与对照一致）、`editorZeroUndoLimitExecuteBatchClearsRedo`、`editorZeroUndoLimitConstructorExecuteBatchClearsRedo`；`tests/core/document_test.cpp` 追加 `documentAllocateIdRejectsAtMaxIdSequence`、`documentExhaustedIdSequenceRollsBackEditorBatch`；`tests/io/project_json_test.cpp` 更新 `allocateId` 上限断言（`nextId = kMaxIdSequence - 1` 分配 `t4294967294`、`nextId == kMaxIdSequence`、再分配抛 `std::out_of_range`）（814 测试）。

- `io`：SMF 非 UTF-8 轨道名与通道消息数据字节校验（`midi_importer.cpp`、`smf_reader.cpp`）：`importSmf` 以 RFC 3629 严格规则校验 `FF 03` 轨道名，非空但非法 UTF-8 时替换为默认名 `Track <N>` 并追加 warning `SMF track <N>: non-UTF-8 track name replaced with "Track <N>"`（`SmfReader` 保留原始字节，不转码；空名默认名不写 warning）；`SmfReader` 的 `readDataByte` 对通道消息 `data1`/`data2`（显式状态与 running status 共用、两字节与单字节）读到 `>= 0x80` 抛 `SmfParseError("SMF: data byte out of range: 0xNN")`（两位小写十六进制；元事件/SysEx/系统消息/VLQ 不检查）（`docs/data-models.md` 17.3、17.12）。

- `tests`：`tests/io/midi_importer_test.cpp` 追加 `importerKeepsValidUtf8TrackNames`、`importerReplacesNonUtf8TrackNamesWithDefaultAndWarning`、`importerEmptyTrackNameUsesDefaultWithoutWarning`、`importerUsesSourceTrackNumberForReplacedNames`；`tests/io/smf_reader_test.cpp` 追加 `smfReaderRejectsOutOfRangeChannelDataBytes`、`smfReaderRejectsOutOfRangeDataBytesWithRunningStatus`、`smfReaderAllowsHighBytesInNonChannelData`；`tests/cli_test.cpp` 追加 `cliMidiToJsonReplacesNonUtf8TrackNameWithWarning`。

- `cli`：跨目录另存重算相对音频源路径（`cli_app.cpp`）：`edit <in> <commands> <out>` 与 `session save <out>` 写盘前在局部工程副本上把相对 `audioSources[].path` 从旧基准（输入工程父目录 / 会话当前基准）重算为相对新输出目录（`oldAbs = absolute(oldBase).lexically_normal()` 与 `newAbs` 相同则不改；绝对路径不变；`abs = (oldAbs / stored).lexically_normal()`，`rel = abs.lexically_relative(newAbs)`，空则写 `abs` 的 `/` 分隔 UTF-8、`"."` 保留原串、否则写 `rel`）；不修改 `Editor` 手中的工程；`session <project.json>` 的当前基准初始为工程文件父目录、每次成功 `save` 后更新为输出目录、失败不变；公开 `runSession` 签名不变（无工程路径时跳过重算，v0.8.0 FR-5 按 CWD 解析不变）；`docs/data-models.md` 17.2。

- `tests`：`tests/cli_test.cpp` 追加 `cliEditCrossDirectorySaveRebasesAudioSourcePaths`、`cliEditSameDirectorySaveKeepsAudioSourcePaths`、`cliEditSourcePathResolvingToNewBaseKeepsOriginalString`、`cliEditTargetDirectoryWithoutSourceStillResolvesToOriginalSource`、`cliEditAbsoluteAudioSourcePathIsUnchanged`、`cliSessionSaveRebasesAudioSourcePathsAcrossDirectories`（6 个用例，含跨目录渲染 PCM 逐字节相等与首样本 +1000、同目录/等价写法不变、绝对路径不变、`session` 连续 `save` 与失败不改基准、内存工程 `path` 不变）。

- `cli`：`session` 在设备线程退出后自动清理（`cli_app.cpp`）：`runSessionWithProjectPath` 在每条非空命令（`parseSessionLine` 返回 true 之后、分派之前，含 `quit`/`exit`）前检查 `playback.isActive() && playback.device != nullptr && !playback.device->running()`，为真则 `playback.stopPlayback()`（`device->stop()`、销毁会话与设备、`active = false`；不输出 `stopped`，保留 `SessionPlaybackConfig` 的 loop/metronome 配置）；之后命令按 `inactive` 语义处理，`play` 重新调用设备工厂（`docs/data-models.md` 17.9）。

- `core`：`TempoMap` 精确累计（`tempo_map.cpp`/`tempo_map.hpp`）：改为 64 位整数「微秒·tick」单位 `startUnits`/`U`（`U ≤ kMaxTick × 0xFFFFFF < 2^52`），`tick < 0` 夹 0、`tick > kMaxTick` 夹 `kMaxTick`；`framesForTick = q·sampleRate + (2·r·sampleRate + D)/(2·D)`（`U = q·D + r`，`D = 960 000 000`，仅 uint64，无 128 位/浮点舍入，半离零）；`secondsForTick = double(U)/double(D)`（误差 ≤ 0.5 ULP）；`framesPerTick`/`tickForSeconds` 契约不变（`tickForSeconds` 用 `startUnits` 导出的 `startSeconds` 查找段）；等价分段（插入同速事件）对所有 tick 结果完全一致（`docs/data-models.md` 17.10）。

- `tests`：`tests/cli_test.cpp` 追加 `cliSessionDeviceExitCleansUpBeforeNextCommand`、`cliSessionDeviceExitDoesNotPublishSnapshotOnEdit`；`tests/core/tempo_map_test.cpp` 追加 `tempoMapEquivalentSegmentsAreExactAtHalfFrame`、`tempoMapEquivalentSegmentsMatchExactOracleOnGrid`、`tempoMapMultiSegmentMatchesExactOracle`、`tempoMapClampsPastMaxTick`、`tempoMapHalfFrameBoundariesRoundUp`。

- `io`：导入器与 v1 迁移的 clip `lengthTicks` 覆盖最后一条控制事件（`midi_importer.cpp` 的 `clipContentLength`、`project_json.cpp` 的 `migrateV1`）：控制事件占 `[tick, tick+1)`，`lengthTicks = min(max(音符结束跨度, 最后控制事件相对 tick + 1), kMaxTick - clipStart)`（零跨度取 1、上限截断不变；仅含音符轨道结果不变；`buildRenderSnapshot`/`Renderer` 窗口语义不变）；末尾 CC64 松踏板不再落在半开窗口右端点之外（`docs/data-models.md` 17.8）。

- `tests`：`tests/io/midi_importer_test.cpp` 追加 `importerClipLengthCoversTrailingControlEvent`（pedal 字节 → `lengthTicks == 961`、事件含 tick 960 CC64=0、`renderOffline` 26400 帧、往返相等）、`importerClipLengthForControlOnlyAndMixedContent`；`tests/io/project_json_test.cpp` 的 `v1MigrationShiftsRelativeTicksAndClampsLength` `lengthTicks` 600 → 601；`tests/io/roundtrip_test.cpp` 的 `makeRichProject` 夹具 `pianoClip.lengthTicks` 960 → 961。

- `tests`：独立黑盒验收套件 `tests/acceptance/acceptance_test.cpp` 更新到 v0.9.2：4 处既有 `lengthTicks` 断言按 FR-8 更新（`testAllControlEventsMapping` 1020→1021、`testPitchBendCombinationExhaustive` 0→1、`testJsonShape` 960→961、`testV1MigrationEdgeCases` 400→401）；新增 `testV092`（分组 `v0.9.2 test feedback fix`，107 项新检查：预置 `.tmp`/`.1.tmp` 保留且无编号临时文件、目录目标精确消息、跨目录另存 `audioSources[0].path == "../v092_a/take.wav"` 且渲染逐字节相等首样本 +1000、GBK 轨道名 warning 与 `show` 可读、末尾 CC64 `lengthTicks == 961` 且 `frames=26400`、原始 NUL 的 `show`/`edit`/`query`/`json2midi` 精确消息、SMF 数据字节 `0x80` 精确消息与合法弯音对照）；运行 `checks=3206 failures=0`。

## v0.9.1 - 2026-12-30

### Fixed

- `engine`：`Renderer::prepare` 强异常安全（`renderer.cpp`）：配置校验、事件/音频/效果校验、构造 `TempoMap`、构建 `TrackVoiceParams`/`TrackMix`/`PreparedAudioClip`/`EffectProcessor` 表、`scheduled_`（含兜底合成事件与稳定排序）、`totalFrames_`、pedal/gain/bend 点表、`trackLeft_`/`trackRight_` 全部先在局部对象中完成；全部成功后以只含 noexcept 操作（标量赋值、`fill`、`swap`、`tempoMap_ = std::move(localTempoMap)`）的提交段一次写入 `Impl`。任何抛出（`std::invalid_argument`、`std::bad_alloc`、`TempoMap` 构造）后保持调用前的 prepared 状态，未 prepare 时保持未准备；校验顺序、消息与成功路径输出与 v0.9.0 逐字节一致（`static_assert(std::is_nothrow_move_assignable_v<core::TempoMap>)` 固定提交段）。

- `tests`：`tests/allocation_hook.hpp` 增加分配失败注入（`failAllocationsAfter(allowed)`/`clearAllocationFailure()`，`operator new` 在抛 `std::bad_alloc` 前先清除注入开关），`tests/engine/click_track_test.cpp` 的全局 `operator new` 读取注入开关（既有计数与断言不变）；新增 `tests/engine/renderer_prepare_exception_test.cpp`（5 个用例：钩子自检、校验错误路径的旧状态保持与未准备态保持、全新 `Renderer` 首次 prepare 分配失败保持未准备、已有旧状态时 `allowed = 0,1,2,...` 逐分配点注入失败后旧状态与输出逐字节不变）。

- `engine`：`PlaybackSession` 状态发布内存序（`playback.cpp`）：构造函数与 `render()` 内对 `playing_`/`finished_`/`positionFrames_`/`totalFrames_` 的全部 `.store` 改为 `std::memory_order_release`（22 处），与 getter 的 `acquire` 配对；其他原子量内存序不变，行为不变。

- `core`：`validateProject` 拒绝同一轨道中重复 `parameter` 的 `automation` lane（`document.cpp` 的 `Validator::checkTrack`）：`ai > 0` 时 `lane.parameter == track.automation[ai - 1].parameter` 报 `automation parameter '<parameter>' is duplicated`（路径 `/tracks/<ti>/automation/<ai>`，下标从 0 起），`lane.parameter <` 仍报 `automation must be sorted by parameter`；检查位置不变（`checkAutomationLane` 之前）；`sortAutomation` 不变。

- `tests`：`tests/core/document_test.cpp` 追加 `documentRejectsDuplicateAutomationParameter`（两条 `gain`/两条 `pan`/`gain` 后 `pan` 合法/`pan` 后 `gain` 只报排序/三条 `gain` 报两条重复/重复 lane 的其它错误照常报告）；`tests/io/project_json_test.cpp` 追加 `v2JsonRejectsDuplicateAutomationParameter`（v2 与 v5 文本中重复 `gain` lane 读取抛 `ProjectJsonError`，消息全等；`gain` + `pan` 合法）。

- `io`：文件入口对目录路径的统一处理（`project_json.cpp`、`command_json.cpp`、`smf_reader.cpp`）：`ProjectJson::save` 在 `serialize(project)` 之后、创建 `.tmp` 之前检查 `is_directory(path, ec)`，目录目标抛 `ProjectJsonError("Project JSON: output path is a directory: <path>")`（不创建 `.tmp`、不改动/删除目录，修复 Windows 替换失败清理路径经 `remove(path)` 删除空目录的问题；非法工程仍先报序列化错误）；`ProjectJson::loadFile`、`CommandJson::loadFile`、`SmfReader::readFile` 在打开前检查 `is_directory`，目录输入报与不存在文件相同的 `cannot open file: <path>`（前缀分别为 `Project JSON: `、`Command JSON: `、`SMF: `）；`WavWriter::validate` 在 `sampleRate <= 0` 之后增加 `sampleRate > 0x3FFFFFFF` → `std::invalid_argument("WavWriter: sampleRate exceeds 32-bit byteRate limit")`（`byteRate = sampleRate × 2 × 2` 为 32 位字段，不回绕）。

- `cli`：`writeBytesAtomically`（`json2midi` 输出）在创建 `.tmp` 之前检查 `is_directory(path, ec)`，目录目标抛 `std::runtime_error("output path is a directory: <path>")`（顶层输出 `error: output path is a directory: <path>`、退出码 1，目录保留、无 `.tmp`）；`runQueryFile` 在打开查询文件前检查 `is_directory(queryPath, ec)`，目录输入抛 `std::runtime_error("cannot open file: <path>")`（与不存在时一致）。

- `tests`：`tests/io/project_json_test.cpp` 追加 `v3ProjectJsonSaveRejectsDirectoryTargets`（空目录/非空目录目标抛错、目录与内容保留、无 `.tmp`）、`v3ProjectJsonSaveDirectoryCheckRunsAfterSerialization`（非法工程仍先报序列化错误）、`v3ProjectJsonLoadRejectsDirectory`（`loadFile`/`load` 目录报错、不存在路径消息不变）；`tests/io/command_json_test.cpp` 追加 `commandJsonLoadFileRejectsDirectory`；`tests/io/smf_reader_test.cpp` 追加 `smfReaderReadFileRejectsDirectory`；`tests/io/wav_writer_test.cpp` 追加 `wavWriterAcceptsMaximumSampleRate`（`0x3FFFFFFF`：`byteRate == 0xFFFFFFFC`）与 `wavWriterRejectsSampleRateAboveByteRateLimit`（`0x40000000`/`0x7FFFFFFF`、`channels` 与 `sampleRate <= 0` 先报、`save` 不留文件/`.tmp`）；`tests/cli_test.cpp` 追加 `cliDirectoryTargetsReportConsistentErrors`（`json2midi`/`edit` 目录输出、`query`/`show`/`midi2json`/`edit` 目录输入的消息与目录保留）。

- `cli`：`play` 观察设备线程退出并新增可测试入口（`cli/cli_app.cpp`、`cli/cli_app.hpp`）：等待循环条件改为 `!session.finished() && gStopRequested == 0 && device->running()`，设备线程因错误退出（`running()` 变 false）时与播完路径一致地 `session.stop(); device->stop();` 并返回 0，不再在未给 `--seconds` 时挂死；新增 `int daw::cli::runPlay(const std::filesystem::path& projectPath, bool hasSeconds, double seconds, AudioDeviceFactory deviceFactory)`，完整吸收原 `playProject` 流程（`gStopRequested = 0`、迁移提示、音频源读取先于设备创建、设备工厂返回空指针输出 `error: audio device factory returned null` 并返回 1、信号处理安装/恢复在循环周围且异常路径也恢复、异常在内部捕获输出 `error: <message>` 返回 1、已创建设备先 `stop()` 再销毁且正常路径不重复 `stop()`），`run()` 的 `play` 分支参数解析后调用 `runPlay(..., &daw::platform::createDefaultAudioDevice)`；顶层 `play` 的语法、`device:`/`playback:` 摘要行与退出码（1/2）不变。

- `tests`：`tests/cli_test.cpp` 追加 `cliRunPlayStopsWaitingWhenDeviceExits`（自定义设备 `running()` 在有限次查询后变 false：退出码 0、stdout 两行摘要精确相等、`stop()` 调用一次、不挂死）、`cliRunPlaySecondsLimitAndFinishedPaths`（`--seconds` 到时与播完两条正常路径）、`cliRunPlayReportsErrorsWithoutSummary`（非法 JSON/未知 instrument/缺失音频源/元数据不匹配/工厂空指针/工厂抛异常/`start()` 失败：退出码 1、stdout 为空、stderr 精确消息、已创建设备被 `stop()`）。

- `tests`：独立黑盒验收套件 `tests/acceptance/acceptance_test.cpp` 追加 `testV091`（分组 `v0.9.1 audit fix`，23 项新检查，既有断言与夹具未改）：重复 `automation` lane 的 v5 工程经 `show`/`edit` 被拒（`error: Project JSON: automation parameter 'gain' is duplicated at /tracks/0/automation/1`，`edit` 不写输出）、`gain`+`pan` 两 lane 合法；`show`/`query`/`midi2json` 对目录输入的 `cannot open file` 消息；`json2midi`/`edit` 对目录输出的 `output path is a directory` 消息、目录保留、无 `.tmp`；运行 `checks=3099 failures=0`。

## v0.9.0 - 2026-12-29

### Added

- `core`：`EffectKind { Eq, Compressor, Delay, Reverb }` 与 `effectKindName`/`parseEffectKind`；`EffectParameter { name, value }`、`Effect { id, kind, enabled, parameters }`、`IdKind::Effect = 'f'`、`Track.effects`（`automation` 之后，顺序即插入链顺序，`sortProject` 不排序）；`EffectParameterSpec`/`effectParameterSpecs(EffectKind)`（15.2 参数表：`eq` 7、`compressor` 5、`delay` 3、`reverb` 4 个参数，按 `name` 升序）与 `formatEffectNumber`（`std::to_chars` 最短形式）；`validateProject` 按 15.1 顺序校验效果（`checkId(Effect)`、逐参数先名字 `not valid for <kind>` 再数值 `must be finite`/`out of range <min>..<max>`、重复 `is duplicated`/未排序 `sorted by name`、缺失 `is missing`；`checkTrack` 内 `effects` 在 `instrument` 之后、`clips` 之前）。
- `io`：`daw.project` 升到 schema v5（`kProjectVersion = 5`、`ProjectJson::kVersion = 5`）：Track 在 `instrument` 与 `clips` 之间总是写出 `effects`（空 `"effects": [],`；效果对象 8 空格 `{`、字段 10 空格、参数项 12 空格 `{ "name": ..., "value": ... }`，`value` 用 `formatNumber`）；v5 解析 `effects` 可省略、元素字段 `id`/`kind`/`enabled`/`parameters` 必填（`kind` 非字符串报 `kind must be a string`、未知字符串报 `kind is not a known effect kind: <kind>`），v1–v4 不解析 `effects`（丢弃）；`parseV5`、`read` 的 v4 分支显式 `sourceVersion = 4`；v1–v4 自动迁移到 v5、只写 v5；`version` 0/6/非整数/缺失报错；CLI 迁移提示 `to version 5`；`QueryJson::track`/`tracks` 在 `instrument` 与 `clips` 之间输出 `effects`（紧凑 JSON，空 `"effects":[]`）。
- `tests`：新增 `tests/core/effect_test.cpp`（14 个用例：模型、`f` ID、参数表、`validateProject` 全部新错误与路径/顺序、`sortProject` 不排序、1000 效果计时）与 `tests/io/project_json_v5_test.cpp`（21 个用例：v5 文本与键序、往返、省略/未知字段、v4/v3/v2/v1→v5 迁移与丢弃 `effects`、v5 拒绝、版本、计时）；更新 `project_json_test`/`project_json_v3_test`/`project_json_v4_test`/`roundtrip_test`/`query_json_test`/`command_json_test`/`cli_test` 的 schema v5、迁移提示与 Track 文本断言。
- `core`：5 个效果命令 `add_effect { trackId, kind, parameters? }`（默认参数表、按输入顺序逐项校验先名字后数值、同名后者覆盖前者、结果按 `name` 升序、追加链尾、分配 `f` ID 进 `createdIds`）、`remove_effect { effectId }`、`set_effect_enabled { effectId, enabled }`、`set_effect_param { effectId, name, value }`、`move_effect { effectId, index }`（n = 移动前个数，移除后插入到 `index`，越界 `effect index out of range 0..<n-1>`）；`CommandResult.affectedEffects`（`affectedAudioSources` 后、`createdIds` 前）；错误消息 `effect '<id>' does not exist`、`unknown effect kind '<kind>'`、`effect parameter '<name>' is not valid for <kind>`/`must be finite`/`out of range <min>..<max>`（`formatEffectNumber`）；`remove_track` 计入被删轨道效果数；`add_track` 新轨 `effects` 为空。
- `io`：命令 JSON 解析 5 个效果 op（`isKnownOp` 共 47 个；`add_effect` 可选 `parameters` 数组元素 `{ name, value }`，字段缺失/类型错按既有 `requireString`/`requireBool`/`requireNumber`/`requireInt` 消息）；`QueryJson::track`/`tracks`/`get_track`/`list_tracks` 输出 `effects`（Track 模型部分见前条）；查询 op 仍 10 个。
- `tests`：`tests/core/effect_test.cpp` 追加 8 个用例（5 个命令默认/部分/同名覆盖/校验顺序/覆盖非法项/未知 kind·track·effect、`move_effect` 前移后移原地与越界、undo/redo、失败批次无副作用、`remove_track` 计数、`add_track` 空 `effects`）；`tests/io/command_json_test.cpp` 追加 4 个用例（`commandJsonParsesAllFortySevenOps`（保留 42 op 用例）、5 个 op 解析与执行一致、缺字段/类型错、未知 args 忽略）；`tests/io/query_json_test.cpp` 追加 2 个用例（含 0/1/2 效果的 Track 逐字符键序断言、`run` 的 `list_tracks`/`get_track`）；`tests/cli_test.cpp` 追加 3 个用例（`edit` 效果命令与 `query` `get_track`、`session` `batch`、`edit` 错误不写输出）。

- `engine`：`RenderSnapshot` 效果模型与效果处理器（`render_snapshot.hpp/.cpp`、新 `effects.hpp/.cpp`）：`RenderTrack.effects`（`samplerSourceIndex` 之后追加 `std::vector<core::Effect>`）；`buildRenderSnapshot` 两个重载把 `track.effects` 按原顺序拷贝并对每个效果按 15.1 步骤 2→3→4 校验（参数名无效/重复/未排序/缺失 → `render snapshot: effect '<id>' has invalid parameters`；值非有限或越界 → `render snapshot: effect '<id>' parameter '<name>' is out of range`），位置在轨道校验（gain/pan/instrument）之后、该轨 clips 之前；`validateEffectParameters(effect, prefix)`/`validateEffect(effect, prefix)`（`has unknown kind` 仅后者，供 `Renderer::prepare`）；`EffectProcessor`（可移动不可拷贝、默认空状态、`prepare(effect, sampleRate, prefix)` 局部构建后提交、`reset()` 复位状态不分配、`process(left, right)` 原地处理、`kind()`/`bypassed()`）：`eq` 三段 RBJ biquad（低架→峰值→高架，恒等段 `gainDb == 0` 置 `b0=1` 其余 0 不更新历史）、`compressor`（峰值检测 + dB 域 attack/release 一阶平滑 + makeup）、`delay`（每声道环形缓冲 `maxFrames = max(1, ceil(2.0*Fs))`、`D = clamp(llround(delayMs*0.001*Fs), 1, maxFrames)`、先读后写）、`reverb`（每声道 4 comb + 2 allpass，长度 `max(1, floor(base*Fs/44100))`，右声道 base +23，comb 低通 `damping` 直接作系数，`roomFeedback = 0.7 + 0.28*roomSize`，width 混合）；全部 `double` 运算按 15.3 顺序。

- `tests`：新增 `tests/engine/render_snapshot_effects_test.cpp`（32 个用例：快照拷贝顺序与校验消息/顺序/位置/非法 kind、`EffectProcessor` 各效果手写参考逐样本比对与 15.7 例子、旁路/reset/失败保留旧状态/移动）。

- `engine`：`Renderer` 每轨效果链（`renderer.cpp`、`renderer.hpp` 注释）：`Impl::effects_`（`std::vector<std::vector<EffectProcessor>>`，下标 = trackIndex，内层 = `RenderTrack.effects` 顺序）；`prepare` 在全部音频校验之后、任何 `impl` 状态修改之前按 tracks → effects 顺序调 `validateEffect(effect, "RenderSnapshot: ")`（`RenderSnapshot: effect '<id>' has unknown kind`/`has invalid parameters`/`parameter '<name>' is out of range`），再用局部 `preparedEffects` 完成全部 `EffectProcessor::prepare`，成功后在 `audioClips_` 提交处换入 `impl.effects_`（失败保留旧 prepared 状态）；`renderSample` 在 ⑥ audio clip 累加之后、⑧ master 求和之前增加 ⑦ 每轨效果链（`effects_[t]` 空则 `continue`，无额外浮点运算；`enabled == false` 的效果 `process` 直接返回不更新状态）；`locate` 复位全部效果状态（`reset()`，不分配）；效果不延长 `totalFrames`；无效果工程与 v0.8.0 逐字节一致。

- `tests`：`tests/allocation_hook.hpp` 把 `tests/engine/click_track_test.cpp` 的全局分配计数钩子（`daw::test::gAllocations`/`gCountAllocations`）共享给其它测试文件（`click_track_test.cpp` 既有断言未改）；新增 `tests/engine/renderer_effects_test.cpp`（16 个用例：链顺序与反序、`enabled == false` 跳过且状态不变、post-fader 位置（gain/automation/CC7 影响压缩器、muted 轨道输出 0、不影响其它轨、master 无效果）、四种效果经 Renderer 生效、`locate(0)`/`locate(f)` 复位、block size 32/64/512 一致与两次渲染一致、无效果工程逐字节一致与 `totalFrames` 不变、`prepare` 校验逐条消息/顺序与失败保留旧状态、零分配断言（自检 + `renderBlock`/`locate` 计数不增）、`PlaybackSession` 流式=离线含效果、循环回绕复位、`updateSnapshot` 切换后复位与 `liveRenderProgramCount()` 无泄漏）。

- `tests`：独立黑盒验收套件 `tests/acceptance/acceptance_test.cpp` 更新到 v0.9.0：既有夹具与断言按 FR-4 第 8 条更新（`kCanonicalV2`/`kEmptyV2`/`kMigrationV3`/`kBaseV2`/`kMarkersV3` 与 `v2Project`/`v2Track`/`v4AudioProject` 改 v5、Track 在 `instrument` 后总是写 `"effects": [],`、`value("version", -1), 4` 改 5、文本断言改 `"version": 5,"`、迁移提示 `to version 5`、未知版本 5→6 含 `testV07UnsupportedVersion6`、Track 键列表 12 项与 `tr->size()` 12U、9-op 输出 2 处 Track 加 `"effects":[]`），新增 5 个 v0.9.0 用例（`edit` 效果命令与链顺序/默认参数/摘要、效果命令错误 15 条 schema 错误与越界/未知 kind 等、`get_track`/`list_tracks` 逐字符输出 `effects`、v4→v5 迁移提示与 stray `effects` 丢弃、含 `delay`/`eq` 的 `render` 与干声不同且为平移/`enabled:false` 等于干声/链顺序不同/`frames=` 不变）；运行 `checks=3076 failures=0`。

## v0.8.0 - 2026-12-28

### Added

- `io`：`WavReader`（`wav_reader.hpp/.cpp`）：`WavData { sampleRate, channels, frameCount, interleaved }`、`WavParseError`（`WAV: ` 前缀）、`WavReader::parse(std::span<const std::uint8_t>)` 与 `readFile(path)`；只读 16-bit PCM 立体声 RIFF/WAVE（`fmt ` 格式 1、位深 16、声道 2、采样率 > 0，块顺序与错误消息按 `docs/data-models.md` 14.4：`not a RIFF/WAVE file`/`truncated chunk`/`fmt chunk too small`/`unsupported audio format`/`bitsPerSample must be 16`/`channels must be 2`/`sampleRate must be positive`/`data chunk before fmt chunk`/`data chunk length is not a multiple of the frame size`/`missing fmt chunk`/`missing data chunk`，未知块跳过含奇数 size 填充字节，`data` 长度 0 合法），解码 `std::max(-1.0f, v / 32767.0f)`；`readFile` 打不开报 `WAV: cannot open file: <path>`；`WavWriter::serialize → parse → serialize` 逐字节相等。

- `tests`：新增 `tests/io/wav_reader_test.cpp`（15 个用例：往返、手算解码、未知块与填充、全部错误消息与顺序、`readFile`、1 秒 48kHz 解析计时）。

- `core`：`ClipKind { Midi, Audio }` 与 `clipKindName`/`parseClipKind`；`Clip` 在 `controlEvents` 之后追加 8 个带默认值的新字段（`kind`、`sourceId`、`sourceOffsetTicks`、`gain`、`fadeInTicks`、`fadeOutTicks`、`loopEnabled`、`loopTicks`）；`AudioSource { id, path, sampleRate, channels, frameCount }`、`IdKind::AudioSource = 's'`、`Project.audioSources`（`markers` 与 `tracks` 之间）；`validateProject` 增加 `checkAudioSources`（在 markers 之后、tracks 之前）、midi clip 五个默认值检查、audio clip 的 sourceId/notes/controlEvents/gain/offset/fade 检查、循环三条检查、采样器 `sampler source '<preset>' does not exist`。

- `io`：`daw.project` 升到 schema v4（`kProjectVersion = 4`、`ProjectJson::kVersion = 4`）：顶层 `markers` 与 `tracks` 之间增加 `audioSources`（空数组写作 `"audioSources": [
  ],
`）；clip 在 `controlEvents` 之后总是写出 8 个新键（10 空格缩进，`loopTicks` 无尾逗号，`controlEvents` 行总是带逗号）；`parseV2`/`parseV3`/`parseV4` 各自在末尾调用一次 `validateProject`，v2/v3 按原规则解析 clip（新字段忽略取默认），v4 解析新字段与 `audioSources`；v1/v2/v3 自动迁移到 v4、只写 v4（v3 路径 `sourceVersion = 3`）；`version` 0/5/非整数/缺失报错；`QueryJson::clip` 在 `controlEvents` 之后输出 8 个新字段。

- `tests`：新增 `tests/core/audio_clip_test.cpp`（15 个用例：模型、`s` ID、`validateProject` 全部新错误与路径/顺序、采样器源引用、1000 audio clip 校验与序列化计时）与 `tests/io/project_json_v4_test.cpp`（21 个用例：v4 文本与键序、往返、省略/未知字段、v3/v2/v1→v4、拒绝、版本、计时）；更新 `project_json_test`/`project_json_v3_test`/`roundtrip_test`/`query_json_test`/`command_json_test`/`cli_test` 的 schema v4、迁移提示与 clip 文本断言。

- `engine`：`RenderSnapshot` 音频模型与 MIDI clip 循环（`render_snapshot.hpp/.cpp`）：`AudioSourceBuffer`、`AudioSourceTable`（`std::map<std::string, AudioSourceBuffer>`）、`RenderAudioSource { id, sampleRate, frameCount, interleaved }`、`RenderAudioClip`（10 个字段）、`RenderTrack.samplerSourceIndex = -1`、`RenderSnapshot.audioSources`/`audioClips`；`buildRenderSnapshot(project, audio)` 重载（无表重载对无音频工程与 v0.7.0 相同、对含 audio clip 或 `builtin.sampler` 轨道的工程抛 `render snapshot: audio data is required for '<sourceId>'`；带表重载按 tracks → 每轨 instrument 再 clips 校验被引用源，报 `render snapshot: audio clip source '<id>' does not exist`/`audio data is missing for '<id>'`/`audio source '<id>' has invalid sample rate`/`channels must be 2`/`audio data for '<id>' does not match the project`/`audio clip gain must be finite`/`must not be negative`；`audioSources` 只含被引用源按 ID 字典序）；`validateTrack`/`makeRenderTrack` 对 `builtin.sampler` 不查 `findBuiltinPreset`（`RenderTrack.preset` 取默认）；MIDI clip 循环展开（只展开 `rel < loopTicks`；副本终点 `min(rel + k × loopTicks + durationTicks, (k+1) × loopTicks, lengthTicks)`；`noteInstance` 按 k 升序 → 规范顺序；未校验工程循环字段按非循环防御不抛错）；`endTick` 取进入 `events` 的事件与 `lengthTicks > 0` 的 audio clip 末端最大值。

- `tests`：新增 `tests/engine/render_snapshot_audio_test.cpp`（30 个用例：MIDI 循环 FR-3 验收、无表/带表重载、校验消息、`audioSources`/`audioClips` 排序与下标、`endTick`、采样器轨道与未知 instrument）。

- `core`：音频命令 `add_audio_source { path, sampleRate, channels, frameCount }`（校验 `path must not be empty`/`sampleRate out of range 1..0x7FFFFFFF`/`channels must be 2`，分配 `s` ID 进 `createdIds`）、`remove_audio_source { sourceId }`（不存在 `audio source '<id>' does not exist`；被 audio clip 或 `builtin.sampler` 轨道引用时报 `audio source '<id>' is in use`）、`add_audio_clip { trackId, startTick, lengthTicks, sourceId, sourceOffsetTicks?, gain?, fadeInTicks?, fadeOutTicks?, loopEnabled?, loopTicks? }`、`set_audio_clip { clipId, sourceId?, sourceOffsetTicks?, gain?, fadeInTicks?, fadeOutTicks? }`（非 audio clip 报 `clip '<id>' is not an audio clip`）、`set_clip_loop { clipId, loopEnabled, loopTicks }`（midi 与 audio 均可用）；`CommandResult::affectedAudioSources`；既有音符/控制事件/量化/切分命令与 `merge_clips`（先 first 再 second）对 audio clip 报 `clip '<id>' is not a midi clip`；`add_track`/`set_track_instrument` 对 `builtin.sampler` 的 `preset` 校验存在源（`sampler source '<preset>' does not exist`）；`move_clip`/`resize_clip`/`remove_clip`/`remove_track` 对 audio clip 保持可用。`core::query::listAudioSources`（工程数组顺序）、`findAudioSource`、`ProjectSummary.audioSources`。

- `io`：命令 JSON 解析 5 个新 op（`isKnownOp` 共 42 个；`requireUnsignedInt64` 报 `args.frameCount must be an integer`/`must not be negative`）；`QueryJson::audioSources`（紧凑数组，键序 `id`/`path`/`sampleRate`/`channels`/`frameCount`）与 `daw.query` op `list_audio_sources`（共 10 个查询 op）；`ExportReport.skippedAudioClips`，`exportSmf` 跳过 `ClipKind::Audio` 的 clip 并计数。

- `tests`：`tests/core/audio_clip_test.cpp` 追加 5 个新命令与既有命令拒绝/允许、`add_track`/`set_track_instrument` 采样器校验、`listAudioSources`/`findAudioSource` 用例；`tests/core/query_test.cpp` 追加 `listAudioSources`/`findAudioSource`/`summarizeProject`；`tests/io/command_json_test.cpp` 追加 5 个新 op 解析/执行一致性与缺字段/类型错、`commandJsonParsesAllFortyTwoOps`（原 37 op 用例保留）；`tests/io/query_json_test.cpp` 追加 `audioSources`/`list_audio_sources`；`tests/io/midi_importer_test.cpp` 追加 `exportSmf` 跳过 audio clip；`tests/cli_test.cpp` 追加 `edit`/`session batch` 的音频命令与 `query` 用例。

- `engine`：`Renderer` 音频 clip 与采样器（`renderer.cpp`）：`prepare` 校验 `audioClips` 的 `trackIndex`/`sourceIndex` 越界（`RenderSnapshot: audio clip track index out of range`/`audio clip source index out of range`）、被引用源 `sampleRate == config.sampleRate`（`RenderSnapshot: audio source '<id>' sample rate must match the render sample rate`）、`interleaved` 非空且大小 `frameCount × 2`（`RenderSnapshot: audio source '<id>' data size mismatch`）、`samplerSourceIndex` 范围（`RenderSnapshot: sampler source index out of range`）、音频 clip 字段非负且 `startTick + lengthTicks` 不溢出（`RenderSnapshot: audio clip field out of range`）、`gain` 有限非负（`RenderSnapshot: audio clip gain out of range`），失败保留旧的 prepared 状态；仅校验被引用源；换算用 `TempoMap::framesForTick`（`startFrame`/`endFrame` 绝对位置，`sourceOffsetFrame`/`fadeInFrames`/`fadeOutFrames`/`loopFrames` 为从 tick 0 起的时长）；`renderBlock` 逐采样点：事件（采样器轨道 `samplerSourceIndex >= 0` 的 NoteOn 初始化采样器 voice：`position = 0`、`step = 2^((pitch − 60)/12)`、`amplitude = velocity/127 × 0.1`；NoteOff 立即失活，CC64 踏板下 `sustained`、抬起失活）→ 通道增益平滑 → 轨道增益 → `voices_` 池下标升序（采样器 voice：`i = floor(position)`，`i >= frameCount` 失活；`j = min(i+1, frameCount−1)`、`frac = position − i` 线性插值左右声道，无 ADSR/无低通；`position += step × bendRatio_[channel]`）→ `audioClips_` 快照顺序（`startFrame <= s < endFrame`：`t = s − startFrame`、`srcPos = sourceOffsetFrame + (loopEnabled && loopFrames > 0 ? t % loopFrames : t)`，`srcPos >= frameCount` 贡献 0，取整数帧不插值，乘 `gain × fadeIn(t) × fadeOut(t)`（淡入 `t/fadeInFrames`、淡出 `(L − t)/fadeOutFrames`）与 `trackLeft_`/`trackRight_`，**不乘通道增益**）→ 轨道按 `trackIndex` 求和写出；`totalFrames` 取既有 release 规则与所有 `lengthTicks > 0` 的音频 clip `endFrame` 的最大值；`trackParams_` 对采样器轨道 `releaseSamples` 置 0；`locate` 不改（音频无状态）。

- `tests`：新增 `tests/engine/renderer_audio_test.cpp`（28 个用例：音频 clip 源偏移/增益/淡入淡出/循环/不插值/不乘通道增益/多 tempo/零长度/累加/mute/`locate`/block size/确定性；采样器根音/步长/插值/pitch bend/踏板/通道增益/共享池/`totalFrames`/`locate`；混音顺序；`prepare` 校验消息与失败保留旧状态；`PlaybackSession` 流式=离线一致与 `updateSnapshot` 切换无泄漏；无音频工程输出与 v0.7.0 一致）。

- `cli`：`render`/`play`/`session` 音频源接线（`cli_app.cpp`）：`resolveAudioSourcePath` 把相对 `AudioSource.path` 解析为相对工程文件所在目录（绝对路径直接用；`session` 的 `runSession(Editor&, ...)` 不接收工程路径，相对路径相对进程当前目录）；`loadAudioSources` 只对存在引用的源（audio clip 的 `sourceId` 或 `builtin.sampler` 轨道的 `instrument.preset`）调用 `io::WavReader::readFile` 并构造 `AudioSourceTable`，未引用源不读文件，不在 CLI 层比对元数据（由 `buildRenderSnapshot` 报 `render snapshot: audio data for '<id>' does not match the project`）；`renderProject` 与 `playProject`（在 `createDefaultAudioDevice()` 之前读源）改调 `buildRenderSnapshot(project, table)`；`session` 的 `startPlayback` 与 `refreshSnapshot` 同用该重载（失败沿用 `error: WAV: ...` 不置 active 与 `error: snapshot: WAV: ...` 不更新快照）；无音频源的工程输出不变。

- `tests`：`tests/cli_test.cpp` 追加 7 个用例（相对路径源 `render` 与样本、`builtin.sampler` 渲染、忽略未引用源且与无音频基线逐字节一致、缺源与元数据不匹配退出 1 不写输出、`play` 缺源/不匹配在建音频设备之前报错、`session` 的 `play`/`batch` 刷新读源与删源后 `refreshSnapshot` 失败保持 active、`session play` 缺源保持 inactive）。

- `tests`：独立黑盒验收套件 `tests/acceptance/acceptance_test.cpp` 更新到 v0.8.0：既有夹具与断言按 FR-6 第 8 条更新（`kCanonicalV2`/`kEmptyV2`/`kBaseV2`/`kMigrationV3`/`kMarkersV3` 与 `v2Project`/`v2Clip` 改 v4、空 `audioSources`、clip 8 个新字段与 `controlEvents` 逗号、`topKeys` 10 项、clip 键列表 13 项、`value("version", -1), 3` 改 4、迁移提示 `to version 4`、未知版本改 5、`testV07ListMarkersQueryOp` 9-op 输出），新增 6 个 v0.8.0 用例（`edit` 音频命令与错误、`list_audio_sources` 查询、v3→v4 迁移提示、MIDI 循环渲染 `frames=14400` 与隐藏音符波形相等、含 audio clip 与 `builtin.sampler` 的 `render` 样本、采样器源校验）；运行 `checks=2789 failures=0`。

## v0.7.0 - 2026-12-27

### Added

- `core`：`Marker { id, tick, name }` 模型与 `Project.markers`（放在 `keySignatures` 与 `tracks` 之间）、`IdKind::Marker = 'm'`、`markerLess`/`sortMarkers`/`sortProject`（`tick` 升序 → `id` 字典序）；`validateProject` 增加 marker 校验（空 ID、非法 ID、序号重复（与其它对象共享全局序号）、`tick` 越界、空 name、规范顺序）。

- `io`/`cli`：`daw.project` 升级到 schema v3（顶层 `keySignatures` 与 `tracks` 之间增加 `markers` 数组）；v1、v2 文档自动迁移到 v3（v2 中若带 `markers` 按未知字段丢弃）、只写 v3；`ProjectJson::kVersion = 3`（新增 `kProjectVersion = 3`）；`LoadResult::migratedFromV1` 改为 `int sourceVersion`（读入的 `version`：1/2/3）；CLI 迁移提示改为 `note: migrated project from version <源版本> to version 3`（v1 与 v2 输入分别提示 `1 to 3`/`2 to 3`）。

- `tests`：新增 `tests/core/marker_test.cpp`（12 个用例：Marker 模型、`m` 前缀 ID、`markerLess`/排序、`validateProject` 各错误）与 `tests/io/project_json_v3_test.cpp`（22 个用例：v3 往返与文本、省略/未知字段、v3 拒绝、v2→v3、v1→v3、版本分支、1000 marker 校验/序列化计时）；更新 `project_json_test`/`roundtrip_test`/`roundtrip_migration_test`/`cli_test` 的 schema 版本与迁移断言（`cli_test` 追加 v2→v3 迁移提示用例）。
- `core`：marker 命令 `add_marker`/`remove_marker`/`set_marker`（`CommandResult::affectedMarkers`；`add_marker` 分配 `m` 前缀 ID 并写入 `createdIds`；`set_marker` 只改给定字段、无字段时也计 1；每次成功后 `sortMarkers`）；`core::query::listMarkers` 返回规范顺序拷贝。

- `io`：命令 JSON 解析 3 个 marker op（共 34 个 op）；`QueryJson::markers`（紧凑 JSON 数组，键序 `id`/`tick`/`name`）与 `daw.query` 新 op `list_markers`（共 9 个查询 op，`args` 规则同 11.1）。

- `tests`：新增 `tests/core/editing_commands_test.cpp`（11 个 marker 命令用例）；`query_test` 追加 2 个、`query_json_test` 追加 3 个、`command_json_test` 追加 4 个、`cli_test` 追加 2 个（`edit`/`session batch` 加 marker 并 `query list_markers` 查出）。
- `core`：量化命令 `quantize_notes { clipId, gridTicks, noteIds? }`（`QuantizeNotesCommand`；校验顺序 clipId → `gridTicks` 1..`kMaxTick` → `noteIds`（省略 = 全部音符；给出时 `resolveClipMemberIds` 去重、字典序集合顺序）→ 每个选中音符 `fitsInClip`；取整公式 `abs = clip.startTick + note.startTick`、`r = abs % gridTicks`、`2r >= gridTicks` 时进位到 `abs - r + gridTicks` 否则 `abs - r`、半格进位；只改 `Note.startTick`、不分配 ID、`affectedNotes` 计选中数、`sortNotes`）。

- `io`：命令 JSON 解析 `quantize_notes`（`clipId` 字符串、`gridTicks` 整数、`noteIds` 可选字符串数组；命令 JSON 共 35 个 op）。

- `tests`：`tests/core/editing_commands_test.cpp` 追加 13 个量化用例（含 1000 音符计时），`tests/io/command_json_test.cpp` 追加 4 个、`tests/cli_test.cpp` 追加 2 个（`edit`/`session batch` 量化后 `notes` 断言）。
- `core`：clip 切分与合并命令 `split_clip { clipId, tick }`、`merge_clips { firstClipId, secondClipId }`（`SplitClipCommand`/`MergeClipsCommand`）：`split_clip` 切点严格在 clip 内，左半保留原 ID、右半新 `c` ID，跨切点音符拆成左右两个（左保留 ID 截短、右新 `n` ID `startTick 0`），控制事件按绝对 tick 归属，新 ID 顺序（新 clip 先 → 跨切点音符按原规范顺序），计数 `affectedClips 2`/`affectedNotes`/`affectedControlEvents`；`merge_clips` 只接受同轨相邻且 first 在前的两个 clip，second 事件相对右移 `second.startTick − first.startTick` 并删除 second，不分配 ID。

- `io`：命令 JSON 解析 `split_clip`、`merge_clips`（`clipId`+`tick`、`firstClipId`+`secondClipId`；命令 JSON 共 37 个 op）。

- `tests`：`tests/core/editing_commands_test.cpp` 追加 14 个切分/合并用例（含 1000 音符计时），`tests/io/command_json_test.cpp` 追加 5 个、`tests/cli_test.cpp` 追加 3 个（`edit`/`session batch` 的 `split_clip`/`merge_clips`）。
- `core`：`Editor::setUndoLimit(std::size_t limit)`（把 `undoLimit_` 设为 `limit`，`undo_.size() > limit` 时从 `undo_.front()` 丢弃最旧快照直到相等，`limit == 0` 清空 `undo_`；`redo_`/`project_`/`version_` 不变、不抛异常；之后 `pushUndo` 按新上限保留）。

- `tests`：`tests/core/editor_test.cpp` 追加 5 个 `setUndoLimit` 用例；`tests/io/command_json_test.cpp` 追加 3 个（`commandJsonParsesAllThirtySevenOps` 37 op 汇总、6 个新 op 混合执行与直接 C++ 一致、6 个新 op 缺字段/类型错 `CommandJsonError`；原 31 op 用例不变）。
- `tests`：独立黑盒验收套件 `tests/acceptance/acceptance_test.cpp` 更新到 v0.7.0：既有断言按 FR-6 第 5 条更新（`kCanonicalV2`/`kEmptyV2`/`kBaseV2`/`kMigrationV3` 与 `v2Project` 改 v3 并带空 `markers`、`topKeys` 加 `markers`、6 处版本、6 处迁移提示、3 处未知版本改 4、`migratedFromV1` 不进 JSON 检查保持、`all31` 保持 31 op），新增 8 组 v0.7.0 用例（v3 往返、v2→v3、v1→v3、marker 命令、`list_markers`、`quantize_notes`、`split_clip`/`merge_clips`、`unsupported version 4`）；运行 `checks=2505 failures=0`。

## v0.6.0 - 2026-12-27

### Added

- `engine`：`buildRenderSnapshot` 展开四类控制事件（`render_snapshot.cpp`）：进入 clip 窗口的 CC7/CC11/CC64 → `RenderEventKind::ControlChange`（`controller` 为 CC 编号）、PitchBend → `RenderEventKind::PitchBend`（`controller` 为 0），`value` 为控制值、`channel` 为事件通道、音符字段为 0；其他控制事件仍不展开也不校验；四类事件在窗口判断前校验 `tick`/绝对 tick 上限（`kMaxTick`）、`channel` 0..15、CC `value` 0..127、PitchBend `value` 0..16383（`std::invalid_argument`，消息 `render snapshot: control event ...`）；事件排序改 `std::stable_sort`（同 tick 同 kind 保持 `controlEvents` 数组顺序）；`endTick` 含展开的控制事件。

- `tests`：新增 `tests/engine/render_snapshot_control_test.cpp`（展开字段、忽略类型、窗口、校验、同 tick/跨 clip 顺序、`endTick` 与 `ClickTrack` 拍点范围、无控制事件回归）；`render_snapshot_test.cpp` 两条控制事件用例按新语义更新。

- `engine`：`Renderer` 消费 CC7/CC11（`renderer.cpp`）：`ScheduledEvent` 增加 `controller`/`value`，`prepare` 把 `ControlChange`/`PitchBend` 也放入 `scheduled_` 并校验全部事件（`trackIndex`、`channel` 0..15、`ControlChange` 的 `controller ∈ {7,11,64}` 与 `value` 0..127、`PitchBend` 的 `value` 0..16383；非法抛 `std::invalid_argument`，失败保留原有 prepared 状态）；每通道 `volume`/`expression`/`channelGainTarget`/`channelGain` 状态、5ms 一阶平滑 `gainSmoothing = 1 − exp(−1/(0.005·sampleRate))`、每采样点事件之后更新、混音 `voiceSample × trackLeft × channelGain[voice.channel]`（右声道同）；通道状态跨轨道共享（muted 轨道的控制事件仍改同通道状态）；`prepare` 构建每通道 `GainPoint` 点表（同 sample 的 CC7/CC11 合并，各字段保留最后一条），`locate(frame)` 按严格小于 `position` 的最后点恢复 `volume`/`expression` 并直接置 `channelGain = channelGainTarget`（不重建平滑历史）。

- `tests`：新增 `tests/engine/renderer_control_test.cpp`（32 个用例：无控制事件回归、CC7/CC11 目标与组合、通道隔离、muted 轨道共享通道、平滑首步/收敛/采样率、同 sample 多条控制事件逐条处理、`locate` 各边界、快照切换恢复、`prepare` 校验与失败保留状态、block size 无关与确定性、总帧数不变）。

- `engine`：`Renderer` 消费 CC64 延音踏板与总帧数规则（`renderer.cpp`）：`Voice::sustained`，NoteOff 时踏板按下（`value >= 64`）则标记 `sustained` 不释放，抬起（`value < 64` 且此前按下）时释放该通道全部 `active && !releasing && sustained` voice；踏板一直未抬起时 `prepare` 在 `scheduled_` 追加每通道一条合成 `ControlChange(64, 0, sample = 最后一个 NoteOff 的 sample)` 并重新 `stable_sort`（不入快照）；`totalFrames` 改按 `hasRelease`/`lastRelease`/`held` 规则（显式布尔量、无 NoteOff 为 0）；`PedalPoint` 点表（含合成事件），`locate(frame)` 按严格小于 `position` 的最后点恢复 `pedalDown`。

- `tests`：`tests/engine/renderer_control_test.cpp` 追加 17 个 CC64 用例（延音与释放、阈值 64/63、同 sample 多条 CC64 `127→0→127`、通道隔离与跨轨道共享通道、未抬起兜底、多音延音、`locate` 按下/事件 sample/抬起后/合成点、同 tick 与折叠同 sample 顺序、`hasRelease` 规则（含 sample 0 的 NoteOff、flat preset 100 帧）、block size 与确定性、无踏板回归）。

- `engine`：`Renderer` 消费 Pitch Bend 并补全控制事件回归（`renderer.cpp`）：每通道 `bendRatio_`（初值 1.0），`bendRatio = std::exp2(((value − 8192) / 8192) × 2 / 12)`（±2 半音、分母 8192、立即生效，同 sample 最后一条为准），voice 相位推进改为 `phase += phaseIncrement × bendRatio[voice.channel]`（比值 1.0 时逐位不变）；`prepare` 构建每通道 `BendPoint` 点表（同 sample 保留最后一条）并重置 `bendRatio_`；`locate(frame)` 按严格小于 `position` 的最后 `BendPoint` 恢复 `bendRatio`（无则 1.0）。四类控制事件（CC7/CC11/CC64/Pitch Bend）至此全部消费。

- `tests`：`tests/engine/renderer_control_test.cpp` 追加 16 个 Pitch Bend 用例（中心值 8192 与无弯音一致、16383/0 公式与 `2^(2/12)` 差异、立即生效与新起 voice、同 sample 最后一条、通道隔离与跨轨道共享、`totalFrames`/包络/振幅不变、`locate` 严格小于与事件 sample/多次事件、两个方向快照切换、四类控制事件组合 block size 32/64/512 与两次渲染逐字节、12.7 例子 events/totalFrames 20400/释放对比与 `locate(15000)` 恢复）；两条无 CC7/CC11 回归用例的输入 PitchBend 改为中心值 8192（断言未改）；独立黑盒验收套件 2288 检查 0 失败（未更新）。

## v0.5.0 - 2026-12-26

### Added

- `core`/`cli`：`Editor::undoDepth()`/`redoDepth()` 只读计数；CLI `session <project.json>` 交互式会话（`cli_app.hpp` 的 `runSession(Editor&, istream&, ostream&, ostream&, AudioDeviceFactory)` 可测试入口；不打印提示符的行协议；`batch`/`undo`/`redo`/`status`/`show`/`notes`/`controls`/`automation`/`save`/`help`/`quit`/`exit`；`status` 第二行按 `docs/data-models.md` 第 11.5 节模板渲染；`help` 固定文本；`play`/`stop`/`loop`/`metronome` 的播放行为见后续条目）。
- `io`：`QueryJson` 补齐与查询请求文件 `daw.query`（`query_json.hpp`/`query_json.cpp`）：`QueryJsonError`、`summary`/`tracks`/`automation`、`run(project, queryJson)`（schema 1 + queries 的 8 个查询 op：`get_project_summary`/`list_tracks`/`get_track`/`get_clip`/`get_clip_notes`/`get_clip_control_events`/`get_track_automation`/`get_timeline`，错误前缀 `Query JSON: `，未知 ID 按 op 归属为 `clip '<id>' does not exist`/`track '<id>' does not exist`）；既有 `showLine`/`notes`/`controlEvents`/`track`/`clip`/`timeline` 输出不变。
- `cli`：新增 `query <project.json> <query.json>`（`QueryJson::run` 执行 `daw.query` 文件并输出结果数组；读文件失败 `error: cannot open file: <path>`）与 `automation <project.json> <trackId>`（输出该轨道 lane 数组；未知 trackId `error: track '<id>' does not exist`）；`printUsage` 增加两行。
- `cli`：`session` 播放命令与 `status` active 分支：`play`（`AudioDeviceFactory` 创建设备、`RenderConfig{info.sampleRate, info.bufferFrames}`、应用会话 `loop`/`metronome`、`device->start` 后 `session.play()`；`active` 且未 finished 时 `error: already playing`；finished 后先停旧会话再重新开始；工厂抛错/返回空/格式不满足保持 inactive）、`stop`、`loop <start> <end>`/`loop off`/`loop`（会话层校验 `end <= 0x0FFFFFFF`，`stop` 后保留、再 `play` 重新应用）、`metronome on|off`/`metronome`；播放中成功的 `batch`/`undo`/`redo` 自动 `updateSnapshot` + `collectRetired` 并输出 `snapshot: updated`；`status` 第二行三种字面模板（`active` 读 `PlaybackSession` getter）；`quit`/`exit`/EOF 静默停设备；`FakeDevice` 工厂测试（12 个新用例）。

## v0.4.0 - 2026-12-25

### Added

- `platform`：新建 `daw_platform` 模块与 `AudioDevice` 抽象（`audio_device.hpp`：`AudioDeviceInfo`、`AudioRenderCallback`、`AudioDevice`、`createDefaultAudioDevice`）；Windows WASAPI 共享模式事件驱动后端（`audio_device_wasapi.cpp`、`wasapi_format.hpp` 混音格式校验）；非 Windows 的 `createDefaultAudioDevice` 抛 `std::runtime_error`。
- `engine`：`Renderer` 实时扩展（`renderer.hpp`/`renderer.cpp`）：`prepare` 保存 `TempoMap` 成员；`locate(frame)`（截到 `totalFrames`、清 voice 池含 `filterState`、事件游标 `lower_bound`、automation 游标复位）、`frameForTick(tick)`（`prepare` 前抛 `std::logic_error`）、`positionFrames()`。
- `engine`：`ClickTrack` 节拍器（`click_track.hpp`/`click_track.cpp`）：拍点生成（`kProjectPpq`、拍号段、强拍/弱拍、`endTick` 截断、拍点上限 `kMaxClicks`）、强/弱 click 波形、`reset(frame)`、`mix(interleaved, frames, startFrame)`（绝对帧偏移、跨段继续、`kMaxActiveClicks = 8` 满时丢弃并推进）。
- `engine`：`PlaybackSession`（`playback.hpp`/`playback.cpp`）：`play`/`stop`/`locateFrame`/`setMetronomeEnabled`/`renderCallback`/`render`（请求标志与块边界处理、`RenderProgram`（`snapshot`→`click`→`renderer`）、流式分段 `min(剩余, blockSize, totalFrames − 当前位置)`、`finished` 语义、节拍器 `click.reset`/`mix` 接线）；循环与播放中快照切换见下一条。
- `engine`：`PlaybackSession` 循环区间与播放中快照切换（`playback.hpp`/`playback.cpp`）：`setLoop`（`endTick` 夹到 `kMaxTick`、校验失败保留原循环、写序 tick→enable 且 `release`）/`clearLoop`/`loopEnabled`/`loopStartTick`/`loopEndTick`；`render` 第 1/2/4/7/8 步循环分支（区间外跳起点、到达 `endFrame` 回绕且优先于结束、一次回调可多次回绕、播放结束后按循环有效与否从 `startFrame` 或 0 重播）；`updateSnapshot`（控制线程 `RenderProgram` 准备、`pending_` `exchange` 合并、失败保留原状）；`collectRetired`（取走并释放退休链）；测试钩子 `detail::liveRenderProgramCount()`。
- `cli`：新增 `play <project.json> [--seconds N]`：经默认音频设备实时播放（`loadProject` → `buildRenderSnapshot` → `createDefaultAudioDevice` → `PlaybackSession` → `device->start` → `session.play`），stdout 输出 `device:`（采样率/声道/缓冲帧）与 `playback:`（总帧数/时长）两行摘要，`--seconds` 限时、Ctrl+C 停止；退出路径统一 `session.stop()` → `device->stop()` → 销毁；参数错误退出码 2、运行失败退出码 1。

## v0.3.0 - 2026-12-25

### Added

- `engine`：新建 `daw_engine` 模块与渲染快照（`render_snapshot.hpp`/`render_snapshot.cpp`）：`RenderSnapshot`、`RenderTrack`、`RenderAutomationLane`、`RenderEvent`、`RenderEventKind` 与 `buildRenderSnapshot(Project)`（速度/拍号归一化、`audible`、`instrument` 解析、`gain`/`pan` 校验、automation 过滤、Clip 窗口裁剪、`noteInstance` 编号、事件排序）。
- `engine`：内置预设表（`synth_preset.hpp`/`synth_preset.cpp`）：`Waveform` 枚举、`SynthPreset` 与 `findBuiltinPreset`（仅 `builtin.synth`/`default`）。
- `engine`：`Renderer` 调度与离线渲染（`renderer.hpp`/`renderer.cpp`）：`RenderConfig`、`Renderer`（`prepare`、`renderBlock`、`totalFrames()`、`ignoredNoteOns()`）、`OfflineRenderResult` 与 `renderOffline`；`TempoMap::framesForTick` 换算、`Voice` 池 64、正弦 + ADSR + 一阶低通、两级固定求和顺序、块大小无关与确定性。
- `io`：`WavWriter`（`wav_writer.hpp`/`wav_writer.cpp`）：`WavFormat`、`serialize`/`save` 写 16-bit 立体声 PCM WAV（44 字节 RIFF 头、小端、格式/溢出校验、浮点转 int16 夹取与 `llround`）；不依赖 `engine`。
- `cli`：新增 `render <project.json> <out.wav>`：`buildRenderSnapshot` → `renderOffline` → `WavWriter::save`，stdout 输出 `rendered: sampleRate=... channels=... frames=... duration=...s` 摘要行。
- `engine`：`Renderer` 混音与 automation（`renderer.cpp`）：静态 `gain`/`pan`（balance law）与 `audible` 归零，`gain`/`pan` automation 按 sample 线性插值覆盖静态值（首点前/末点后保持、同 frame 保留最后一条、`gain` clamp ≥0 无上限、`pan` clamp [-1,1]），混音结果不限幅。
- 独立黑盒验收套件 `tests/acceptance/acceptance_test.cpp` 更新到 v0.3.0（CLI `render` 与 WAV：示例工程、确定性、多段 tempo、v1 迁移、Clip 窗口、混音、automation、错误处理、60 秒 8 轨 1000 音符性能），检查数 2288、0 失败；编译命令带 `-static`。

## v0.2.0 - 2026-12-24

### Added

- 独立黑盒验收套件 `tests/acceptance/acceptance_test.cpp` 更新到 v0.2.0（JSON v2、v1→v2 迁移、命令 JSON 与 CLI `edit`/`show`/`notes`/`controls`、`鸟之诗.mid` 往返），检查数 2077；编译命令带 `-static`。
- `core`：`TempoMap`（由 `Project.tempoMap` 构造）提供 `secondsForTick`、`tickForSeconds`、`framesForTick`、`framesPerTick` 换算，分段常量 tempo，越界钳位/外推，`Frame` 类型别名。
- `core`：`Editor`（持有权威 `Project`、`version`、undo/redo 栈）提供事务化 `executeBatch(commands, baseVersion)`、快照式 undo/redo（栈上限默认 100）、`CommandResult` 与 `CommandError`；`nextId` 不随 undo/redo 回退。
- `core`：命令集 A（`commands.hpp`/`commands.cpp`）：轨道 `add_track`/`remove_track`/`set_track_name`/`set_track_channel`、音符 `add_notes`/`remove_notes`/`move_notes`/`set_note_velocity`/`set_note_duration`、控制事件 `add_control_events`/`remove_control_events`/`set_control_event`、时间线 `set_tempo`/`remove_tempo`、`set_time_signature`/`remove_time_signature`、`set_key_signature`/`remove_key_signature`。
- `core`：命令集 B（`commands.hpp`/`commands.cpp`）：Clip `add_clip`/`remove_clip`/`move_clip`/`resize_clip`、混音 `set_track_gain`/`set_track_pan`/`set_track_mute`/`set_track_solo`、instrument `set_track_instrument`、automation `add_automation_points`/`set_automation_point`/`remove_automation_points`/`remove_automation_lane`。
- `core`：只读查询 API（`query.hpp`）：Project 概要、Track/Clip/Note/ControlEvent/AutomationLane 查找与列表、时间线视图；未知 ID 返回 `std::nullopt`/空。
- `io`：命令 JSON（schema 1，`command_json.hpp`）解析全部 31 个 op 为 `EditCommand`；查询结果 JSON 序列化（`query_json.hpp`）。
- `cli`：新增 `edit <project.json> <commands.json> <output.json>`、`show <project.json>`、`notes <project.json> <clipId>`、`controls <project.json> <clipId>`；所有读取工程 JSON 的命令（`json2midi`、`edit`、`show`、`notes`、`controls`）加载 v1 文件时 stderr 输出迁移提示。

### Changed

- `Project` 升级为 v2 模型：Clip（事件相对 tick）、稳定 ID（`t`/`c`/`n`/`e`/`a` 前缀 + 全局 `nextId`）、轨道混音字段（gain/pan/mute/solo/route）、`instrument`、automation lane。
- `daw.project` 格式升级为 version 2，字段顺序固定；读取 version 1 时自动迁移为 v2（并标记 `migratedFromV1`），只写 v2。
- v2 加载严格校验（ID 格式与全局序号唯一、数值范围、排序、tick 上限、时间线约束），乱序数组按错误拒绝而不再自动排序。
- MIDI 导入器每轨生成单个 Clip（`startTick` 取该轨最早事件，事件相对 tick）；`midi2json`/`json2midi` 输出 v2 JSON，`json2midi` 读取 v1 文件时向 stderr 输出迁移提示。

## v0.1.0 - 2026-12-21

### Added

- SMF 解析：format 0/1、PPQ、VLQ delta time、running status、7 种通道事件、meta 事件、SysEx 跳过计数、告警与错误处理。
- MIDI → Project 转换：tick 换算到工程 PPQ 960、按通道和音高 FIFO 配对音符、5 种控制事件映射、跨轨时间线合并、默认 tempo/拍号、规范排序、`ImportReport`。
- Project → SMF 导出：format 1、时间线 meta 写入首轨、音符成对、同 tick 事件优先级、`ExportReport`。
- `daw.project` v1 JSON 读写：固定文本格式、严格字段校验、原子写文件。
- CLI：`daw_cli midi2json <in.mid> <out.json>` 与 `daw_cli json2midi <in.json> <out.mid>`；Windows 下 UTF-8 参数路径支持。
- 测试：53 个规格测试（core / SMF 解析 / 导入 / JSON / 导出 / CLI / 往返）；独立黑盒验收套件 295 项检查。
- 文档：`docs/requirements.md`、`docs/data-models.md`、`docs/backlog.md`、`README.md`、`CLAUDE.md` 当前状态。

### Known limitations

- SMF format 2、SMPTE division 不支持，按需求明确报错。
- SysEx 与歌词/版权/标记等文本元事件丢弃，仅在报告中计数并告警。
- 往返只保证语义一致，不保证源文件字节一致。
- 工程模型不含 Clip、对象 ID、`nextId`、渲染/混音字段。
