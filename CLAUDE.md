# Daw-Core 开发约束

本文件是项目的长期约束；与 `docs/` 下文档冲突时，先改文档、再改实践。

## 开发流程

项目按开发步骤推进，每个步骤结束需要项目负责人确认后才能进入下一步（路线图中的“阶段 0–8”是另一套编号，指功能里程碑，见 `docs/roadmap.md` 第 4 节）：

1. 步骤 0 立项：仓库、规则、目录骨架、构建与 CI —— 产物：本文件、README、CMake 骨架、CI workflow
2. 步骤 1 需求：需求文档、backlog（带优先级与验收标准） —— 产物：`docs/requirements.md`、issue 列表
3. 步骤 2 设计：架构、接口、数据模型、关键取舍 —— 产物：`docs/decisions/*`（架构决策记录）、`docs/data-models.md` 等设计文档
4. 步骤 3 迭代实现：每个 issue 走一个完整闭环（分支 → 测试 → 实现 → PR → 评审 → 合并）
5. 步骤 4 发布：版本 tag、CHANGELOG、release note
6. 步骤 5 复盘：更新文档与流程，进入下一轮

迭代实现中的单个 issue 流程：

1. 从 backlog 取一个有验收标准的 issue
2. 开分支 `feature/<slug>`（修复用 `fix/<slug>`）
3. 先写测试（红）→ 实现（绿）→ 重构
4. 本地跑构建与测试
5. 提交 PR，写明做了什么、怎么验证、影响哪些文档（PR 描述规则见“PR 描述与评审”）
6. 评审（`/code-review` 或独立评审子 agent 对照 checklist 自查，含注释卫生检查）
7. 更新 `CLAUDE.md` 当前状态与 `CHANGELOG.md`
8. 合并到 `main`，删除分支

Definition of Done：验收标准满足、测试覆盖、构建与测试全过、文档同步、工作区干净、CI 绿。

## PR 描述与评审

PR 描述的目的是给评审者和未来的读者一份**可追溯的事实说明**，不是过程记录。

- **谁来写**：由**全新的 independent 子 agent** 写（不能用 fork，不能继承主会话上下文）。
- **输入白名单**（只能看这些）：
  1. 关联 Issue 正文（范围、验收标准）
  2. `git log origin/main..HEAD` 与 `git diff origin/main...HEAD`
  3. 构建与测试的真实输出（`ctest` 结果、CI 状态）
  4. `.github/pull_request_template.md`
- **禁止输入**：主 agent 的会话记录、过程笔记、任何“请强调/可以提一下”式的提示。
- **主 agent 只给指令，不给摘要**：指令只说明“按模板为分支 X 写 PR 描述，关联 Issue #N”，不得附加自己做的改动摘要或问题经过。
- **内容规则**：
  - 每个字段的内容必须能追溯到 diff、Issue 或测试输出之一；
  - 禁止过程叙述词（“经过排查”“曾经尝试”“反复修改”“花了很久”等）；
  - 不写 Issue 范围之外的需求或设计理由；
  - “怎么验证”写实际命令与数字（如 `53/53`），不写“测试通过”；
  - 超出 Issue 范围的改动要么删掉，要么在“评审备注”里明确说明原因。
- **评审**：独立评审子 agent 核对 PR 描述与 diff 的一致性（描述里说的改动在 diff 里存在、diff 里的改动描述提到了、叙述无过程噪声），检查注释卫生，并做**脱离对话可读**检查：把一个从未看过对话的人放到仓库前，只靠仓库内文件能否读懂本次文档与描述。

## 子 agent 使用

- 派出的子 agent 在后台运行，**完成时系统会自动发通知并唤醒主会话**。等待子 agent 结果时不要用 `sleep` 轮询、不要反复查状态；结束当前回复、等自动通知即可。
- 只有确实需要给运行中的子 agent 补充指令时才用 `SendMessage` 联系它。
- 收到完成通知后再继续；不要把“还在运行”当成完成，也不要预判它的结果。

## 文档可读性

文档是给没有当前对话上下文的人（未来的维护者、其他 agent、协作者）看的。

- 每个指代都必须能在文档内部或仓库内找到落点；找不到就展开成具体内容。
- 禁止只对会话参与者有意义的指代词：`旧项目`、`之前`、`之前讨论的`、`我们`、`沿用 X 的做法`、`按 v1 规则`（除非同时写出该规则本身）、无出处的 `调研结论`。
- 引用另一节或另一文件时，写清引用的是哪一条（例如“`docs/data-models.md` 8.2 节规定的 clips 排序：按 `startTick` 升序，同 `startTick` 按 `id` 字典序”），而不是只写“按 8.2”。
- 自检：把文档交给一个从未看过对话的人，他能否只靠仓库内文件读懂？不能就是没写清。

## 注释规则

注释只用来解释 **why**。删掉这条注释，未来的读者会不会踩坑？不会就删。

允许：
- 不变量、容易踩的坑（如“数值顺序是排序语义，不要调整”）；
- 外部约束的来源（规格条款、MIDI 规范、平台限制），引用文档位置；
- 非常规做法的原因（如静态链接运行时库的原因）。

禁止：
- 复述代码做什么（`// 遍历所有音符`、`// 返回结果`）；
- 过程记录（`// 尝试用 X 但失败`、`// 改成 Y 以后测试通过`）；
- 没有 issue 编号的 TODO / FIXME；
- 对话或工具残留（`// as requested`、`// per instructions`）；
- 文件头、函数头的模板化说明。

## 架构红线（MUST）

1. **唯一权威状态**：`Project`（权威文档模型，定义在 `core/include/daw/core/document.hpp`）是音乐数据的唯一权威来源。所有修改必须经过 `Editor` 的命令接口；禁止绕过命令直接改文档对象。
2. **引擎只读**：`Engine` 只读取不可变的 `RenderSnapshot`，绝不写 `Project`。
3. **实时线程纪律**：render 路径禁止内存分配、加锁、文件 I/O、异常、阻塞式日志和等待；使用固定容量结构。
4. **时间单位**：文档内所有位置用整数 tick（PPQ 默认 960）。秒、样本只出现在 engine 的调度边界和 `core` 的 `TempoMap` 换算工具中；文档字段和命令参数只用 tick，不得混用。
5. **平台无关 core**：`core/` 不依赖 JUCE、Android、操作系统 API、UI 框架。
6. **I/O 在边界**：文件解析与写出只允许出现在 `io/`；engine 不碰文件系统。
7. **统一入口**：UI、脚本、agent 都必须走同一套命令/查询接口；禁止通过模拟鼠标、键盘或直接改文档来操作。
8. **线程边界**：控制线程、音频线程、工作线程之间不共享可变对象；跨线程只通过快照、原子量、环形缓冲或只读消息。
9. **依赖方向**：`engine`/`io` → `core`；`cli` → core/engine/io/platform；`platform` 只依赖标准库和 OS API，不依赖 core/engine/io；不得反向依赖。
10. **新依赖**：引入任何新依赖必须先说明用途、许可证和替代方案，得到确认后再加入。

## 目录约定

- 公开头文件放在 `<module>/include/daw/<module>/`；实现放在 `<module>/src/`。
- 模块目录：`core/`（文档模型、编辑命令、查询、时间换算）、`engine/`（快照、渲染、播放会话）、`io/`（SMF、JSON、WAV）、`platform/`（音频设备抽象与平台后端；v0.4.0 起有代码）、`cli/`（命令行）、`tests/`、`testdata/`、`third_party/`、`docs/`。
- 新增模块目录前必须先更新本文件与 `docs/roadmap.md`（范围与路线）；`ui/`、`gateway/` 等未来模块暂不创建。
- `.gitkeep` 只用于保留空目录；目录出现真实文件后删除对应 `.gitkeep`。
- 测试文件按被测模块镜像放置，例如 `tests/core/document_test.cpp`。
- 文档中文；代码标识符英文；代码注释解释 why，不写无信息量的注释。

## 命名与代码风格

