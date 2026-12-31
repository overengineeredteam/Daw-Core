# ADR-0010：测试反馈修复（v0.9.2）的关键决策

- 状态：已确认（2026-12-31 冻结）
- 背景：GitHub issue #128（基于 v0.9.1 `d8174ff` 的两轮测试汇总，16 项；分单 #129–#143 并入）列出保存/导出临时文件、跨目录换源、非 UTF-8 轨道名、历史栈分配失败部分提交、`nextId` 上限、原始 NUL 截断、低采样率 EQ 发散、末尾控制事件被窗口丢弃、session 设备退出、同速 tempo 舍入、旁路效果清零开销、弯音非法数据字节，以及 4 项格式/编辑规则讨论。项目按「先冻结文档、再实现」的规则，用 v0.9.1 的同一分类标准逐条判断：**实现与已冻结文档/契约不一致**（契约违背）直接修；**冻结文档未规定或条款组合有矛盾**（规格缺口）先在本版补规格（`docs/data-models.md` 17）再同步实现；**冻结文档已写明的取舍**（设计）不改；**只补文档约束不改算法**的记为规格缺口。逐条回应见 `docs/requirements.md` v0.9.2 节与 `docs/data-models.md` 17.14。

## 决策 1：v0.9.2 修 12 项（FR-1..FR-12）；issue #128 第 13/14/16 项为设计不改，第 15 项只补文档

- v0.9.2 修（对应 `docs/requirements.md` v0.9.2 FR-1..FR-12，`docs/data-models.md` 第 17 节）：
  1. 原子写固定 `<path>.tmp` 覆盖用户文件、替换先删旧目标（契约违背：v0.1.0 FR-3、3.3、NFR-6）；
  2. 跨目录另存不重算 `audioSources[].path`（规格缺口：14.3 未规定另存基准变化；先补 17.2 再修）；
  3. 非 UTF-8 轨道名产出非法工程 JSON（契约违背 + 编码规则补全：v0.1.0 FR-6 往返、17.3）；
  4. `Editor` 历史栈分配失败部分提交（契约违背：`editor.hpp` 注释与 NFR-6）；
  5. `nextId == 0xFFFFFFFF` 仍可分配（契约违背：8.3/8.4 上限；补 17.5 明确最大可分配序号 `0xFFFFFFFE`）；
  6. JSON 入口把原始 `0x00` 当文档结束（契约违背：JSON 语法 + FR-3/命令/查询 JSON 的失败语义；补 17.6）；
  7. 低采样率下 `eq` 频段频率 `>= Fs/2` 发散（规格缺口：15.2 静态表未关联采样率；补 17.7）；
  8. 导入 clip `lengthTicks` 不覆盖右端点控制事件（规格缺口：8.6「内容跨度」与 12.1 半开窗口组合；补 17.8 并同步 v1 迁移）；
  9. `session` 设备线程退出后仍 `active`（规格缺口：11.5 未规定；补 17.9）；
  10. 同速冗余 tempo 事件使 `framesForTick` 差一帧（契约违背：v0.2.0 FR-6「跨段换算精确」；补 17.10 精确算法）；
  11. 旁路效果在 `locate` 时清零长缓冲（契约违背/性能：15.3 旁路状态恒为初值 + NFR-1 实时预算；补 17.11）；
  12. SMF 通道消息数据字节 `>= 0x80` 被接受（契约违背：1.4 数据字节 0..127；补 17.12 错误消息）。
