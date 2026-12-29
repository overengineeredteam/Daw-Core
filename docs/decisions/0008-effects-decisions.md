# ADR-0008：效果与插件（v0.9.0）的关键决策

- 状态：已确认（2026-12-29 冻结）
- 背景：`docs/roadmap.md` 第 4 节阶段 7「效果与插件」列出四项：内置效果（EQ/压缩/延迟/混响）、插入链与发送/返回、延迟补偿、插件宿主抽象。数据模型与命令语义见 `docs/data-models.md` 第 15 节与 `docs/requirements.md` v0.9.0 节。ADR-0006 决策 1 把「轨道分组/总线」推迟到阶段 7、并说明总线（多轨汇入公共混音通道，需要改 `Track.route`——当前固定 `"master"`——与求和）与阶段 7 的发送/返回、插入链是同一个混音架构话题；ADR-0007 决策 1 把阶段 6 的流式磁盘读取与时间拉伸/变调推迟到后续版本（v0.9.0 候选）。本 ADR 确定 v0.9.0 的范围收窄、效果模型、DSP 定义与实现规则。

## 决策 1：v0.9.0 只做「内置效果 + 每轨插入链 + `daw.project` v5 + 渲染」；发送/返回与总线、轨道分组、延迟补偿、插件宿主抽象推迟

- v0.9.0 做：
  - 效果数据模型：`Effect { id, kind, enabled, parameters }`、`EffectParameter { name, value }`、`EffectKind`（`eq`/`compressor`/`delay`/`reverb`）、`Track.effects`（顺序即插入链顺序）、`IdKind::Effect = 'f'`、`validateProject` 校验；
  - `daw.project` schema v5（Track 在 `instrument` 与 `clips` 之间增加 `effects` 数组；v1–v4 自动迁移到 v5；只写 v5；`kProjectVersion = 5`；CLI 迁移提示 `to version 5`）；
  - 效果命令 `add_effect`、`remove_effect`、`set_effect_enabled`、`set_effect_param`、`move_effect`（`CommandResult.affectedEffects`），命令 JSON 5 个新 op（共 47 个）；查询沿用既有 Track 输出（`QueryJson::track`/`tracks`/`get_track` 的 Track 对象包含 `effects`，不新增查询 op，共 10 个查询 op）；
  - `RenderSnapshot`：`RenderTrack.effects`（拷贝并按 15.2 规则校验）；
  - `Renderer`：每轨效果链（post-fader）、4 个内置效果 DSP（EQ/压缩/延迟/混响）的精确算法、`prepare` 预分配状态与预计算系数、`locate` 复位效果状态、无效果工程与 v0.8.0 逐字节一致；
  - 独立黑盒验收套件更新到 v0.9.0。
- 推迟到后续版本（v0.10.0 候选，未立项）：
  - **发送/返回与总线**：需要放开 `Track.route`（当前固定 `"master"`；`validateProject`、`RenderSnapshot` 求和、Track JSON schema 都假设单层）、新增总线/返回轨对象、定义 solo/mute 在总线上的语义、效果链在总线上的位置与延迟补偿的交互；它是对混音图的架构改动，与发送/返回一起设计。
  - **轨道分组**：与总线一起设计（ADR-0006 决策 1）。
  - **延迟补偿**：内置 EQ/压缩/延迟/混响在 v0.9.0 均按零延迟处理（`latencyFrames = 0`），延迟补偿的消费者是总线与未来的插件宿主；没有这些之前做延迟补偿没有可验证的对象，与 v0.10.0 的总线/宿主一起设计。
  - **插件宿主抽象**：`docs/roadmap.md` 第 1 节已把「第三方插件加载、扫描、宿主与授权」列为不在本仓库负责；仓库内的插件宿主只应是「效果处理器接口」，而接口形态取决于总线/延迟补偿定下来的混音图；等 v0.10.0 的混音图稳定后再定接口（内置效果在 v0.9.0 已以同一套「效果链」结构实现，宿主接口可以直接在它之上抽象）。
  - 阶段 6 推迟的流式磁盘读取与时间拉伸/变调（ADR-0007 决策 1）顺延为 v0.10.0 之后的候选，不与阶段 7 抢同一版本。
