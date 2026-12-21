# Daw-Core 开发约束

本文件是项目的长期约束；与 `docs/` 下文档冲突时，先改文档、再改实践。

## 开发流程

项目按阶段推进，每个阶段结束需要项目负责人确认后才能进入下一阶段：

1. 阶段 0 立项：仓库、规则、目录骨架、构建与 CI —— 产物：本文件、README、CMake 骨架、CI workflow
2. 阶段 1 需求：需求文档、backlog（带优先级与验收标准） —— 产物：`docs/requirements.md`、issue 列表
3. 阶段 2 设计：架构、接口、数据模型、关键取舍 —— 产物：`docs/architecture.md`、`docs/adr/*`
4. 阶段 3 迭代实现：每个 issue 走一个完整闭环（分支 → 测试 → 实现 → PR → 评审 → 合并）
5. 阶段 4 发布：版本 tag、CHANGELOG、release note
6. 阶段 5 复盘：更新文档与流程，进入下一轮

迭代实现阶段的单个 issue 流程：

1. 从 backlog 取一个有验收标准的 issue
2. 开分支 `feature/<slug>`（修复用 `fix/<slug>`）
3. 先写测试（红）→ 实现（绿）→ 重构
4. 本地跑构建与测试
5. 提交 PR，写明做了什么、怎么验证、影响哪些文档
6. 评审（`/code-review` 或对照 checklist 自查）
7. 更新 `CLAUDE.md` 当前状态与 `CHANGELOG.md`
8. 合并到 `main`，删除分支

Definition of Done：验收标准满足、测试覆盖、构建与测试全过、文档同步、工作区干净、CI 绿。

## 架构红线（MUST）

1. **唯一权威状态**：`Document` 是音乐数据的唯一权威来源。所有修改必须经过 `Editor` 的命令接口；禁止绕过命令直接改文档对象。
2. **引擎只读**：`Engine` 只读取不可变的 `RenderSnapshot`，绝不写 `Document`。
3. **实时线程纪律**：render 路径禁止内存分配、加锁、文件 I/O、异常、阻塞式日志和等待；使用固定容量结构。
4. **时间单位**：文档内所有位置用整数 tick（PPQ 默认 960）。秒、样本只出现在 engine 的调度边界；不得在文档或命令中混用。
5. **平台无关 core**：`core/` 不依赖 JUCE、Android、操作系统 API、UI 框架。
6. **I/O 在边界**：文件解析与写出只允许出现在 `io/`；engine 不碰文件系统。
7. **统一入口**：UI、脚本、agent 都必须走同一套命令/查询接口；禁止通过模拟鼠标、键盘或直接改文档来操作。
8. **线程边界**：控制线程、音频线程、工作线程之间不共享可变对象；跨线程只通过快照、原子量、环形缓冲或只读消息。
9. **依赖方向**：`engine`/`io` → `core`；`cli` → core/engine/io/platform；`platform` 只依赖标准库和 OS API，不依赖 core/engine/io；不得反向依赖。
10. **新依赖**：引入任何新依赖必须先说明用途、许可证和替代方案，得到确认后再加入。

## 目录约定

- 公开头文件放在 `<module>/include/daw/<module>/`；实现放在 `<module>/src/`。
- 新增模块目录前必须先更新本文件与架构文档；`ui/`、`gateway/` 等未来模块暂不创建。
- `.gitkeep` 只用于保留空目录；目录出现真实文件后删除对应 `.gitkeep`。
- 测试文件按被测模块镜像放置，例如 `tests/core/time_test.cpp`。
- 文档中文；代码标识符英文；代码注释解释 why，不写无信息量的注释。

## 命名与代码风格

- C++20；命名空间 `daw::core`、`daw::engine`、`daw::io`。
- 类型 `UpperCamelCase`；函数 `lowerCamelCase`；成员变量尾部下划线；文件名 `snake_case`。
- 避免 GCC 专有扩展，保证以后 Clang/NDK 能编译。
- 代码优先直白、可测试；不使用炫技模板；不提前优化。
- 依赖最小化；当前计划只允许 `doctest` 与 `nlohmann/json`（实际引入前先走“新依赖”确认）。

## 构建与验证

- 配置：`cmake --preset dev`
- 构建：`cmake --build --preset dev`
- 测试：`ctest --preset dev`
- 当前环境：CMake 4.4.4、Ninja 1.13.2、GCC 16.2（MinGW-w64 UCRT）。可执行文件静态链接 libstdc++/libgcc，避免 PATH 中其他 MinGW runtime 冲突。
- 规则：没有通过构建与测试的修改不算完成；不得通过注释错误或绕过测试让构建变绿。

## 变更规则

- 架构或边界变化：先改 `docs/architecture.md`，再改代码。
- 命令/查询接口变化：先改接口文档，再改实现。
- 大改动先给方案，确认后再动手。
- 模块实施顺序由项目负责人决定；不得自行按某个顺序批量生成模块。
- 删除文件/目录、改写 git 历史、推送远端、修改密钥/CI 等操作，先询问。
- 提交信息写清动机，一个提交只做一件事；主干 `main` 只通过 PR 合入。
- PR 标题和描述用中文写；commit message 保持英文。

## 版本

- 语义化版本（`MAJOR.MINOR.PATCH`），第一阶段目标是 `v0.1.0`。
- 每次发布打 tag 并更新 `CHANGELOG.md`。

## 当前状态

- 2026-12-21：v0.1.0 MIDI ↔ JSON 双向转换完成。
  - `daw_core`：Project / Track / Note / ControlEvent / 时间线模型与规范排序
  - `daw_io`：SMF 解析、MIDI → Project 导入（含 ImportReport）、Project → SMF 导出（含 ExportReport）、project.json 读写
  - `daw_cli`：`midi2json`、`json2midi`
  - `daw_tests`：53 个测试覆盖 core / smf reader / importer / json / exporter / cli / 往返
- 尚未实现：编辑命令与 undo、Clip、离线渲染/WAV、实时播放、Android/Oboe、UI。