- 不改（设计取舍，原文已写明理由）：第 13 项静音轨占 voice（9.5 先到先得 + 9.3 `audible` 在混音阶段）——「`audible == false` 不分配 voice」会改 `ignoredNoteOns` 与抢占语义，列为后续规格改进候选；第 14 项同 tick 同控制器按规范顺序重排（8.2 冻结的 `controlEvents` 规范顺序，改需引入顺序字段并改校验/导出/快照）；第 16 项 `merge_clips` 恢复窗口外隐藏事件（13.5 冻结合并语义 + 窗口外内容保留但隐藏的模型）。
- 只补文档不改算法：第 15 项同通道同音高嵌套音符 SMF 往返歧义——v0.1.0 FR-6 的「对满足约束的 Project」补充约束（同一轨道同一通道同一音高不得嵌套/重叠），README 同步；不改导出算法、不加 `ExportReport` 字段（避免新增 CLI/JSON 输出面与 golden 变化）。
- 理由：12 项中多数直接损坏用户数据（覆盖 `.tmp`、换源、非法 UTF-8、部分提交、NUL 截断）或违反冻结契约（上限、精确换算、旁路语义），按项目规则必须修；4 项设计取舍是文档明确选择的结果，不是缺陷；在 v0.10.0 阶段 8（Android 后端、自动保存）之前修完，避免自动保存建立在会损坏文件的保存路径上。
- 被否方案：只修「数据损坏级」6 项、其余留到阶段 8 之后（`TempoMap` 精确化、低采样率 EQ、旁路性能在 Android 低采样率/实时目标上更关键；且拆两版要两次走完整设计流程）；把第 13/14/16 项也一并改（都是规格变更，会改 `ignoredNoteOns`、规范顺序、合并语义，超出「测试反馈修复」范围）。

## 决策 2：三处原子写各自实现但统一为「独占创建 `<目标文件名>.<N>.tmp`、不先删旧目标」

- 三处入口：`ProjectJson::save`、`WavWriter::save`、CLI `writeBytesAtomically`。每处：
  1. 创建临时文件前 `is_directory(path, ec)` → 既有 `output path is a directory: <path>` 消息（`WavWriter::save` 从「`rename` 失败后检查」改为「创建前检查」）；
  2. 临时路径 `tempPath = path.parent_path() / (path.filename() + "." + N + ".tmp")`（`std::filesystem::path` 拼接，不经窄字符串转换），`N` 从 1 递增到 32；独占打开在 Windows 用 `_wfopen(tempPath.c_str(), L"wbx")`（宽字符路径，非 ASCII 目标安全）、其他平台用 `std::fopen(tempPath.c_str(), "wbx")`（C11 独占创建模式，已存在则失败、不截断）；32 次失败报既有 `cannot open output file: <tempPath>`；
  3. 写失败只删本次创建的文件，报既有 `failed to write output file: <tempPath>`；
  4. 替换直接 `std::filesystem::rename(tempPath, path, ec)`（Windows `MOVEFILE_REPLACE_EXISTING` 与 POSIX 都直接替换已存在的普通文件）；失败时若目标已变成目录 → 清理临时文件报 `output path is a directory: <path>`，否则清理临时文件报既有 `failed to replace output file: <path>`，**不**先 `remove(path)`（旧目标保留）。
- 理由：`"wbx"` 是 C11 的独占创建模式（`O_CREAT|O_EXCL` 语义；MinGW UCRT 支持），Windows 上必须走 `_wfopen` 宽字符路径，否则非 ASCII 目标路径按 ANSI 代码页解析会打开失败（既有夹具 `testdata/midi/鸟之诗.mid` 的输出路径就是非 ASCII）；不引入新依赖；`<目标文件名>.<N>.tmp` 确定性、可测试（不依赖随机数），预置的 `<目标>.tmp` 与 `<目标>.1.tmp` 等都被跳过；并发写同一目标时先到者得 `N = 1`、后到者试 `N = 2`；保留既有 `.tmp` 后缀便于排查。不先删旧目标的依据：v0.9.1 实测 MinGW `std::filesystem::rename` 直接覆盖已存在普通文件成功，旧代码的 `remove(path)` 重试只在非 Windows 语义下才需要，却会在第二次 `rename` 失败时丢失旧目标。
- 被否方案：三处抽公共 helper（改动跨 `io` 与 `cli`、需要新内部头文件；v0.9.1 16.4 已决定不抽，本版沿用「行为一致、实现独立」）；随机后缀（引入随机数源依赖、测试不可确定）；保留 `remove(path)` 重试（违背「失败保留旧目标」）。

## 决策 3：跨目录另存重算 `audioSources[].path`；`runSession` 公开签名不变