- 理由：v0.9.0 的边界是「效果模型 + 效果 DSP + 每轨插入链」——它同时改 `core`（模型、命令、校验）、`io`（schema v5）、`engine`（快照、DSP、渲染）三件，已经是一个完整的可验收单元。阶段 7 的退出标准「宿主缺失时核心仍可构建」在没有任何宿主实现时平凡成立（本仓库不包含第三方插件加载/宿主，见路线图第 1 节）。发送/返回与总线改的是混音图（`route`、求和、`RenderSnapshot` 结构），延迟补偿与插件宿主的接口又依赖混音图；把这些留在 v0.10.0 一起设计，避免 v0.9.0 同时承担「DSP 算法」和「混音架构」两组独立风险。v0.3–v0.8 每个版本都只交付一组能共同验收的边界能力，这里沿用同一节奏。
- 被否方案：阶段 7 四项全做（同一版本改效果 DSP + 混音图 + 延迟补偿 + 宿主抽象，范围过大）；先做总线不做效果（总线没有效果可挂，无法独立验收「发送/返回」）；把插件宿主抽象放进 v0.9.0（没有总线/延迟信息，接口只能猜）。

## 决策 2：`Effect` 由 `id`/`kind`/`enabled`/`parameters` 组成，参数是 `name` 到 `value` 的有序表；`Track.effects` 顺序即链顺序

- 新增 `enum class EffectKind { Eq, Compressor, Delay, Reverb };`（JSON 字符串 `"eq"`/`"compressor"`/`"delay"`/`"reverb"`；`effectKindName`/`parseEffectKind` 辅助函数）。
- 新增 `struct EffectParameter { std::string name; double value = 0.0; bool operator==(const EffectParameter&) const = default; };` 与 `struct Effect { std::string id; EffectKind kind = EffectKind::Eq; bool enabled = true; std::vector<EffectParameter> parameters; bool operator==(const Effect&) const = default; };`。
- `IdKind` 增加 `Effect = 'f'`（与 `t`/`c`/`n`/`e`/`a`/`m`/`s` 共享全局 `nextId` 与序号唯一性）。
- `Track` 在 `automation` 之后追加 `std::vector<Effect> effects;`（带默认值，既有聚合初始化继续合法；结构体字段位置与 JSON 键序无关，JSON 键序见 15.4）。`Track.effects` 的数组顺序就是插入链顺序（第 0 个最先处理），**不**做规范排序；`sortProject` 不动 `effects`。
- 每种 `kind` 恰好有一组固定的命名参数（名称、默认值、范围见 15.2）：`validateProject` 要求 `parameters` 按 `name` 字符串字典序严格升序（不允许重复、不允许缺、不允许多），每个 `value` 有限且在其范围内。`enabled` 为 false 表示该效果在链中旁路。
- 理由：效果参数随效果种类变化，用「参数名 + 数值」的定长表明确定义每种效果，命令（`set_effect_param` 一次改一个参数）、查询、JSON 结构与校验都只需一套逻辑；将来加新效果只加一行参数表。`Track.effects` 作为有序数组直接表达插入链，不需要额外的顺序字段。参数表要求完整（不省略默认值）让快照与 JSON 文本唯一、可逐字符比较。
- 被否方案：每种效果一个独立结构体 + `std::variant`（`Track.effects`、命令、查询、JSON 全部要按类型分支，且 `std::variant` 让参数默认值与校验散落）；JSON 里参数是 `kind` 相关的固定键对象（每种效果的解析与键序单独定义，扩展新效果要改解析器）；参数用「名字→值」的 JSON 对象无序（nlohmann 的 object 无序，规范文本需要固定键序，还是得定义一张表）。

## 决策 3：`daw.project` 升到 schema v5；Track 增加 `effects` 数组（总是写出）；v1–v4 自动迁移到 v5

