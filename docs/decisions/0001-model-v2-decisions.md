# ADR-0001：模型 v2 的关键决策

- 状态：提议（2026-12-22，待 PR 评审后确认）
- 背景：`docs/roadmap.md` 第 0 阶段（v0.2.0“模型地基”）需要把 v0.1.0 的转换用模型升级为可编辑的权威文档。

## 决策 1：Clip 内事件使用相对 tick，automation 使用绝对 tick

- `Note.startTick`、`ControlEvent.tick` 相对所在 `Clip.startTick`；`Note.durationTicks` 是时长，不随 Clip 平移。
- `Clip.startTick`、`TempoEvent.tick`、`TimeSignatureEvent.tick`、`KeySignatureEvent.tick`、`AutomationPoint.tick` 是绝对工程 tick。

理由：
- 移动 Clip 只改 `Clip.startTick`，不遍历事件；复制 Clip 天然独立；播放窗口裁剪只需改 `lengthTicks`；为后续音频 Clip 的“源引用 + 偏移 + 窗口”模型铺路。
- automation lane 挂在 Track 上、跨 Clip，用绝对 tick 更自然。

被否方案：全部绝对 tick（移动 Clip 要批量改写事件，且音频 Clip 阶段还要再次迁移）；强类型 `BeatPosition` / `TimePosition`（会给整个 C++ 接口带来模板化噪音，以命名 + 测试 + 文档纪律代替）。

附带决定：
- 一个 Track 可有多个 Clip；v2 不禁止时间重叠（重叠的播放语义由 engine 阶段定义）。
- 导入器（MIDI）仍为每条 Track 生成一个 Clip。

## 决策 2：稳定 ID 为字符串，全局 `nextId` 递增

- 格式：前缀 + 序号；Track `t`、Clip `c`、Note `n`、ControlEvent `e`、AutomationLane `a`。例如第一个生成的轨道是 `t1`，第二个对象（不论类型）的序号是 2，依此类推。
- 序号来自 `Project.nextId`，每生成一个 ID 后自增；全工程所有对象序号不重复（`t1`、`c2`、`n3`…）。
- 加载时校验：ID 非空、全工程唯一、`nextId` 大于所有已有序号；不满足即报错（不静默修正）。
- 删除对象不回收序号；undo 恢复对象时保持原 ID。
- 撤销不使 `nextId` 回退：`nextId` 单调递增，不随快照回退。

理由：可读、JSON 稳定、命令/查询接口直观；全局序号使跨类型唯一性校验只需检查序号集合（仍需校验格式与类型前缀匹配）。

被否方案：整数 ID（可读性差）、UUID（过长、单文件工程无收益）、每类型独立计数（校验更复杂）、无 ID 用索引（编辑后失效）。

## 决策 3：快照式事务 undo/redo

- `Editor` 持有 `Project`、`version`（`uint64`）、undo/redo 栈。
- 一次 `executeBatch(commands)` = 一个事务 = 一步 undo。事务开始前拷贝整棵 `Project` 作为快照；任何命令校验失败则整批回滚，不 push undo。
- undo = 恢复上一快照；redo = 恢复下一快照。每次成功事务、undo、redo 都使 `version` 加一。
- 命令携带 `baseVersion`；不等于当前 `version` 时拒绝。
- undo 栈默认上限 100 步（可配置）。
- 走带/播放状态不进 undo 栈；查询只读。

理由：正确性天然（任意命令组合都能撤销，不需为每个命令写逆操作）、实现简单、测试容易；v2 规模下整树拷贝成本可接受。

被否方案：逆操作式（每个命令写两遍逻辑，组合易错）；命令日志重放（依赖确定性、慢）；JSON 序列化快照（更慢更大，留待需要持久化撤销历史时再考虑）。

## 决策 4：tempo 只做分段常量，换算工具在 core

- `TempoEvent = { tick, microsecondsPerQuarter }`，有效区间 `[tick_i, tick_{i+1})`，不做线性/指数渐变。
- `core` 提供 `TempoMap` 工具：由 `Project.tempoMap` 构造，提供 `secondsForTick`、`tickForSeconds`、`framesForTick`、`framesPerTick` 等换算；用 `long double` 累加避免漂移。
- 类型上用 `using Tick = std::int64_t; using Frame = std::uint64_t;` 别名，不做强类型包装。

理由：与 MIDI `0x51` 语义一致；换算简单、调度简单；渐变 tempo 属于后续版本，需要时以 v2→v3 迁移加入（不加预留字段）。

## 决策 5：读 v1 自动迁移到 v2，只写 v2

- `daw.project` 的 `version` 升为 `2`。加载器：
  - `version == 2`：严格校验；
  - `version == 1`：迁移为 v2 后返回（并在加载结果中标记已迁移）；
  - 其他：报错。
- 迁移规则（v1 → v2）：
  - 每条 Track 生成一个 Clip：`clip.startTick = min(该轨所有 Note 的 startTick 与 ControlEvent 的 tick)`；事件改为相对 tick（`absolute - clip.startTick`）；`clip.lengthTicks = max(所有事件结束 tick) - clip.startTick`（若为 0 则取 1）。
  - 分配 ID：按轨道顺序生成；`nextId` 设为最大序号 + 1。
  - 补默认值：`gain=1.0, pan=0.0, mute=false, solo=false, route="master", instrument={id:"builtin.synth", preset:"default"}, automation=[]`。
  - 时间线、`keySignatures` 原样保留。
  - 迁移后 `notes`、`controlEvents` 按规范顺序排序。
- 只写 v2；CLI 在迁移时提示。
- 导出 SMF 时把 Clip 相对 tick 还原为绝对 tick。

被否方案：不支持 v1（破坏刚发布的格式，违背数据不可丢）；v1/v2 双写（维护成本高）。

## 影响

- 文档：`docs/data-models.md` 增加 v2 模型与迁移规则；`docs/requirements.md` 增加 v0.2.0 需求；`docs/backlog.md` 更新任务。
- 代码：`core` 的 `document.hpp` 扩展 v2 结构、ID、`TempoMap`、`Editor`；`io` 的 `project_json` 升级 v2 并实现迁移与写出；`cli` 新增编辑/查询入口。
- 现有 v0.1.0 测试与 `鸟之诗.mid` 往返需要适配 v2（更新期望）。