- `edit <in> <commands> <out>` 与 `session save <out>` 在写盘前把相对 `audioSources[].path` 从旧基准（输入工程父目录 / 会话 `session <project.json>` 的工程父目录）重算为相对新输出父目录的路径：两边基准先 `std::filesystem::absolute(...).lexically_normal()` 比较，相同则不改；否则 `rel = (oldAbs / stored).lexically_normal().lexically_relative(newAbs)`，`rel` 为空时退化为 `abs.generic_string()`，用 `/` 分隔的 UTF-8 文本写回；绝对路径不变；`rel` 为空或 `"."` 保留原字符串；直接调用公开 `runSession`（无工程路径）时跳过重算。
- `runSession` 公开签名（v0.5.0 冻结）保持不变：`run()` 把原工程路径放进内部会话上下文，公开 `runSession` 重载保持原签名（无路径 → 跳过重算，v0.8.0 FR-5 的会话相对路径按 CWD 解析不变）；测试可通过 `run()` 或内部重载覆盖。
- 重算只作用于传入 `ProjectJson::save` 的局部副本，不修改 `Editor` 手中的 `Project`（架构红线 1：文档对象只经命令修改，没有命令能改 `audioSources[].path`）；`session` 中 `save` 成功后把会话的当前基准更新为 `newBase`（后续再 `save` 以新基准为旧基准重算），内存工程不变；保存失败时当前基准与内存工程均不变。
- 理由：14.3 的基准定义本身不变，缺的是「基准变化时如何保持引用同一源」；重算使 `edit`/`session save` 的落盘结果与在目标目录里直接编辑一致，且不改变 `render`/`play` 的解析规则（与 v0.9.1 已判为设计的 P1-8a `session` 相对路径按 CWD 不冲突——另存只改落盘文件里的 `path` 字符串）。
- 被否方案：`ProjectJson::save` 增加 `oldBase` 参数并重算（改 `io` API 与既有调用者，且 `save` 是纯序列化写出、不应依赖基准目录）；另存时拒绝跨目录（破坏现有工作流）；用 `weakly_canonical` 真实文件系统解析（需要文件存在、可抛 IO 错误，且与原路径字符串可能不相等）。

## 决策 4：非 UTF-8 轨道名在 `importSmf` 替换为默认名并写 warning，不转码

- `SmfReader` 保留 `FF 03` 原始字节（v0.1.0 FR-1「解析层不改写任何值」）；`importSmf` 校验 `smfTrack.name` 是否合法 UTF-8（RFC 3629 严格规则），非法或空 → 默认名 `Track <N>`；非法（非空且非法 UTF-8）时追加 warning `SMF track <N>: non-UTF-8 track name replaced with "Track <N>"`；空名沿用既有默认名规则、不写 warning。
- 理由：本仓库只处理 UTF-8（`ProjectJson` 解析要求、`quoteString` 原样输出 ≥0x20 字节），不引入编码检测/转码依赖（ICU/iconv 违反依赖最小化）；替换为默认名 + warning 保证「`midi2json` 成功 ⇒ 输出可被 `ProjectJson::loadFile` 读回」，同时用户能从 stderr 看到 warning。
- 说明：`tests/io/roundtrip_test.cpp`/`midi_importer_test.cpp` 的探针合成 MIDI 使用 ASCII 轨道名；`testdata/midi/鸟之诗.mid` 的轨道名为 ASCII（`zhu`/`ban`/`ban2`），既有往返测试不受影响。
- 被否方案：导入失败报错（拒绝合法但非 UTF-8 的常见 MIDI，破坏 v0.1.0 的导入兼容性）；保留原始字节由 JSON 层做 U+FFFD 替换（静默丢信息、`quoteString` 仍输出非法 UTF-8 需改 JSON 层）；内置 GBK/Shift-JIS 解码表（体积与维护成本大、编码检测不可靠）。

## 决策 5：`Editor` 强异常安全 + `allocateId` 上限修正