- `daw.project` `version` 从 4 升为 5（`kProjectVersion = 5`、`ProjectJson::kVersion = 5`）。
- v5 相对 v4 只有一处变化：Track 对象在 `instrument` 与 `clips` 之间增加 `effects` 数组；元素键序 `id`、`kind`、`enabled`、`parameters`，`parameters` 元素键序 `name`、`value`，数组按 `name` 字典序排好；空数组写作 `"effects": [],`（与 `clips` 空数组写法一致）。顶层字段顺序不变（`audioSources` 仍在 `markers` 与 `tracks` 之间）。
- 解析：v5 的 Track 解析 `effects`（可省略，等价空数组；存在时必须是数组、元素必须是对象，元素字段 `id`/`kind`/`enabled`/`parameters` 必填；`id` 字符串、`kind` 必须是字符串且为 `"eq"`/`"compressor"`/`"delay"`/`"reverb"`（非字符串报 `kind must be a string`，未知字符串报 `kind is not a known effect kind: <kind>`）、`enabled` 布尔、`parameters` 数组元素为 `{name, value}` 对象，`value` 有限数；未知字段忽略；`validateProject` 校验参数集合、顺序、范围与 ID）；v4 及更早版本的 Track 解析**不**解析 `effects`（按旧规则的未知字段丢弃，迁移后 `effects` 为空）；全部读入后调用一次 `validateProject`（沿用 v0.8.0 的推迟校验方式：v1–v4 的解析各自不校验、由外层统一校验一次）。
- 加载器分支：版本 5 → `parseV5`（`sourceVersion = 5`）；版本 4 → `parseV4`（Track 无 `effects`，`sourceVersion = 4`）；版本 3/2/1 → 既有迁移链，`sourceVersion = 3/2/1`；其他 → `unsupported version N`。只写 v5。
- `LoadResult::sourceVersion` 仍为读入的 `version`（1..5）；CLI 迁移提示 `note: migrated project from version <源版本> to version 5`。
- 理由：Track 增加一个带类型的对象数组（每项有稳定 ID 与参数表），v4 无法无损表达；沿用 v0.2.0/v0.7.0/v0.8.0 已确立的方式：读旧版本自动迁移、只写当前版本、CLI 提示。`effects` 总是写出（空时 `[]`）让文本唯一、可逐字符断言。
- 被否方案：不加 schema 版本、把 `effects` 塞进未知字段（旧加载器静默丢弃效果，不可接受）；把效果放在 `Project` 顶层全局表再由 Track 引用（效果顺序与归属都变成间接关系，且 Track JSON 查询要跨表 join；每轨插入链本来就是 Track 的属性）。

## 决策 4：效果链位于轨道（post-fader）混音之后、master 求和之前；无效果工程逐字节不变

- 渲染顺序（`Renderer` 每采样点）：既有 ①事件 → ②通道增益平滑 → ③轨道当前增益 → ④voice 池 → ⑤音频 clip → ⑥按 `trackIndex` 累加得到每条轨道的 `(trackLeft_[t], trackRight_[t])`（已含轨道静态/automation 的 gain/pan 与通道增益）之后，**新增** ⑦ 对每条轨道按 `trackIndex` 升序把 `(L, R)` 依次通过该轨 `effects` 链（链顺序即数组顺序；`enabled == false` 的效果旁路），得到该轨的 `(L', R')` → ⑧ 按 `trackIndex` 升序求和写出 master。效果不额外乘任何增益（轨道增益、声像、通道增益都已在链之前生效）；`audible == false` 的轨道其 `(L, R)` 为 0，链输出仍按 0 处理（效果状态仍会以 0 输入推进）。
- 无效果（`effects` 为空）的轨道做恒等变换（直接取 `(L, R)`），因此不含效果的工程与 v0.8.0 逐字节一致；既有 `RenderTrack`/`Renderer` 校验与此路径不变。
- master 没有效果链（随总线/返回一起在 v0.10.0 设计）。
- 理由：既有代码已经按轨道累加完 `trackLeft_`/`trackRight_` 再求和，在求和之前对每条轨道的立体声对应用效果链是改动最小的位置；post-fader 让效果作用于最终轨道信号（延迟/混响的湿声包含声像与音量），与常见 DAW 的插入链位置一致；muted 轨道输入为 0 时效果状态只会输出 0 的线性系统（延迟/混响的零状态保持零、EQ/压缩的零输入保持零/单位增益），不会影响其他轨道。
- 被否方案：pre-fader 插入（效果输出还要再乘轨道增益/声像，且要和 channelGain 的相对顺序再定规则，测试更难读懂）；按效果类型分到不同阶段（模型上无法表达跨类型的链顺序）。

