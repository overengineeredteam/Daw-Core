# ADR-0011：Android 音频后端（v0.10.0）的关键决策

- 状态：已确认（2027-01-01 冻结）
- 背景：`docs/roadmap.md` 第 4 节阶段 8「Android 音频后端」列出：Oboe/AAudio 后端、后台播放、生命周期适配；自动保存与崩溃恢复；CI 加 Android NDK 交叉编译。§6 把阶段 7 推迟的发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象列为 v0.10.0 候选。§1 明确 Android 应用壳、UI、Gradle/Kotlin、权限、生命周期不属于本仓库。开发机上已装 NDK 28.2.13676358，但没有 Android 模拟器，也没有真机。本 ADR 确定 v0.10.0 的范围收窄、AAudio 后端形态、自动保存模型、生命周期约定与 NDK 交叉编译方式。需求见 `docs/requirements.md` v0.10.0 节，数据模型见 `docs/data-models.md` 第 18 节。

## 决策 1：v0.10.0 只做阶段 8 的库级部分；总线/分组/延迟补偿/插件宿主抽象另立后续

- v0.10.0 做（对应 `docs/requirements.md` v0.10.0 FR-1..FR-5，`docs/data-models.md` 18.1–18.7）：
  - `platform` 的 Android AAudio 后端（数据/错误回调、`running()` 语义、设备可重建、可注入函数表的假实现单测）；
  - `io` 的自动保存槽 `AutoSave`（写/读/存在/删除，代际号 + 时间戳 + 完整工程文本，17.1 原子写）与 `ProjectJson::toBytes`/`fromBytes` 字节入口；
  - CLI `autosave save` / `autosave recover`（黑盒验收入口）；
  - 库级生命周期约定（写入 18.5，壳的调用契约）；
  - `android-arm64` NDK 交叉编译 preset。
- 不做：发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象（阶段 7 推迟项，仍是后续候选）；阶段 6 推迟的流式磁盘读取、时间拉伸/变调；撤销历史持久化；Android 壳、JNI、SAF URI 处理。
- 退出标准范围界定：阶段 8 原退出标准「真机播放；NDK 交叉编译通过；切后台/回前台状态正确；恢复后工程可继续编辑」中，本仓库与开发机能验证的是「NDK 交叉编译通过」「恢复后工程可继续编辑」「假 AAudio 函数表上的错误回调/重建/停止」；「真机播放」「切后台/回前台状态正确」需要 Android 壳与设备/模拟器，本机均无，**留待未来的 Android 壳验收**（在 `docs/requirements.md` v0.10.0 退出标准说明里明示，不悄悄降低标准）。
- 理由：阶段 8 本身跨 `platform`/`io`/`cli`/构建系统四块（新后端 + 新文件格式 + 新 CLI + 新 preset）；同时混入混音图重构（总线/分组/延迟补偿）会让验收对象不清。Android 库级部分可以只用开发机构建与假 AAudio 单测端到端验证，与壳解耦。
- 被否方案：把阶段 7 推迟项并进 v0.10.0（范围过大，且与 Android 目标无关）；等有真机和 Android 壳再做阶段 8（那么库级 AAudio 后端永远无法进入主干；用函数表假实现可以在无设备条件下先完成库部分）；把 Android 壳放进本仓库（违反 `docs/roadmap.md` §1 的仓库边界）。

## 决策 2：音频后端选 NDK 自带 AAudio（API 26+），不引入 Oboe；AAudio C API 以可注入函数表暴露

- 用 `<aaudio/AAudio.h>`（NDK 自带、API 26 起可用）：`AaudioApi` 结构体把 AAudio C 函数指针与常量放进 `platform/include/daw/platform/aaudio_device.hpp`（不含 NDK 头，任何平台可编译）；`platform/src/aaudio_device.cpp` 的 `AaudioDevice` 只用函数表（所有平台编译，可单测）；`platform/src/audio_device_aaudio.cpp` 只在 `ANDROID` 编译，包含 `<aaudio/AAudio.h>`、用 `static_assert` 核对常量数值、包装真实函数表并实现 `createDefaultAudioDevice()`。
- 理由：Oboe 是新第三方依赖（Apache-2.0，需 vendored 或 FetchContent），按红线 10 需负责人批准；AAudio 是 NDK 自带的 C API（API 26 起可用，满足本仓库对 Android 音频后端的最低要求），零依赖。把函数表抽出来使 `AaudioDevice` 的逻辑（格式校验、回调分块、错误回调、`stop()` 等待、重建）可以在 Windows/Linux 上用假 AAudio 实现测试，弥补本机无 Android 设备的空缺。
- 被否方案：Oboe（新依赖，批准成本与 vendor 维护成本；其 `onErrorAfterClose` 的自动重建也可以用 AAudio 错误回调 + 壳/调用方 `stop()` 再重建等价实现）；在 `platform` 里直接调用 AAudio 符号且只在 Android 编译（则 90% 逻辑无法在开发机上单测，也没有 Linux CI 覆盖）；用 `AudioTrack`（Java API，需 JNI，违反 `platform` 只依赖标准库与 OS API 的边界）。