- C++20；命名空间 `daw::core`、`daw::engine`、`daw::io`。
- 类型 `UpperCamelCase`；函数 `lowerCamelCase`；成员变量尾部下划线；文件名 `snake_case`。
- 避免 GCC 专有扩展，保证以后 Clang/NDK 能编译。
- 代码优先直白、可测试；不使用炫技模板；不提前优化。
- 依赖最小化；当前第三方依赖只有 `nlohmann/json`（3.11.2，MIT，库代码中仅 `daw_io` 私有使用）；测试使用项目内置驱动 `tests/test_framework.hpp`。新增任何依赖先走“新依赖”确认。

## 构建与验证

- 配置：`cmake --preset dev`
- 构建：`cmake --build --preset dev`
- 测试：`ctest --preset dev`
- 当前环境：CMake 4.4.4、Ninja 1.13.2、GCC 16.2（MinGW-w64 UCRT）。可执行文件静态链接 libstdc++/libgcc，避免 PATH 中其他 MinGW runtime 冲突。
- Android NDK 交叉编译（v0.10.0 起）：NDK 位于 `D:/dev/android-sdk/ndk/28.2.13676358`；preset `android-arm64` 通过环境变量 `ANDROID_HOME` 定位工具链（本机 `ANDROID_HOME=D:\dev\android-sdk`，`CMakePresets.json` 写 `$env{ANDROID_HOME}/ndk/28.2.13676358/build/cmake/android.toolchain.cmake`）：`cmake --preset android-arm64 && cmake --build --preset android-arm64`；交叉编译 `core`、`io`、`engine`、`platform` 四个静态库（不构建 `cli` 与测试），ABI `arm64-v8a`、API 26。
- 规则：没有通过构建与测试的修改不算完成；不得通过注释错误或绕过测试让构建变绿。

## 变更规则

- 架构或边界变化：先改 `docs/roadmap.md` 或 `docs/decisions/*` 中的对应文档，并同步本文件，再改代码。
- 命令/查询接口变化：先改 `docs/requirements.md` 对应 FR 与 `docs/data-models.md` 的字段/校验规则，再改实现。
- 大改动先给方案，确认后再动手。
- 模块实施顺序由项目负责人决定；不得自行按某个顺序批量生成模块。
- 删除文件/目录、改写 git 历史、推送远端、修改密钥/CI 等操作，先询问。
- 提交信息写清动机，一个提交只做一件事；主干 `main` 只通过 PR 合入。
- PR 标题和描述用中文写；commit message 保持英文。

## 版本

- 语义化版本（`MAJOR.MINOR.PATCH`）。`v0.1.0` 已于 2026-12-21 发布，`v0.2.0` 已于 2026-12-24 发布，`v0.3.0` 已于 2026-12-25 发布，`v0.4.0` 已于 2026-12-25 发布，`v0.5.0` 已于 2026-12-26 发布，`v0.6.0` 已于 2026-12-27 发布，`v0.7.0` 已于 2026-12-27 发布，`v0.8.0` 已于 2026-12-28 发布，`v0.9.0` 已于 2026-12-29 发布，`v0.9.1` 已于 2026-12-30 发布，`v0.9.2` 已于 2026-12-31 发布，`v0.10.0` 已于 2027-01-01 发布；下一阶段：发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象与流式磁盘读取、时间拉伸/变调等待后续立项（Android 壳、真机播放与前后台切换由未来的 Android 壳验收）。- 每次发布打 tag 并更新 `CHANGELOG.md`。- 发布 PR 前做一次全仓库一致性扫描（纯文档检查，写进发布 PR 的验证）：  - `grep -rnE "待实现|进行中" README.md CLAUDE.md docs/` 除本条自身外应无命中；  - README「当前版本」按 semver 倒序且每条写明「已发布」与日期，日期与 `CHANGELOG.md` 标题及同名 git tag 日期一致；
  - `CHANGELOG.md` 顶部只保留一个最新版本标题（无 `Unreleased`），条目里不引用内部 backlog 编号（如 P-5）；
  - `docs/roadmap.md` 顶部状态行的更新说明与第 6 节当前状态一致；
  - 每个已发布版本存在同名 git tag（本地与远端）。

## 当前状态

- 2026-12-21：v0.1.0 MIDI ↔ JSON 双向转换完成。
  - `daw_core`：Project / Track / Note / ControlEvent / 时间线模型与规范排序
  - `daw_io`：SMF 解析、MIDI → Project 导入（含 ImportReport）、Project → SMF 导出（含 ExportReport）、project.json 读写
  - `daw_cli`：`midi2json`、`json2midi`
  - `daw_tests`：53 个测试覆盖 core / smf reader / importer / json / exporter / cli / 往返