- `Editor::executeBatch`/`undo`/`redo`：先把当前工程拷贝入目标历史栈（`undo_`/`redo_` 的 `push_back`，可能抛 `std::bad_alloc`），成功后再以不抛出的移动/标量赋值提交 `project_`/`version_`/栈切换；任何抛出（含 `std::bad_alloc`）后 `project()`、`version()`、`undoDepth()`、`redoDepth()` 与调用前完全一致（不需要失败时移回）。`undo` 的 `nextId = max(恢复目标 nextId, 当前工程 nextId)`，`redo` 同样取两者较大值。
- `allocateId`：`nextId >= kMaxIdSequence`（`0xFFFFFFFF`）时抛 `std::out_of_range("ID sequence exhausted")`、不改 `nextId`；可分配最大序号 `0xFFFFFFFE`，分配后 `nextId == 0xFFFFFFFF` 合法可保存。`Validator` 规则不变。
- 理由：`editor.hpp` 注释已承诺失败不改状态，NFR-6 要求失败无副作用；`allocateId` 差一使 `nextId` 越界，违背 8.3「上限 `0xFFFFFFFF`（序号耗尽时分配失败）」。`tests/allocation_hook.hpp` 的逐点注入验证强异常安全（v0.9.1 FR-2 同法）。
- 被否方案：只在文档写「历史栈分配失败不保证」（违背既有契约注释与 NFR-6）；`nextId == kMaxIdSequence` 允许分配 `0xFFFFFFFF` 并把 `nextId` 留在 `0xFFFFFFFF`（ID 序列会重复）；把 `kMaxIdSequence` 扩到 `uint64_t`（改 schema 数值范围与校验消息，属规格变更）。

## 决策 6：三个 JSON 入口拒绝原始 NUL；往返保证范围补写文档

- `ProjectJson::read`、`CommandJson::parse`、`QueryJson::run` 在解析前 `json.find('\0') != npos` → 抛各层 `invalid JSON: raw NUL byte in input`（前缀 `Project JSON: `/`Command JSON: `/`Query JSON: `）。不修改 `third_party/nlohmann`。JSON 字符串内 `\u0000` 转义（ASCII 字符）与末尾空白合法。
- 第 15 项（同通道同音高嵌套音符）只补文档：v0.1.0 FR-6 与 README 写明往返保证的约束（同轨同通道同音高不嵌套/重叠）；不改 `exportSmf`、不加 `ExportReport` 字段。
- 理由：原始 NUL 在 JSON 文本中非法（RFC 8259 控制字符必须转义），nlohmann 把 `\0` 当输入结束是库行为，在入口先检查最直接、不改第三方代码；第 15 项是 SMF 格式局限（无音符实例 ID），文档写明保证范围即可，改导出算法（LIFO/严格模式）会改变 SMF 字节与既有 golden，属后续规格变更。
- 被否方案：在 nlohmann 输入适配器里处理 NUL（需改第三方或写自定义 input adapter，复杂）；把原始 NUL 当作字符串内容（违反 JSON 语法）；`ExportReport` 增加 `ambiguousPairs` 字段（新增 CLI 输出面，v0.9.2 不动）。

## 决策 7：`eq` 按采样率校验非恒等频段 `freqHz < Fs/2`

- `EffectProcessor::prepare` 对 `eq` 的每个 gain 不为 0 的频段检查 `2.0 * freqHz < sampleRate`，不满足抛 `std::invalid_argument(prefix + "effect '<id>' parameter '<name>' is out of range for sampleRate")`（low → mid → high 首个违规项）；恒等段（gain 0）不检查；15.2 静态表范围不变；`buildRenderSnapshot` 无采样率不检查；`Renderer::prepare` 先静态表后按采样率（顺序与既有 `prepare` 调用一致），失败保留旧 prepared 状态（v0.9.1 FR-2）。
- 理由：RBJ 公式在 `f >= Fs/2` 处极点出单位圆（`w0 = 2π·f/Fs` 折叠），任何系数降级都改变 15.3 冻结算式与逐样本断言；最直接安全的做法是按实际 `Fs` 拒绝不可实现的配置并给出明确消息。48 kHz 下 15.2 的全部合法频率都 `< 24000`，既有行为与 golden 不变。
- 被否方案：按 `Fs` 自动钳制频率（改变输出且需新规格）；给 `validateEffectParameters` 加采样率参数（快照构建无采样率）；在 `Renderer::prepare` 单独实现（`EffectProcessor::prepare` 是唯一的系数计算入口，放这里测试也直接）。

## 决策 8：导入器与 v1 迁移的 `lengthTicks` 覆盖最后一条控制事件