## 决策 3：AAudio 数据回调按 `bufferFrames_` 分块调用宿主回调；错误回调只置 `running()` 为 false

- AAudio 数据回调的 `numFrames` 由 AAudio 决定，可能大于启动时查询的 `bufferFrames_`；10.2 冻结契约是「宿主回调每次 `frames` 满足 `1 <= frames <= info().bufferFrames`」。`AaudioDevice` 在数据回调内把 `numFrames` 按 `bufferFrames_` 分块循环调用宿主回调（直接传 `audioData + offset`），保持 10.2 契约不变，`PlaybackSession::render` 无需改动。
- 错误回调内只 `error_.store(error)`、`running_.store(false)`；不调用 `AAudioStream_requestStop`/`AAudioStream_close`/`AAudioStream_waitForStateChange`（AAudio 文档禁止在错误回调里调用这些）。`stop()` 在控制线程执行：禁用回调 → `requestStop` → 轮询状态到 `STOPPED`/`CLOSED` → 等在飞回调计数归零（无上界）→ `streamClose`；幂等、`noexcept`。AAudio 只对 MMAP 流保证 `streamClose` 返回后不再回调，legacy 流不保证，因此在飞计数是必需的退出屏障，不能加超时。
- 理由：AAudio 文档明确规定错误回调里只能调用 `get*` 与 `convertResultToText`，停止/关闭要由另一个线程完成（即控制线程的 `stop()`）；分块保证 `AaudioDevice` 对上层满足与 WASAPI 完全相同的回调帧数契约，上层零改动。
- 被否方案：在数据回调里把 `numFrames` 一次性交给宿主回调（违反 10.2 的 `frames <= bufferFrames` 冻结契约，`PlaybackSession::render` 的补零/分段逻辑以 `blockSize` 为界，无法处理超长 `frames`）；把 `bufferFrames_` 设为 AAudio 的 `getFramesPerDataCallback`（AAudio 可能返回 `AAUDIO_UNSPECIFIED` 或与 `getBufferSizeInFrames` 不一致）；在错误回调里直接 `requestStop`（未定义行为/被 AAudio 禁止）。

## 决策 4：不在 CI 增加 Android NDK job；用开发机 `android-arm64` preset 验证交叉编译

- `CMakePresets.json` 增加 `android-arm64` configure/build preset（`CMAKE_TOOLCHAIN_FILE` 取 `$env{ANDROID_HOME}/ndk/28.2.13676358/build/cmake/android.toolchain.cmake`、`ANDROID_ABI=arm64-v8a`、`ANDROID_PLATFORM=android-26`、`ANDROID_STL=c++_static`），顶层 `CMakeLists.txt` 在 `ANDROID` 时跳过 `cli/` 与 `tests/`；`platform/CMakeLists.txt` 加 `ANDROID` 分支。
- `.github/workflows/ci.yml` 保持不变（只跑 `ubuntu-latest` 的 `dev` preset）。理由是修改 CI 配置按红线需要负责人批准；本版本用户批准的范围是「只做阶段 8」，CI 改动另行立项。NDK 交叉编译结果记入 PR 验证（开发机 `cmake --preset android-arm64 && cmake --build --preset android-arm64`）。
- 被否方案：在 ubuntu-latest 上安装 NDK 并加 job（增大 CI 时长、需改 CI 配置、下载 NDK 体积大）；把 `cmake --preset android-arm64` 放进 `dev` 默认构建（开发机必须装 NDK）。

## 决策 5：自动保存是独立槽文件（代际号 + 时间戳 + 完整 `daw.project` 文本），写用 17.1 原子规则，读只接受完整有效工程

- 槽文件格式见 18.3：`{"format": "daw.autosave", "version": 1, "generation": <n>, "savedAtEpochSeconds": <t>, "project": "<ProjectJson::serialize 文本>"}`；`AutoSave::write` 先序列化校验工程（非法工程抛 `ProjectJsonError`，不碰槽），旧槽有效时 `generation = 旧 + 1`，否则 1；写用 17.1 的独占临时文件 + `rename` 规则（`AutoSave` 自行实现，不抽公共 helper）。`AutoSave::read` 只接受完整解析成功的槽与工程（`ProjectJson::read` 全部校验通过），任何缺失/类型错/版本错/工程非法都报 `AutoSaveError("AutoSave: ...")`，不返回半成品。
- 不持久化 undo/redo 历史（roadmap §2.1 已定，undo 历史只在内存）；不把自动保存写进 `Project` 或 `daw.project`；`AutoSave::kVersion` 与 `daw.project` 版本独立。
- 理由：槽是「可能随时被杀」场景下唯一需要跨进程恢复的状态——一份完整工程；代际号让壳与测试能判断槽是否被更新（「恢复后继续编辑」测试：上次恢复的是 generation N，新写入是 N+1）；把工程文本嵌在 JSON 字符串里而不是另存文件，使槽是单个可原子替换的文件，避免两个文件不同步。
- 被否方案：把自动保存做成目录（投影文件 + 元数据文件）——两个文件无法一次原子替换；直接保存 `daw.project` 到另一个路径——无法区分自动保存与用户主动保存、无法记代际；与原工程同文件——覆盖用户数据，不可接受。