## 决策 5：四个内置效果的 DSP 按 15.3 的精确公式实现（零延迟）；状态在 `prepare` 初始化、`locate` 复位；尾音不延长 `totalFrames`

- 四个效果都不引入延迟（零延迟），`EQ` 为 RBJ biquad 三频段（低架 120 Hz、峰值、高架 6000 Hz；`gainDb == 0` 的段为精确恒等段，避免直接 I 型递推的浮点尾数误差）；`compressor` 为 `max(|L|, |R|)` 峰值检测 + dB 域起音/释放一阶平滑 + 补偿增益；`delay` 为每声道环形缓冲（`feedback` 与 `mix`）；`reverb` 为 Freeverb 风格：每声道 4 个并联 comb + 2 个串联 allpass（右声道按立体声扩散偏移；allpass 输出 `out = −in + bufout` 有输入直通项）。参数、默认值、范围与公式见 15.2/15.3；所有系数与缓冲长度在 `prepare` 中按 `sampleRate` 预计算/预分配（环形缓冲按 `delayMs` 上限 2000 ms 预分配），`renderBlock` 不分配、不加锁、不做 I/O、不抛异常。
- 状态的初值与复位：`prepare` 把全部效果状态置为初值（EQ biquad 历史 0、压缩器 `gainDb = 0`（0 dB 衰减；`makeupGainDb` 只计入输出增益）、延迟/混响缓冲全 0、写指针 0）；`locate(frame)` 与 `prepare` 一样把全部效果状态复位到初值（不追尾音、不重建缓冲内容），清空声部池的既有语义不变；`PlaybackSession::updateSnapshot` 切换时新程序从 `locate(position)` 开始，效果状态同样从初值开始。
- 尾音：效果的延迟/混响尾音**不**延长 `totalFrames`；`totalFrames` 规则与 v0.8.0 相同，效果输出在 `totalFrames` 处被截断。模型里没有「尾音长度」字段（需要时留到后续版本增加效果参数或全局尾音设置）。
- 效果参数不支持 automation（`AutomationLane.parameter` 仍只允许 `gain`/`pan`）；参数在 `prepare` 时确定，渲染期间不变。
- 理由：零延迟、无参数自动化、不延长总帧数让效果只是「每采样点确定性的逐声道状态机」，与既有 `Renderer` 的确定性（块大小无关、同输入两次渲染逐字节一致）和 `locate` 语义（清状态、立即截断）一致；每个效果单独给出公式与参数范围，测试可以用手算值与块大小无关/`locate` 复位断言。尾音延长需要定义每个效果的尾音长度、与 `totalFrames`、`PlaybackSession` 的循环终点交互，超出 v0.9.0 范围。
- 被否方案：效果带延迟（延迟补偿不在 v0.9.0，会引入未补偿的平行路径）；支持参数 automation（要扩展 `AutomationLane.parameter` 的枚举与快照、automation 曲线对效果参数的求值，与「效果链」一起做范围过大）；按效果类型给固定尾音长度（模型没有字段，写死魔法数）。

## 决策 6：`Renderer::prepare` 与 `buildRenderSnapshot` 双层校验；效果只拷贝进快照、不引用 `Project`