- `importSmf` 的 `clipContentLength` 改为 `max(note.end, control.tick + 1)`（控制事件占 `[tick, tick+1)`），上限截断 `kMaxTick - clipStart` 不变；`migrateV1` 同公式（零跨度仍取 1）。仅含音符的轨道结果不变。用户 `resize_clip` 与手工工程的半开窗口语义不变。
- 理由：8.6「内容跨度」不含控制事件的 tick 宽度，与 12.1 半开窗口组合后右端点控制事件被丢弃（末尾 CC64 松踏板 375 ms 延音丢失）；控制事件占一个 tick 区间与「事件在 tick 点发生」一致，且只需改生成端公式、不改播放窗口语义。`docs/data-models.md` 8.6 原文保留，由 17.8 覆盖。
- 被否方案：改播放窗口为闭区间（改 12.1 与全部窗口测试，且会引入两端 tick 归属问题）；导入时只对 CC64 特殊处理（其他控制事件同样会被丢弃）；用户 `resize_clip` 缩短时也加长度（窗口外事件隐藏是 8.2/12.1 冻结模型，不改）。

## 决策 9：其余四项（session 设备退出、`TempoMap` 精确累计、旁路 `reset`、SMF 数据字节校验）

- `session`：每条非空命令前若 `active && !device->running()` → `stopPlayback()`（`device->stop()`、销毁会话与设备、`active = false`），不输出 `stopped`、保留 `SessionPlaybackConfig`（loop/metronome），该行按 `inactive` 处理；`PlaybackSession` 不新增 API、`startPlayback` 启动顺序不变（11.5/17.9）。
- `TempoMap`：内部以 64 位整数「微秒·tick」精确累计（`U ≤ kMaxTick × 0xFFFFFF ≈ 4.5e15 < 2^52`；`tick > kMaxTick` 夹取到 `kMaxTick`），`U = q·D + r` 商余后 `framesForTick = q·sampleRate + (2·r·sampleRate + D) / (2·D)`（各中间量：`q × sampleRate < 2^54`、`2·r·sampleRate + D < 2^62`，全部 64 位安全，无 128 位、无饱和、不依赖 GCC 专用扩展），`secondsForTick` 为该精确值的 `double` 投影（误差 ≤ 1 ULP），`framesPerTick`/`tickForSeconds` 契约不变；等价分段（插入同速事件）结果对所有 tick 完全一致（9.5/17.10）。
- 旁路效果：`EffectProcessor::reset()` 在 `bypassed_ == true` 时直接返回（状态恒为初值，15.3 旁路不更新状态），`Renderer::locate` 其余复位不变；不做「有效长度」等其他优化（15.3/17.11）。
- SMF 数据字节：通道消息 `data1`/`data2` 读到 `>= 0x80` 抛 `SmfParseError("SMF: data byte out of range: 0xNN")`（两位小写十六进制），显式与 running status 共用；元事件/SysEx/系统消息/VLQ 不检查（1.3/1.4/17.12）。
- 理由：分别是 10.2/11.5 缺失、v0.2.0 FR-6 精确要求、15.3 旁路语义与实时预算、1.4 数据字节范围的直接补全；均为最小改动、不改模型与正常输出。

## 影响

- 文档：`docs/requirements.md` 增加 v0.9.2 节（FR-1..FR-12、回应表、NFR、约束与既有断言更新清单）；`docs/data-models.md` 增加第 17 节（17.0–17.14）；本 ADR；`docs/backlog.md` 增加 v0.9.2 表（X-1..X-8）；`docs/roadmap.md` 当前状态；`CLAUDE.md` 当前状态；`README.md` 当前版本与 ADR-0010 链接、往返保证范围说明。
- 既有断言更新清单（规格修订导致，其他既有断言不改）：`tests/io/project_json_test.cpp` 的 `allocateId(nextId = kMaxIdSequence)` 断言（改为抛 `std::out_of_range`）、`v1MigrationShiftsRelativeTicksAndClampsLength` 的 `lengthTicks == 600` → `601`；`tests/acceptance/acceptance_test.cpp` 的 `testPitchBendCombinationExhaustive` `controls-only clip length is 0 when span is 0` → `1`、`testV1MigrationEdgeCases` `control-only clip length 400` → `401`、`testAllControlEventsMapping` `clip length 1020` → `1021`、`testJsonShape` `clip lengthTicks` `960` → `961`；`TempoMap` 半帧舍入修正若影响既有断言，核对后列入 PR 描述。