## 决策 6：`ProjectJson::toBytes`/`fromBytes` 字节入口；`daw.project` 不变

- `ProjectJson` 增加 `toBytes(project) -> std::vector<std::uint8_t>`（与 `serialize` 文本逐字节相同）与 `fromBytes(span<const uint8_t>) -> Project`（与 `read` 同一实现同一错误）。`save`/`loadFile`/`load`/`read`/`serialize`/`deserialize` 不变；`daw.project` 仍 v5。
- 理由：roadmap §2.1 要求「保存接口不假设只能用本地文件路径（预留流/字节串入口），供 Android 存储访问框架（SAF）使用」；SAF 给壳的是 URI 与字节流，壳只需把字节交给 `fromBytes`/取 `toBytes` 的字节去写，不再需要 `std::filesystem::path`。不改 JSON 文本，因此不影响任何既有输出与测试。
- 被否方案：给 `ProjectJson` 增加 `std::istream`/`std::ostream` 重载（引入更多 IO 形态，`fromBytes`/`toBytes` 已覆盖字节流场景）；在 `io` 引入 URI 解析（壳的职责，不在本仓库）。

## 决策 7：生命周期约定为壳的调用契约（库不自动暂停/恢复/重建）

- 18.5 写明：设备断连/错误回调后库只置 `running()` 为 false，壳在控制线程按 10.6 的对象生命周期约束停止：`device->stop()`（等待回调退出）必须返回后才能销毁会话与设备（`session->stop()` 可选，在其前后皆可），再重建；焦点丢失/打断时壳主动按同一顺序停止并记录 `positionFrames()`，恢复时 `locateFrame` 重建；前后台切换壳负责（前台服务、`PARTIAL_WAKE_LOCK` 或暂停）；每次 `Editor::version()` 变化后壳调用 `AutoSave::write`，启动时 `AutoSave::read` 恢复并 `remove` 槽。
- 理由：本仓库没有 Android 生命周期 API 与壳；`platform` 只依赖标准库与 OS API（红线 9），不能引入 Android 回调或 `jobject`。约定文本 + 可测试的库侧保证（幂等 `stop()`、错误回调后安全、设备可重建）是把壳与库解耦的最小契约。
- 被否方案：在 `platform` 提供 Android `AWindow`/`AAssetManager` 风格的接口（需要 Android 头文件，Windows/Linux CI 无法编译）；由库内部起线程监听焦点（无 Android API，且把生命周期决策藏进库，与「壳负责生命周期」的边界冲突）。

## 决策 8：CLI 增加 `autosave save` / `autosave recover`，不改命令 JSON 与查询 op

- `daw_cli autosave save <project.json> <slot>` 与 `daw_cli autosave recover <slot> <out.json>`（18.6），使自动保存与恢复能被独立黑盒验收套件以黑盒方式验证；`printUsage` 追加两行。不新增命令 JSON op、不新增查询 op、不改 `daw.project`。
- 理由：`AutoSave` 是 `io` 库 API，验收套件只驱动 `daw_cli`；没有 CLI 入口则自动保存/恢复只能靠单元测试，缺独立黑盒验证。CLI 只是调用 `loadProject`/`AutoSave`/`ProjectJson::save` 的薄封装，不引入新语义。
- 被否方案：把自动保存做进 `session` 行协议（违反 `session` 的 v0.5 冻结协议；且 `session` 是交互式会话，不适合作为恢复入口）；在 `edit` 中隐式自动保存（改变既有命令语义）。

## 影响

- 文档：`docs/requirements.md` 增加 v0.10.0 节（FR-1..FR-5、NFR、退出标准说明、约束）；`docs/data-models.md` 增加第 18 节（18.0–18.8）；本 ADR；`docs/backlog.md` 增加 v0.10.0 表（A-1..A-5）；`docs/roadmap.md` 当前状态；`CLAUDE.md` 当前状态与 NDK 命令；`README.md` 当前版本与 ADR-0011 链接。
- 既有断言更新清单：无（已核查 `tests/cli_test.cpp` 与验收套件没有对 `printUsage` 全文的断言）；其余既有断言不改。
- 环境：`CLAUDE.md` 记录 `ANDROID_HOME`（本机 `D:\dev\android-sdk`）与 `android-arm64` preset 命令；CI 不变。
