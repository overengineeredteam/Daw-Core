# Daw-Core

平台无关的 DAW 核心，C++20。长期目标是 Android 优先的完整 DAW；当前只做核心库，UI 与平台壳延后。

本项目按完整软件开发流程（立项 → 需求 → 设计 → 迭代实现 → 发布 → 复盘）推进，每个阶段有明确的产物与确认点。详细规则见 [CLAUDE.md](CLAUDE.md)。

## 当前阶段

- 阶段 0（立项）：仓库初始化与开发约束 —— 进行中

## 目录

```
docs/            需求、架构、ADR、接口文档
core/            daw_core：时间/速度、文档模型、编辑器、查询
engine/          daw_engine：快照、调度、乐器、混音、渲染、播放
io/              daw_io：SMF、工程 JSON、WAV
platform/        daw_platform：音频设备、平台生命周期
cli/             daw_cli：开发期命令行驱动
tests/           与模块镜像的测试
testdata/        MIDI 语料与 golden 结果
third_party/     固定版本第三方源码
```

## 构建与测试

```bash
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

## 文档

- 需求：待阶段 1 编写
- 架构：待阶段 2 编写
- 开发约束：[CLAUDE.md](CLAUDE.md)