- `buildRenderSnapshot` 把 `track.effects` 拷贝进 `RenderTrack.effects`（`std::vector<core::Effect>`，末尾字段），并按 15.2 的同一套规则校验（未校验工程也防御：参数集合/顺序/有限性/范围不符抛 `std::invalid_argument("render snapshot: effect '<id>' ...")`）。`Renderer::prepare` 对快照里的 `effects` 再校验一次（手构快照），失败保留旧的 prepared 状态。
- 理由：与 v0.8.0 的音频数据一致：快照构建做一次、`prepare` 再防御一次手构快照；引擎只读快照（红线 2）。

## 决策 7：命令与查询的最小面；不改 `show`/`session` 行协议；既有测试更新范围限定在 schema v5 与 Track JSON

- 5 个新命令（`add_effect`/`remove_effect`/`set_effect_enabled`/`set_effect_param`/`move_effect`）加进命令 JSON 成为 47 个 op；`CommandResult` 增加 `affectedEffects`（放在 `affectedAudioSources` 之后、`createdIds` 之前）；`remove_track` 把被删轨道上的效果计入 `affectedEffects`；`add_track` 不带 effects（新轨 `effects` 为空，加效果走 `add_effect`）。
- 不新增查询 op：`QueryJson::track`/`tracks` 与 `daw.query` 的 `get_track`/`list_tracks` 已返回完整 Track 对象，Track JSON 的键序增加 `effects`（放在 `instrument` 之后、`clips` 之前）；`summary`/`showLine`/`get_project_summary` 不加效果计数；`session` 行协议与 `help` 文本不变。
- 既有测试只允许因 schema v5（版本号、迁移提示、`sourceVersion`）、Track JSON 增加 `effects`、未知版本 5→6 而更新的断言（清单见 FR-4）；其他既有断言不改。
- 理由：Track 对象已经在查询里完整输出，效果随 Track 走不需要新 op；`show` 行与 `session` 协议是 v0.5 冻结的输出形状，不为效果改动；schema 升级必然影响版本号与文本断言，范围限定便于评审。
- 被否方案：新增 `list_effects`/`get_effect` 查询 op（与 Track 输出重复）；给 `show`/`summary` 加效果计数（破坏冻结输出）；把 `effects` 放到 Track JSON 末尾（与文档字段顺序不一致；放在 `instrument` 后与 `formatProject` 一致）。

## 影响

- 文档：`docs/requirements.md` 增加 v0.9.0 节；`docs/data-models.md` 增加第 15 节（15.0 对第 8/9/13/14 节的修订）；`docs/backlog.md` 增加 v0.9.0 表（R-1..R-5）；`docs/roadmap.md` 阶段 7 与当前状态；`CLAUDE.md` 当前状态；`README.md` 当前版本与 ADR-0008 链接。
- 代码：`core` 的 `document.hpp`/`document.cpp`（`EffectKind`/`EffectParameter`/`Effect`、`IdKind::Effect`、`Track.effects`、参数表常量与校验）、`commands.hpp`/`commands.cpp`（5 个命令、`affectedEffects`、`remove_track` 计数）；`io` 的 `project_json.hpp`/`project_json.cpp`（v5、迁移、`writeEffect`/`parseEffect`）、`command_json.cpp`（5 个 op，共 47 个）、`query_json.cpp`（Track 输出 `effects`）；`engine` 的 `render_snapshot.hpp`/`render_snapshot.cpp`（`RenderTrack.effects`、构建校验）、新 `engine/include/daw/engine/effects.hpp` 与 `engine/src/effects.cpp`（4 个效果的参数结构与逐采样点处理）、`renderer.cpp`（`prepare` 预计算/预分配、`locate` 复位、每采样点轨道效果链）。
- 测试：新增 `tests/core/effect_test.cpp`、`tests/io/project_json_v5_test.cpp`、`tests/engine/render_snapshot_effects_test.cpp`、`tests/engine/renderer_effects_test.cpp`；更新 `project_json_test`/`project_json_v3_test`/`project_json_v4_test`/`roundtrip_test`/`roundtrip_migration_test`/`query_json_test`/`command_json_test`/`cli_test`/`acceptance_test` 的 schema 版本、迁移提示与 Track 文本断言；验收套件更新到 v0.9.0。