- 2026-12-22：整体范围与路线已确定，见 `docs/roadmap.md`。`daw-core` 仅负责 C++ 核心库（不含 Android 壳、UI、语音前端）；下一版本 v0.2.0 为“模型地基”。
- 2026-12-22：v0.2.0 模型地基设计文档（`docs/decisions/0001-model-v2-decisions.md`、`docs/data-models.md` 第 8 节、`docs/requirements.md` v0.2.0 节、`docs/backlog.md`）已合并进 `main`，尚未实现。
- 2026-12-23：v0.2.0 模型地基设计文档与路线图冻结为已确认状态。
- 2026-12-23：v0.2.0 地基（#9）实现：`Project` v2 模型（Clip、稳定 ID、混音字段、instrument、automation、`nextId`）、校验、`daw.project` v2 读写与 v1→v2 迁移、io/cli 适配；测试 91 个。
- 2026-12-23：v0.2.0 的 TempoMap 换算（#10）实现：`core` 新增 `TempoMap`（tick↔秒↔帧）与 `Frame` 别名；测试 100 个。
- 2026-12-23：v0.2.0 的 Editor（#11）实现：`core` 新增 `Editor`（事务、快照 undo/redo、`baseVersion` 校验、`CommandResult`/`CommandError`）；测试 111 个。
- 2026-12-23：v0.2.0 的命令集 A（#12）实现：`commands.hpp`/`commands.cpp` 的轨道、音符、控制事件、时间线共 18 个命令；测试 135 个。
- 2026-12-24：v0.2.0 的命令集 B（#13）实现：Clip、混音、instrument、automation 共 13 个命令；测试 150 个。
- 2026-12-24：v0.2.0 的查询接口、命令 JSON 与 CLI（#14）实现：`core/query.hpp`、`io/command_json.hpp`、`io/query_json.hpp`、CLI `edit`/`show`/`notes`/`controls`；测试 189 个。
- 2026-12-24：v0.2.0 的独立黑盒验收套件（#15）更新到 v2：`tests/acceptance/acceptance_test.cpp` 检查数 2077、0 失败，独立编译（`g++ -std=c++20 -static -I third_party tests/acceptance/acceptance_test.cpp -o build/acceptance_test.exe`）。
- 2026-12-24：v0.3.0 离线引擎设计文档冻结为已确认状态：`docs/requirements.md` v0.3.0 节（FR-1..FR-6、NFR-1..NFR-6）、`docs/data-models.md` 第 9 节（`RenderSnapshot`、`Renderer` 准备后模型、`OfflineRenderResult`、`WavFormat`）、`docs/decisions/0002-offline-engine-decisions.md`、`docs/backlog.md` E-1..E-5；`engine` 模块与 `io::WavWriter` 的边界决定已确认。
- 2026-12-24：v0.3.0 的 `engine` 模块与渲染快照（#26）实现：`daw_engine` 静态库、`synth_preset.hpp/.cpp`（`Waveform`、`SynthPreset`、`findBuiltinPreset`）、`render_snapshot.hpp/.cpp`（`RenderSnapshot`/`RenderTrack`/`RenderAutomationLane`/`RenderEvent`/`RenderEventKind`、`buildRenderSnapshot`）；测试 217 个。
- 2026-12-24：v0.3.0 的 `Renderer` 调度与离线渲染（#27）实现：`renderer.hpp/.cpp` 的 `RenderConfig`、`Renderer`（`prepare`、`renderBlock`、`totalFrames()`、`ignoredNoteOns()`）、`OfflineRenderResult`、`renderOffline`（`TempoMap::framesForTick`、稳定排序、Voice 池 64、包络/低通、固定两级求和、块大小无关）；测试 236 个。
- 2026-12-25：v0.3.0 的 `io::WavWriter` 与 CLI `render`（#29）实现：`wav_writer.hpp/.cpp`（`WavFormat`、`serialize`/`save`、格式/溢出校验、16-bit PCM）、`cli` 的 `render <project.json> <out.wav>`（摘要行）；测试 250 个。
- 2026-12-25：v0.3.0 的混音与 automation 渲染（#28）实现：`Renderer` 静态 `gain`/`pan`（balance law）、`audible` 归零、`gain`/`pan` automation 逐 sample 线性插值覆盖静态值（`AutomationCurve` 闭式求值、同 frame 去重、clamp、不限幅）；测试 261 个。
- 2026-12-25：v0.3.0 的独立黑盒验收套件（#30）更新到 v0.3.0：`tests/acceptance/acceptance_test.cpp` 检查数 2288、0 失败，覆盖 `render` 示例、确定性、多段 tempo、v1 迁移、Clip 窗口、混音、automation、错误处理与性能（60 秒 8 轨 1000 音符实测约 1.0–1.2 s，< 5 s 预算）。
- v0.2.0 全部 Issue（#9–#15）完成；v0.3.0 离线引擎 Issue（#26–#30）全部完成；v0.4.0 实时播放 Issue（#38–#43）全部完成；v0.5.0 命令/查询入口完善 Issue（#53–#56）全部完成；v0.6.0 MIDI 语义补全 Issue（#63–#66）全部完成；v0.7.0 编辑增强 Issue（#74–#79）全部完成；v0.8.0 音频能力 Issue（#88–#94）全部完成；v0.9.0 效果与插件 Issue（#104–#108）全部完成；v0.9.1 审计修复 Issue（#117–#121）全部完成；v0.9.2 测试反馈修复 Issue（#145–#152）全部完成；尚未实现：流式磁盘读取、时间拉伸/变调、发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象、UI；Android AAudio 后端已实现（Android 壳、真机播放、Oboe 仍不在范围内）。
- 2026-12-25：v0.4.0 实时播放设计文档冻结为已确认状态：`docs/requirements.md` v0.4.0 节、`docs/data-models.md` 第 10 节、`docs/decisions/0003-realtime-playback-decisions.md`、`docs/backlog.md` P-1..P-6；`platform` 模块、`PlaybackSession`/`ClickTrack` 与 `Renderer` 实时扩展为阶段 2（v0.4.0）范围。
- 2026-12-25：v0.4.0 的 `platform` 模块与 `AudioDevice`（#39）实现：`daw_platform` 静态库、`audio_device.hpp`（`AudioDeviceInfo`、`AudioRenderCallback`、`AudioDevice`、`createDefaultAudioDevice`）、Windows WASAPI 共享模式事件驱动后端（`audio_device_wasapi.cpp`、`wasapi_format.hpp`）、非 Windows 抛错实现、`FakeDevice` 测试替身；测试 270 个。
- 2026-12-25：v0.4.0 的 `Renderer` 实时扩展（#38）实现：`prepare` 保存 `TempoMap` 成员；`locate(frame)`、`frameForTick(tick)`、`positionFrames()` 与 `AutomationCurve` 游标复位；测试 283 个。
- 2026-12-25：v0.4.0 的 `ClickTrack` 节拍器（#40）实现：`click_track.hpp/.cpp` 的拍点生成（`kProjectPpq`、拍号段、强/弱拍、`endTick` 截断）、强/弱 click 波形、`reset`/`mix`（绝对帧偏移、跨段、上限 8）；测试 296 个。
- 2026-12-25：v0.4.0 的 `PlaybackSession` 走带与流式渲染（#41）实现：`playback.hpp/.cpp` 的请求标志与块边界处理、`RenderProgram`（`snapshot`→`click`→`renderer`）、流式 `render`、`finished` 语义、节拍器接线；测试 310 个。
- 2026-12-25：v0.4.0 的 `PlaybackSession` 循环区间与快照切换（#42）实现：`setLoop`/`clearLoop`/`loopEnabled`/`loopStartTick`/`loopEndTick`、`render` 循环分支（区间外跳起点、回绕优先于结束、同块多次回绕、结束后按循环重播）、`updateSnapshot`（`pending_` exchange 合并、失败保留原状）、`collectRetired` 与 `detail::liveRenderProgramCount()` 测试钩子；测试 328 个。
- 2026-12-25：v0.4.0 的 CLI `play`（#43）实现：`cli` 的 `play <project.json> [--seconds N]`（默认音频设备实时播放、`device:`/`playback:` 两行摘要、`--seconds` 限时、Ctrl+C 停止、`session.stop()` → `device->stop()` → 销毁的固定退出顺序）、`daw_cli_lib` 链接 `daw_platform`；测试 330 个。
- 2026-12-26：v0.5.0 命令/查询入口完善设计文档冻结为已确认状态：`docs/requirements.md` v0.5.0 节、`docs/data-models.md` 第 11 节（`daw.query` 请求/结果模型、8 个查询 op、`QueryJson::run`、`session` 行协议）、`docs/decisions/0004-command-query-surface-decisions.md`、`docs/backlog.md` Q-1..Q-4；命令 JSON 保持 schema 1；gateway 只在 ADR 预留边界。
- 2026-12-26：v0.5.0 的 `io::QueryJson` 补齐与查询请求文件 `daw.query`（#53）实现：`query_json.hpp/.cpp` 的 `QueryJsonError`、`summary`/`tracks`/`automation`、`run`（8 个查询 op、错误前缀 `Query JSON: `、未知 ID 消息按 op 归属）；测试 341 个。
- 2026-12-26：v0.5.0 的 CLI `query` 与 `automation`（#54）实现：`query <project.json> <query.json>`（`QueryJson::run`；读文件失败 `error: cannot open file: <path>`）、`automation <project.json> <trackId>`（`QueryJson::automation`；未知 trackId `error: track '<id>' does not exist`）、`printUsage` 两行；测试 349 个。
- 2026-12-26：v0.5.0 的 CLI `session` 编辑/查询命令（#55）实现：`Editor::undoDepth()`/`redoDepth()`；`cli_app.hpp` 的 `runSession(Editor&, istream&, ostream&, ostream&, AudioDeviceFactory)` 入口与 `run` 的 `session` 装配；行协议（无提示符、空白/引号/空行、错误写 stderr 不中断）；`batch`/`undo`/`redo`/`status`/`show`/`notes`/`controls`/`automation`/`save`/`help`/`quit`/`exit`；11.5 脚本 oracle 12 行；`play`/`stop`/`loop`/`metronome` 本 issue 返回 unknown command（Q-4 接管）；测试 357 个（与 Q-2 合并后）。
- 2026-12-26：v0.5.0 的 CLI `session` 播放命令（#56）实现：`play`/`stop`/`loop`/`metronome`（`active` 会话层标记、`already playing` 条件、finished 后重开、会话层 loop 校验 `end <= 0x0FFFFFFF`、播放中 `updateSnapshot` + `collectRetired`、`status` 三种第二行模板）、`quit`/`exit`/EOF 静默停设备、`FakeDevice` 工厂测试；测试 369 个。
- 2026-12-26：v0.6.0 的 `buildRenderSnapshot` 控制事件展开与稳定排序（#63）实现：`render_snapshot.cpp` 展开窗口内 CC7/CC11/CC64 与 PitchBend（`controller`/`value`/`channel`，其余控制事件忽略不校验）、校验 `tick`/`channel`/`value`（`std::invalid_argument`，`render snapshot: control event ...`）、`std::stable_sort`、`endTick` 含控制事件；新增 `tests/engine/render_snapshot_control_test.cpp`（8 个用例），更新 `render_snapshot_test.cpp` 两条控制事件用例；测试 377 个。
- 2026-12-26：v0.6.0 的 `Renderer` 通道增益（#64）实现：`ScheduledEvent` 的 `controller`/`value`、`prepare` 纳入 `ControlChange`/`PitchBend` 并校验全部事件、每通道 `volume`/`expression`/`channelGainTarget`/`channelGain` 与 5ms 一阶平滑、混音乘通道增益（muted 轨道事件仍改同通道状态）、`GainPoint` 点表与 `locate` 恢复（严格小于 `position`，直接置目标）；`controller == 64` 与 `PitchBend` 留待 M-3/M-4；新增 `tests/engine/renderer_control_test.cpp`（32 个用例）；测试 409 个。
- 2026-12-27：v0.6.0 的 `Renderer` CC64 延音踏板与总帧数（#65）实现：`Voice::sustained`、`pedalDown_`、NoteOff 延音与抬起释放、未抬起兜底合成 CC64=0（`projectEndSample`、`scheduled_` 内、不入快照）、`hasRelease`/`lastRelease`/`held` 总帧数规则、`PedalPoint` 点表与 `locate` 恢复；`tests/engine/renderer_control_test.cpp` 追加 17 个用例；测试 426 个。
- 2026-12-27：v0.6.0 的 `Renderer` Pitch Bend（#66）实现：`bendRatio_` 与 `bendRatioFor(value)`（`std::exp2(((value − 8192)/8192) × 2/12)`，±2 半音、立即生效）、相位 `phase += phaseIncrement × bendRatio[voice.channel]`、`BendPoint` 点表与 `locate` 恢复（严格小于 `position`）、`prepare` 重置；`tests/engine/renderer_control_test.cpp` 追加 16 个用例（M-2 两条回归用例输入 PitchBend 改中心值 8192，断言未改），四类控制事件组合与 12.7 例子断言；测试 442 个；验收套件 2288 检查 0 失败。
- 2026-12-26：v0.6.0 MIDI 语义补全设计文档冻结为已确认状态：`docs/requirements.md` v0.6.0 节（FR-1..FR-6）、`docs/data-models.md` 第 12 节（控制事件展开、每通道状态、CC7/CC11 平滑、CC64 延音与总帧数、Pitch Bend、`locate` 恢复）、`docs/decisions/0005-midi-semantics-decisions.md`（7 条决策）、`docs/backlog.md` M-1..M-4；Program Change/Pressure 不消费、SysEx 不进模型。
- 2026-12-27：v0.7.0 的 `Marker` 模型与 `daw.project` v3（#74）实现：`Marker`/`Project.markers`/`IdKind::Marker = 'm'`/`markerLess`/`sortMarkers`/`validateProject` 校验；`ProjectJson::kVersion = 3`（`kProjectVersion`）、v3 读写（顶层 `markers`）、v1/v2→v3 自动迁移、`LoadResult::sourceVersion` 取代 `migratedFromV1`、CLI 迁移提示 `from version <源版本> to version 3`；新增 `tests/core/marker_test.cpp`（12）与 `tests/io/project_json_v3_test.cpp`（22），更新既有 schema 版本/迁移断言；测试 477 个。
- 2026-12-27：v0.7.0 的 marker 命令与查询（#75）实现：`add_marker`/`remove_marker`/`set_marker`（`affectedMarkers`、`createdIds`、错误文本）、`core::query::listMarkers`、`QueryJson::markers` 与 `daw.query` op `list_markers`（9 个查询 op）、命令 JSON 3 个 marker op；新增 `tests/core/editing_commands_test.cpp`（11 个用例），`query_test`/`query_json_test`/`command_json_test`/`cli_test` 追加；测试 499 个。
- 2026-12-27：v0.7.0 的量化命令 `quantize_notes`（#76）实现：`QuantizeNotesCommand`/`apply`（校验顺序、绝对 tick 0 对齐、半格进位、`fitsInClip`、只改 `Note.startTick`、`affectedNotes`、`sortNotes`）、命令 JSON 分支（35 个 op）；`editing_commands_test.cpp` 追加 13 个用例、`command_json_test.cpp` 追加 4 个、`cli_test.cpp` 追加 2 个；测试 518 个。
- 2026-12-27：v0.7.0 的 clip 切分/合并命令（#77）实现：`split_clip`（切点严格在 clip 内、跨切点音符拆成左右两个、控制事件按绝对 tick 归属、新 ID 顺序新 clip 先 → 规范序、计数）、`merge_clips`（同轨相邻且 first 在前、second 事件相对右移、删 second、不分配 ID）、命令 JSON 两 op（共 37 个 op）；`editing_commands_test.cpp` 追加 14 个用例、`command_json_test.cpp` 追加 5 个、`cli_test.cpp` 追加 3 个；测试 540 个。
- 2026-12-27：v0.7.0 的 `Editor::setUndoLimit` 与命令 JSON 37 op 汇总用例（#78）实现：`setUndoLimit(limit)`（裁剪最旧快照、`limit == 0` 清空、`redo_`/`project_`/`version_` 不变）、`commandJsonParsesAllThirtySevenOps`（原 31 op 用例保留）、6 个新 op 混合执行一致性与缺字段/类型错用例；`editor_test.cpp` 追加 5 个、`command_json_test.cpp` 追加 3 个；测试 548 个。
- 2026-12-27：v0.7.0 的独立黑盒验收套件更新（#79）：`tests/acceptance/acceptance_test.cpp` 既有断言按 FR-6 第 5 条更新到 v3、新增 8 组 v0.7.0 用例（markers/v3 迁移/marker 命令/`list_markers`/`quantize_notes`/`split_clip`/`merge_clips`/`unsupported version 4`），`runCli` 拆出 `runCliWithStdin` 供 `session` 用例使用；运行 `checks=2505 failures=0`。
- 2026-12-27：v0.7.0 编辑增强设计文档冻结为已确认状态：`docs/requirements.md` v0.7.0 节（FR-1..FR-6）、`docs/data-models.md` 第 13 节（Marker 与 `Project.markers`、`daw.project` v3 与 v1/v2→v3 迁移、量化/切分/合并语义、`setUndoLimit`）、`docs/decisions/0006-editing-enhancement-decisions.md`（7 条决策）、`docs/backlog.md` N-1..N-6；范围收窄为量化、clip 切分/合并、marker、撤销栈上限（clip 循环推迟到阶段 6、分组/总线推迟到阶段 7）。
- 2026-12-28：v0.8.0 音频能力设计文档冻结为已确认状态：`docs/requirements.md` v0.8.0 节（FR-1..FR-6：音频 clip/音频源模型与 `daw.project` v4、音频命令与查询、MIDI clip 循环与音频渲染、`WavReader`、CLI 接线、兼容性与既有测试更新）、`docs/data-models.md` 第 14 节（`ClipKind`/`Clip` 8 个新字段、`AudioSource`、v4 JSON、时间换算与淡入淡出/循环口径、`WavReader`、MIDI 循环展开、`RenderSnapshot`/`Renderer` 音频模型）、`docs/decisions/0007-audio-capability-decisions.md`（8 条决策）、`docs/backlog.md` O-1..O-7；范围收窄为音频 clip + MIDI clip 循环 + WAV 读取 + 基础采样器（流式磁盘读取与时间拉伸/变调推迟到后续版本）。
- 2026-12-28：v0.8.0 的 `io::WavReader`（#90）实现：`wav_reader.hpp/.cpp`（`WavData`、`WavParseError`、`parse`/`readFile`、14.4 的解析与错误消息顺序、解码 `max(-1, v/32767)`、`WAV: ` 前缀）、`io/CMakeLists.txt`；新增 `tests/io/wav_reader_test.cpp`（15 个用例）；测试 563 个。
- 2026-12-28：v0.8.0 的 `Clip` 新字段、`AudioSource` 与 `daw.project` v4（#88）实现：`ClipKind`/`clipKindName`/`parseClipKind`、`Clip` 8 个新字段（`controlEvents` 之后，带默认值）、`AudioSource`、`IdKind::AudioSource = 's'`、`Project.audioSources`、`validateProject`（`checkAudioSources` 在 markers 后、tracks 前；midi/audio clip 字段与循环校验；采样器源引用）；`kProjectVersion = 4`、`ProjectJson::kVersion = 4`、v4 写出（`audioSources` 位于 `markers` 与 `tracks` 之间；clip 8 个新键在 `controlEvents` 后总是写出）、`parseV2`/`parseV3`/`parseV4` 各自一次校验、v2/v3 不解析 clip 新字段、v3 路径 `sourceVersion = 3`；`QueryJson::clip` 输出 8 个新字段；新增 `tests/core/audio_clip_test.cpp`（15）与 `tests/io/project_json_v4_test.cpp`（21），更新 `project_json_test`/`project_json_v3_test`/`roundtrip_test`/`query_json_test`/`command_json_test`/`cli_test` 的 schema v4、迁移与 clip 文本断言；测试 599 个。
- 2026-12-28：v0.8.0 的 `buildRenderSnapshot` 音频模型与 MIDI clip 循环（#91）实现：`AudioSourceBuffer`/`AudioSourceTable`、`RenderAudioSource`/`RenderAudioClip`、`RenderTrack.samplerSourceIndex = -1`（末尾）、`RenderSnapshot.audioSources`/`audioClips`、`buildRenderSnapshot(project, table)` 重载（无表重载对含音频工程抛 `render snapshot: audio data is required for '<id>'`；带表重载校验缺源/采样率/声道/数据不匹配/gain 与 clip 源不存在，`audioSources` 只含被引用源按 ID 字典序）、`validateTrack`/`makeRenderTrack` 对 `builtin.sampler` 跳过 `findBuiltinPreset`、MIDI 循环展开（14.5：`rel >= loopTicks` 隐藏、副本终点先截周期再截窗口、`noteInstance` k 升序 → 规范序、未校验循环字段按非循环防御）、`endTick` 纳入 `lengthTicks > 0` 的 audio clip；新增 `tests/engine/render_snapshot_audio_test.cpp`（30 个用例）；测试 629 个。
- 2026-12-28：v0.8.0 的音频源与音频 clip 命令、查询与 SMF 跳过（#89）实现：5 个新命令 `add_audio_source`/`remove_audio_source`/`add_audio_clip`/`set_audio_clip`/`set_clip_loop`（`CommandResult.affectedAudioSources`、`createdIds`、校验顺序与错误文本）、既有 10 个音符/控制事件/切分命令与 `merge_clips` 对 audio clip 报 `clip '<id>' is not a midi clip`、`add_track`/`set_track_instrument` 采样器源校验、`remove_audio_source` 的 `is in use` 检查；`core::query::listAudioSources`/`findAudioSource`、`ProjectSummary.audioSources`；命令 JSON 42 个 op（新增 5 个）；`QueryJson::audioSources`/`daw.query` op `list_audio_sources`（10 个查询 op）；`ExportReport.skippedAudioClips` 与 `exportSmf` 跳过 audio clip；`tests/core/audio_clip_test.cpp` 追加命令/查询用例、`query_test`/`command_json_test`/`query_json_test`/`midi_importer_test`/`cli_test` 追加；测试 656 个。
- 2026-12-28：v0.8.0 的 `Renderer` 音频 clip 与采样器（#92）实现：`prepare` 校验（被引用源采样率等于 `RenderConfig.sampleRate`、`interleaved` 大小、`audioClips` 下标/字段/gain、`samplerSourceIndex` 范围，失败保留旧状态）与换算（`framesForTick` 窗口与时长口径）；`renderBlock` 逐采样点：事件 → 通道增益平滑 → 轨道增益 → `voices_` 池升序（合成器不变；采样器 voice 根音 60 步长 `2^((pitch−60)/12)` 线性插值、无 ADSR/低通、NoteOff 瞬间失活、踏板延音）→ `audioClips_` 快照顺序（源偏移/增益/淡入淡出/循环、不插值、不乘通道增益）→ 轨道求和；`totalFrames` 取 release 规则与 `lengthTicks > 0` 的音频 clip `endFrame` 最大值；`trackParams_[i].releaseSamples` 对采样器轨道强制 0；`locate` 不改（音频无状态）；`renderer.hpp` 注释补充；新增 `tests/engine/renderer_audio_test.cpp`（28 个用例）；测试 684 个。
- 2026-12-28：v0.8.0 的 CLI 音频源接线（#93）实现：`cli_app.cpp` 新增 `resolveAudioSourcePath`（绝对路径直接用；相对路径相对工程文件目录；`session` 相对进程当前目录）与 `loadAudioSources`（只读取被 audio clip 的 `sourceId` 或 `builtin.sampler` 轨道的 `instrument.preset` 引用的源，未引用源不读；`WavReader::readFile` 后填充 `AudioSourceBuffer`，不在此比对元数据）；`renderProject`/`playProject`（读源在创建设备之前）/`session` 的 `startPlayback` 与 `refreshSnapshot` 改为 `buildRenderSnapshot(project, table)`；错误路径沿用既有 `error: ...`/`error: snapshot: ...`；`tests/cli_test.cpp` 追加 7 个用例（相对路径渲染、采样器、忽略未引用源、缺源/元数据不匹配、play 失败在建设备前、session play/refresh 读源与刷新失败保持 active、session play 缺源保持 inactive）；测试 691 个。
- 2026-12-28：v0.8.0 的独立黑盒验收套件更新（#94）：`tests/acceptance/acceptance_test.cpp` 更新到 v0.8.0（夹具 v4 + 空 `audioSources` + clip 8 个新字段与 `controlEvents` 逗号、`v2Project`/`v2Clip`、`topKeys` 10 项、clip 键列表 13 项、版本/迁移提示/未知版本 5 断言、`testV07ListMarkersQueryOp` 9-op 输出），新增 6 个 `testV08*` 组（音频命令与错误、`list_audio_sources`、v3→v4 迁移、MIDI 循环 render、音频 clip 与采样器 render、采样器源校验）；运行 `checks=2789 failures=0`。
- 2026-12-29：v0.9.0 效果与插件设计文档冻结为已确认状态：`docs/requirements.md` v0.9.0 节（FR-1..FR-4：效果模型与 `daw.project` v5、效果命令与查询、效果渲染（`RenderSnapshot`/`Renderer` 与 4 个效果 DSP 公式）、兼容性与既有测试更新）、`docs/data-models.md` 第 15 节（`Effect` 模型与参数表、效果参数表、4 个效果 DSP 定义、v5 JSON、`RenderSnapshot`/`Renderer` 效果模型）、`docs/decisions/0008-effects-decisions.md`（7 条决策）、`docs/backlog.md` R-1..R-5；范围收窄为内置效果（EQ/压缩/延迟/混响）+ 每轨插入链 + `daw.project` v5 + 渲染（发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象推迟到 v0.10.0）。
- 2026-12-29：v0.9.0 的效果模型、参数表与 `daw.project` v5（#104）实现：`EffectKind`/`effectKindName`/`parseEffectKind`、`EffectParameter`/`Effect`、`IdKind::Effect = 'f'`、`Track.effects`（不排序）、`EffectParameterSpec`/`effectParameterSpecs`/`formatEffectNumber`；`validateProject` 按 15.1 顺序校验效果（`checkTrack` 内 `effects` 在 `instrument` 后、`clips` 前）；`kProjectVersion = 5`、`ProjectJson::kVersion = 5`、`writeEffect`/`writeTrack`（`instrument` 后总是写 `effects`）、`parseV5`、`parseV5Effect`（`kind` 非字符串/未知字符串消息、`id`/`kind`/`enabled`/`parameters` 必填）、v1–v4 不解析 `effects`、v4 分支显式 `sourceVersion = 4`、v1–v4→v5 迁移、CLI 提示 `to version 5`；`QueryJson::track`/`tracks` 输出 `effects`；新增 `tests/core/effect_test.cpp`（14）与 `tests/io/project_json_v5_test.cpp`（21），更新既有 schema/迁移/Track 文本断言；测试 726 个。
- 2026-12-29：v0.9.0 的效果命令与命令 JSON（#105）实现：`AddEffectCommand`/`RemoveEffectCommand`/`SetEffectEnabledCommand`/`SetEffectParamCommand`/`MoveEffectCommand`、`CommandResult.affectedEffects`、`EditCommand` 变体；`apply` 校验消息（`effect '<id>' does not exist`、`unknown effect kind '<kind>'`、`effect parameter '<name>' is not valid for <kind>`/`must be finite`/`out of range <min>..<max>`、`effect index out of range 0..<n-1>`）、`add_effect` 逐项校验与同名覆盖、`move_effect` 移除后插入、`remove_track` 计数、`add_track` 空 `effects`；命令 JSON 共 47 个 op（`add_effect` 可选 `parameters`）；`tests/core/effect_test.cpp` 追加 8 个、`tests/io/command_json_test.cpp` 追加 4 个、`tests/io/query_json_test.cpp` 追加 2 个、`tests/cli_test.cpp` 追加 3 个用例；测试 743 个。
- 2026-12-29：v0.9.0 的 `RenderSnapshot` 效果模型与 `effects.hpp/.cpp`（#106）实现：`RenderTrack.effects`（`samplerSourceIndex` 之后）、`buildRenderSnapshot` 拷贝并按 15.1 步骤 2→3→4 校验（`render snapshot: effect '<id>' has invalid parameters`/`parameter '<name>' is out of range`，在轨道校验后、clips 前）；新 `engine/include/daw/engine/effects.hpp`、`engine/src/effects.cpp`：`validateEffectParameters`/`validateEffect`（`has unknown kind`）、`EffectProcessor`（可移动不可拷贝、`prepare`/`reset`/`process`/`kind`/`bypassed`；EQ 三段 RBJ biquad 含恒等段规则、compressor、delay 每声道环形缓冲、reverb Freeverb 风格 4 comb + 2 allpass）；新增 `tests/engine/render_snapshot_effects_test.cpp`（32 个用例）；测试 775 个。
- 2026-12-29：v0.9.0 的 `Renderer` 每轨效果链（#107）实现：`Impl::effects_`（下标 = trackIndex）；`prepare` 在既有音频校验后、任何 `impl` 修改前 `validateEffect(effect, "RenderSnapshot: ")` 并用局部 `preparedEffects` 完成全部 `EffectProcessor::prepare`（失败保留旧状态），在 `audioClips_` 提交处换入 `effects_`；`renderSample` ⑦ 每轨效果链（post-fader，在 master 求和前；空链 `continue` 不引入额外浮点运算）；`locate` 复位全部效果状态（`reset()`，零分配）；效果不延长 `totalFrames`；无效果工程输出与 v0.8.0 逐字节一致；新增 `tests/allocation_hook.hpp`（共享全局 `operator new` 计数钩子，`click_track_test.cpp` 断言未改）与 `tests/engine/renderer_effects_test.cpp`（16 个用例，含零分配断言）；测试 791 个。
- 2026-12-29：v0.9.0 的独立黑盒验收套件更新（#108）：`tests/acceptance/acceptance_test.cpp` 更新到 v0.9.0（夹具 v5 + Track `"effects": [],"`、`v2Project`/`v2Track`/`v4AudioProject` version 5、11 处 version 断言改 5、文本断言与迁移提示 `to version 5`、未知版本 5→6 含 `testV07UnsupportedVersion6`、Track 键列表 12 项与 `tr->size()` 12U、9-op 输出 2 处 Track 加 `"effects":[]`），新增 `testV09EffectsCommandsViaEdit`/`testV09EffectsCommandErrorsViaEdit`/`testV09EffectsQueryOutput`/`testV09V4ToV5Migration`/`testV09EffectsRender`；运行 `checks=3076 failures=0`。
- 2026-12-30：v0.9.1 审计修复设计文档冻结为已确认状态：`docs/requirements.md` v0.9.1 节（FR-1..FR-6 与对 issue #111 全部条目的逐条回应表：已修复 6 项、已解决 1 项、设计取舍与规格缺口与工程建议不改）、`docs/data-models.md` 第 16 节（10.2/10.4/8.4/9.3/9.4/11.5/14.4 的增量修订：状态发布内存序、`prepare` 强异常安全、重复 automation lane 错误、目录路径消息、`WavWriter` `sampleRate` 上限、CLI `play` 设备退出与 `runPlay`）、`docs/decisions/0009-audit-fix-decisions.md`（6 条决策）、`docs/backlog.md` V-1..V-5；范围收窄为只修实现与冻结文档不一致的 6 项，不改数据结构/schema/命令/查询/正常输出。
- 2026-12-30：v0.9.1 的 `Renderer::prepare` 强异常安全与分配失败注入（#117）实现：`prepare` 的校验、`TempoMap` 构造、各表构建与排序、总帧数计算、点表与缓冲分配全部在局部对象完成，成功后一次 noexcept 提交（`swap`/移动赋值/标量赋值；`tempoMap_ = std::move(localTempoMap)`，`static_assert` 固定 noexcept）；任何抛出保留旧 prepared 状态或未准备态；`tests/allocation_hook.hpp` 增加 `failAllocationsAfter`/`clearAllocationFailure`（`operator new` 抛前清开关，`click_track_test.cpp` 读取，既有断言未改）；新增 `tests/engine/renderer_prepare_exception_test.cpp`（5 个用例，含逐分配点注入）；测试 796 个。
- 2026-12-30：v0.9.1 的 `PlaybackSession` 状态发布内存序与 `automation` lane 唯一性校验（#118）实现：`playback.cpp` 构造函数与 `render()` 对 `playing_`/`finished_`/`positionFrames_`/`totalFrames_` 的全部 `.store` 改 `std::memory_order_release`（getter 保持 `acquire`，其他原子量内存序不变）；`document.cpp` 的 `Validator::checkTrack` 对同轨重复 `parameter` 的 `automation` lane 报 `automation parameter '<parameter>' is duplicated`（`<` 仍报 `automation must be sorted by parameter`）；`tests/core/document_test.cpp` 追加 `documentRejectsDuplicateAutomationParameter`、`tests/io/project_json_test.cpp` 追加 `v2JsonRejectsDuplicateAutomationParameter`；测试 798 个。
- 2026-12-30：v0.9.1 的文件目录路径一致性与 `WavWriter` 的 `sampleRate` 上限（#119）实现：`ProjectJson::save` 在 `serialize(project)` 之后、创建 `.tmp` 之前检查 `is_directory`（目录目标抛 `ProjectJsonError("Project JSON: output path is a directory: <path>")`，不创建 `.tmp`、目录保留）；`ProjectJson::loadFile`/`CommandJson::loadFile`/`SmfReader::readFile` 对目录输入报与不存在相同的 `cannot open file: <path>`；CLI `writeBytesAtomically` 对目录输出抛 `std::runtime_error("output path is a directory: <path>")`、`runQueryFile` 对目录查询文件抛 `std::runtime_error("cannot open file: <path>")`；`WavWriter::validate` 在 `sampleRate <= 0` 后增加 `sampleRate > 0x3FFFFFFF` 抛 `std::invalid_argument("WavWriter: sampleRate exceeds 32-bit byteRate limit")`；`tests/io/project_json_test.cpp`/`command_json_test.cpp`/`smf_reader_test.cpp`/`wav_writer_test.cpp`/`tests/cli_test.cpp` 追加用例；测试 806 个。
- 2026-12-30：v0.9.1 的 CLI `play` 观察 `device->running()` 与 `runPlay` 入口（#120）实现：等待循环条件加 `device->running()`（设备线程退出按播完路径 `session.stop(); device->stop();` 返回 0）；新增 `daw::cli::runPlay(projectPath, hasSeconds, seconds, deviceFactory)`（`cli/cli_app.hpp` 声明、含 `<filesystem>`），吸收原 `playProject` 全部流程（`gStopRequested = 0`、信号处理 `SignalRestoreGuard`、工厂空指针 `error: audio device factory returned null` 返回 1、异常内部捕获输出 `error: <message>` 返回 1、`DeviceStopGuard` 先 `stop()` 再销毁且正常路径 `dismiss()` 不重复 `stop()`），`run()` 的 `play` 分支调用它；`tests/cli_test.cpp` 追加 `ExitingTestDevice`/`CompletingTestDevice` 与 3 个用例；测试 809 个。
- 2026-12-30：v0.9.1 的独立黑盒验收套件追加 v0.9.1 可见行为检查（#121）：`tests/acceptance/acceptance_test.cpp` 新增 `testV091`（分组 `v0.9.1 audit fix`，注册在 `testV09EffectsRender` 之后）：`kBaseV2` 副本（`nextId = 12`）中 `tracks[0].automation` 两条 `gain` lane → `show`/`edit` 退出码非 0、stderr 恰为 `error: Project JSON: automation parameter 'gain' is duplicated at /tracks/0/automation/1`（`edit` 不写输出），`gain`+`pan` 合法；`gTmpDir` 下目录 `v091_dir_in` 作 `show`/`query`/`midi2json` 输入报 `cannot open file` 消息、`v091_dir_out`/`v091_dir_out2` 作 `json2midi`/`edit` 输出报 `output path is a directory` 消息、目录保留、无 `.tmp`；共 23 项新检查，运行 `checks=3099 failures=0`；测试 809 个。
- 2026-12-31：v0.9.2 测试反馈修复设计文档冻结为已确认状态：`docs/requirements.md` v0.9.2 节（FR-1..FR-12 与对 issue #128 全部 16 项的逐条回应表：已修复 12 项、设计不改 3 项、规格缺口只补文档 1 项）、`docs/data-models.md` 第 17 节（17.0–17.14：原子写唯一临时文件、跨目录另存路径重算、非 UTF-8 轨道名、`Editor` 强异常安全、`nextId` 上限、JSON 原始 NUL 拒绝、`eq` 采样率校验、导入长度覆盖控制事件、`session` 设备退出清理、`TempoMap` 精确累计、旁路效果 `reset`、SMF 数据字节校验）、`docs/decisions/0010-test-feedback-fix-decisions.md`（9 条决策）、`docs/backlog.md` X-1..X-8。
- 2026-12-31：v0.9.2 的原子写唯一临时文件与 JSON 原始 NUL 拒绝（#145）实现：`ProjectJson::save`/`WavWriter::save`/CLI `writeBytesAtomically` 在创建临时文件前检查目录（`WavWriter::save` 由 `rename` 失败后前移），独占创建 `<目标文件名>.<N>.tmp`（`std::filesystem::path` 拼接；Windows `_wfopen(..., L"wbx")`、其他 `std::fopen(..., "wbx")`，N 1..32，全失败报 `cannot open output file: <tempPath>` 为 `.32.tmp` 路径），写失败只删本次临时文件，`rename` 任何失败都不再 `remove(path)`（目标为目录报 `output path is a directory: <path>`，否则 `failed to replace output file: <path>`）；`ProjectJson::read`/`CommandJson::parse`/`QueryJson::run` 遇原始 `0x00` 抛各层 `invalid JSON: raw NUL byte in input`；`tests/io/*_test.cpp` 与 `tests/cli_test.cpp` 追加 9 个用例；测试 818 个。
- 2026-12-31：v0.9.2 的 `Editor` 历史栈分配失败强异常安全与 `nextId` 上限修正（#148）实现：`executeBatch` 先在局部工程上执行命令，成功后先拷贝事务前工程入 `undo_`（可抛），再以不抛出的移动/标量赋值提交 `project`/`version`/清空 `redo_`（无论 `undoLimit` 是否为 0）/裁剪 `undo_`；`undo` 先拷贝当前工程入 `redo_`（可抛）再提交，`redo` 先拷贝入 `undo_`（`undoLimit_ == 0` 不分配）再提交；`nextId` 取 `max(恢复目标, 当前工程)`；私有 `pushUndo` 移除；`allocateId` 在 `nextId >= kMaxIdSequence` 时抛 `std::out_of_range("ID sequence exhausted")` 且不改 `nextId`（最大可分配 `0xFFFFFFFE`）；`tests/core/editor_test.cpp` 新增分配失败逐点注入 3 个用例，`tests/core/document_test.cpp` 新增 2 个用例，`tests/io/project_json_test.cpp` 更新 `allocateId` 上限断言；测试 814 个。
- 2026-12-31：v0.9.2 的 `eq` 按采样率校验频段频率与旁路效果不参与 `locate` 重置（#149）实现：`EffectProcessor::prepare` 的 `eq` 分支对 gain 不为 0 的频段按 low → mid → high 检查 `2.0 * freqHz >= sampleRate`，不满足抛 `prefix + "effect '<id>' parameter '<name>' is out of range for sampleRate"`（恒等段不查，静态表范围错误仍在前）；`EffectProcessor::reset()` 在 `bypassed_` 时直接返回（仍 noexcept、零分配），`enabled == true` 的清零不变；`tests/engine/render_snapshot_effects_test.cpp`、`renderer_effects_test.cpp`、`renderer_locate_test.cpp` 追加 10 个用例（含 16 kHz 脉冲响应有限性与 8 个旁路 delay 1000 次 `locate` 的宽松耗时上界）；测试 819 个。
- 2026-12-31：v0.9.2 的 SMF 非 UTF-8 轨道名替换警告与通道消息数据字节 7 位校验（#147）实现：`importSmf` 新增 `isValidUtf8`（RFC 3629 严格校验），非空非法 UTF-8 轨道名替换为 `Track <N>` 并写 warning `SMF track <N>: non-UTF-8 track name replaced with "Track <N>"`（空名默认名不写 warning，`SmfReader` 保留原始字节）；`SmfReader` 的 `Reader::readDataByte` 对通道消息 `data1`/`data2`（显式与 running status、两字节与单字节）读到 `>= 0x80` 抛 `SmfParseError("SMF: data byte out of range: 0xNN")`（元事件/SysEx/系统消息/VLQ 不检查）；`tests/io/midi_importer_test.cpp` 4 个用例、`tests/io/smf_reader_test.cpp` 3 个用例、`tests/cli_test.cpp` 1 个用例；测试 841 个。
- 2026-12-31：v0.9.2 的跨目录另存重算相对音频源路径（#146）实现：`cli/cli_app.cpp` 新增 `rebaseAudioSourcePathsForCopy`/`saveProjectRebased`/`audioSourceBaseDirectory` 及内部 `runSessionWithProjectPath`（公开 `runSession` 签名不变，无工程路径时跳过重算）；`edit` 与 `session save` 写盘前在局部工程副本上把相对 `audioSources[].path` 从旧基准（输入工程父目录 / 会话当前基准）重算为相对新输出目录（两边先 `absolute().lexically_normal()` 比较，相同不改；`rel` 为空写绝对路径，`rel == "."` 保留原串，`/` 分隔 UTF-8；绝对路径不变）；`session` 保存成功后当前基准更新为输出目录，失败不变，内存工程不变；`tests/cli_test.cpp` 追加 6 个用例；测试 839 个。
- 2026-12-31：v0.9.2 的导入器与 v1 迁移 clip `lengthTicks` 覆盖最后一条控制事件（#150）实现：`io/src/midi_importer.cpp` 的 `clipContentLength` 控制事件改为 `control.tick + 1`（控制事件占 `[tick, tick+1)`），`io/src/project_json.cpp` 的 `migrateV1` `contentEnd` 同公式（零跨度取 1、上限截断不变）；`tests/io/midi_importer_test.cpp` 追加 `importerClipLengthCoversTrailingControlEvent`（pedal.mid `lengthTicks == 961`、事件含 CC64 抬起、`renderOffline` 26400 帧、往返相等）与 `importerClipLengthForControlOnlyAndMixedContent`；`tests/io/project_json_test.cpp` 的 v1 迁移 `lengthTicks == 600` → `601`；`tests/io/roundtrip_test.cpp` 的 `makeRichProject` 夹具 `pianoClip.lengthTicks` 960 → 961（控制事件 e12 在相对 tick 960）；既有断言其余未改；测试 849 个。
- 2026-12-31：v0.9.2 的 `session` 设备退出清理与 `TempoMap` 精确累计（#151）实现：`runSessionWithProjectPath` 在每条非空命令（`parseSessionLine` 返回 true 之后、分派之前，含 `quit`/`exit`）前若 `playback.isActive() && !playback.device->running()` 调 `playback.stopPlayback()`（不输出 `stopped`，保留 loop/metronome 配置）；`TempoMap` 改为 64 位整数「微秒·tick」精确累计 `startUnits`（`U ≤ kMaxTick × 0xFFFFFF < 2^52`），`tick < 0` 夹 0、`tick > kMaxTick` 夹 `kMaxTick`，`framesForTick = q·sampleRate + (2·r·sampleRate + D)/(2·D)`（仅 uint64，无 128 位/浮点舍入）、`secondsForTick = double(U)/double(D)`，`tickForSeconds` 保留 `startSeconds` 段查找与既有契约；新增 `tests/cli_test.cpp` 2 个用例（`DeviceExitingAfterStart` 设备退出后 `status` inactive、再次 `play` 重建、loop/metronome 保留）、`tests/core/tempo_map_test.cpp` 5 个用例（等价分段 3082→96313、网格 oracle、多段、夹取、半帧边界）；既有断言未改；测试 854 个。
- 2026-12-31：v0.9.2 的独立黑盒验收套件更新（#152）：`tests/acceptance/acceptance_test.cpp` 更新 4 处既有 `lengthTicks` 断言（`testAllControlEventsMapping` 1020→1021、`testPitchBendCombinationExhaustive` 0→1、`testJsonShape` 960→961、`testV1MigrationEdgeCases` 400→401）并新增 `testV092`（分组 `v0.9.2 test feedback fix`，注册在 `testV091` 之后）：`json2midi`/`render`/`edit` 预置 `.tmp`/`.1.tmp` 保留且无编号临时文件、目录目标精确消息与目录保留；跨目录 `edit` 后 `audioSources[0].path == "../v092_a/take.wav"` 且 `render` 逐字节相等、首样本 +1000；GBK 轨道名 `midi2json` warning + `show` 可读；末尾 CC64 `lengthTicks == 961` 且 `render` `frames=26400`；原始 NUL 的 `show`/`edit`/`query`/`json2midi` 精确消息且不写输出；SMF 数据字节 `0x80` 精确消息与合法弯音对照；运行 `checks=3206 failures=0`；测试 856 个。
- 2027-01-01：v0.10.0 Android 音频后端设计文档冻结为已确认状态：`docs/requirements.md` v0.10.0 节（FR-1..FR-5：AAudio 音频后端、自动保存与崩溃恢复、CLI autosave 与黑盒验收、库级生命周期约定、NDK 交叉编译 preset；NFR 与范围约束）、`docs/data-models.md` 第 18 节（18.0–18.8）、`docs/decisions/0011-android-audio-decisions.md`（8 条决策）、`docs/backlog.md` A-1..A-5；范围收窄为只做阶段 8（AAudio 后端、自动保存、生命周期约定、NDK preset），发送/返回与总线等推迟项另立后续。
- 2027-01-01：v0.10.0 的自动保存槽 AutoSave 与 ProjectJson 字节入口（#165）实现：新增 `io/include/daw/io/autosave.hpp`、`io/src/autosave.cpp`（`AutoSaveError`/`AutoSaveInfo`/`AutoSaveLoad`、`AutoSave::write/read/exists/remove`：槽 JSON 顶层键序 `format`/`version`/`generation`/`savedAtEpochSeconds`/`project`，17.1 原子写规则本地实现，读侧按 18.3 顺序校验，消息前缀 `AutoSave: `，`remove` 仅删普通文件）；`ProjectJson::toBytes`/`fromBytes`（`io/include/daw/io/project_json.hpp`、`io/src/project_json.cpp`）；新增 `tests/io/autosave_test.cpp` 与 `tests/io/project_json_test.cpp` 字节入口用例；测试 881 个。
- 2027-01-01：v0.10.0 的 AAudio 函数表与 `AaudioDevice`（#164）实现：新增 `platform/include/daw/platform/aaudio_device.hpp`（不依赖 NDK 头的 `AaudioApi` 21 字段函数表、AAudio 常量含 `kAaudioErrorDisconnected`、`createAaudioAudioDevice` 工厂；必填缺失抛 `aaudio: API function table is incomplete`）；`platform/src/aaudio_device.cpp`（`AaudioDevice`：构造设置 OUTPUT/SHARED/PCM_FLOAT/2 声道/UNSPECIFIED/LOW_LATENCY 并校验 float32 立体声、`aaudio: <op> failed[: <text>]` 消息、`start` once-only 与空回调顺序、`requestStart` 前读取 `getBufferSizeInFrames` 更新 `bufferFrames_`、数据回调按 `bufferFrames_` 分块、stopping/error 补零返回 STOP、错误回调只置 `running` false、`stop()` 幂等 noexcept 按 requestStop→等状态→无上界等在飞回调归零→streamClose 关闭，析构自动 stop）；`platform/src/audio_device_aaudio.cpp`（仅 `ANDROID`：`static_assert` 核对 18.1 全部常量、真实函数表适配、`createDefaultAudioDevice()` 返回 `createAaudioAudioDevice(realAaudioApi())`）；`platform/CMakeLists.txt` 增加 `ANDROID`（链接 `aaudio`）/`WIN32`/其他三分支；新增 `tests/platform/fake_aaudio_api.hpp` 与 `tests/platform/aaudio_device_test.cpp`（23 个用例，加入 `tests/CMakeLists.txt`）；测试 879 个。
- 2027-01-01：v0.10.0 的 CLI autosave 与黑盒验收 testV010（#166）实现：`cli/cli_app.cpp` 新增 `autosave save <project.json> <slot>`（`autosave: generation=<g>`，经 `loadProject` 迁移提示后 `AutoSave::write`）与 `autosave recover <slot> <out.json>`（`recovered: generation=<g> tracks=<t> notes=<n> controlEvents=<e>`，`AutoSave::read` 后 `ProjectJson::save`，不做 17.2 路径重算），`run()` 按 18.6 固定顺序解析（裸 `autosave`、未知子命令、参数个数非 5 均退出码 2），`printUsage` 在 `session` 行后追加两行；`tests/cli_test.cpp` 追加 6 组用例（保存/代际/非法工程/目录槽/恢复/损坏槽/输出目录/参数）；`tests/acceptance/acceptance_test.cpp` 新增 `testV010`（分组 `v0.10.0 android audio and autosave`，53 项检查）；测试 910 个，验收 checks=3259 failures=0。
- 2027-01-01：v0.10.0 的 `android-arm64` NDK 交叉编译 preset（#168）实现：`CMakePresets.json`（version 6，`dev`/`release` 不变）新增 configure preset `android-arm64`（Ninja、`${sourceDir}/build/android-arm64`、`CMAKE_TOOLCHAIN_FILE=$env{ANDROID_HOME}/ndk/28.2.13676358/build/cmake/android.toolchain.cmake`、`ANDROID_ABI=arm64-v8a`、`ANDROID_PLATFORM=android-26`、`ANDROID_STL=c++_static`、`CMAKE_BUILD_TYPE=Debug`，不额外设置 `CMAKE_CXX_FLAGS`，警告仍由 `daw_set_warnings` 施加）与 build preset `android-arm64`；顶层 `CMakeLists.txt` 仅在 `if(NOT ANDROID)` 时加入 `cli/` 与 `tests/`（`core`/`io`/`engine`/`platform` 始终加入，`MINGW` 选项与 `daw_set_warnings` 不变）；`platform/CMakeLists.txt` 的 `ANDROID` 分支（A-1）经 `llvm-ar t` 确认含 `aaudio_device.cpp.o` 与 `audio_device_aaudio.cpp.o`、链接 `aaudio`。验证（NDK 28.2.13676358、Clang 19.0.1）：`cmake --preset android-arm64 && cmake --build --preset android-arm64` 成功且无警告，产出 `build/android-arm64/lib/` 下 `libdaw_core.a`/`libdaw_io.a`/`libdaw_engine.a`/`libdaw_platform.a`，无 `daw_cli`/`daw_tests`；`cmake --preset dev && cmake --build --preset dev && ctest --preset dev` 全绿，测试 879 个；CI 未改动。
- 2027-01-01：v0.10.0 的生命周期约定核对与文档收尾（#167）：核对 `docs/data-models.md` 18.5 四条约定与库侧保证（`stop()` 幂等返回后不再回调、错误回调后 `stop()`/析构安全、`createAaudioAudioDevice` 同表可重复创建、`AutoSave` 恢复只接受完整工程）在 A-1/A-2 实现与测试中的覆盖（`tests/platform/aaudio_device_test.cpp` 23 个用例、`tests/io/autosave_test.cpp` 23 个用例，逐条对照见 PR 描述）；`audio_device.hpp`/`aaudio_device.hpp` 注释已引用 18.5 与 10.6 的对象生命周期约束（9527238），无需再改；同步 `CLAUDE.md`/`docs/backlog.md`（A-4 行）状态，`README.md`/`docs/roadmap.md` 核对后保持待发布语义。
