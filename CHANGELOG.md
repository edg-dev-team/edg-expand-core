# 更新日志（Changelog）

本文件记录 `edg-expand-core` 的主要版本变更，遵循 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/) 与 [语义化版本（SemVer）](https://semver.org/lang/zh-CN/)。

## [Unreleased]

## [1.0.0] - 2026-12-27

### Added
- 一体化模块化原生 Anvil 插件架构（单 DLL `edg_expand_core.dll`），基于 Anvil `[[modules]]` 整合全部 10 大内置模块：
  - `edg_mod_patcher`：键级 Clausewitz AST 补丁与内存 STORE-ZIP 挂载；
  - `edg_special_units`：独立实例级特殊兵种框架；
  - `edg_script_ext`：定点数公式、跨作用域变量、参数化焚掠、动态修正/Flag 与部队操作等 12 个原生脚本原语；
  - `edg_power_rules`：外交关系维护与月度君主点数规则引擎；
  - `edg_map_modes`：只读核心地图、特有修正与建筑、提升发展度次数地图模式；
  - `edg_engine_fixes`：非玩法重复本地化 `_alloca` 栈溢出闪退修复；
  - `edg_vanilla_fixes`：`common/peace_treaties` 多条约读取与 `common/government_mechanics` Pass 1 括号修复；
  - `edg_building_actions`：原生建筑生命周期 `on_actions` 事件总线与 `edg_action_building` 触发器；
  - `edg_dynamic_flags`：只读原生触发器动态国家旗帜引擎与革命旗覆盖；
  - `edg_macro_actions`：数据驱动 D3D9 Dear ImGui 省份宏编辑器、批量分配器与大地图左键刷省。
- 统一外置插件 UI 多语言体系 `i18n/{en,zh-Hans}.toml` 与构建期校验器 `tools/gen_i18n_header.py`。
- 全套纯 C++20 单元测试（`tests/run_all_tests.py`，共 10 个测试套件）与 SHA-256 摘要符号表（284 项，零原始游戏字节）。
- 开源与多人协作基础设施：`CONTRIBUTING.md`、`SECURITY.md`、`THIRD_PARTY_NOTICES.md`、`CODE_OF_CONDUCT.md`、`AGENTS.md`、`.gitattributes`、`.editorconfig`、`.clang-format`、`CMakePresets.json`（VS2022 + Ninja 双预设与 `check` 目标）、`tools/check_repo_hygiene.py`、`tools/package_release.py`（严格白名单 Release 打包与 `SHA256SUMS.txt` 生成）及 GitHub Issue/PR 模板与 CI/Release 工作流。

### Fixed
- 修复 `src/modules/edg_script_ext/effect_add_value_from_var.hpp` 调试日志路径中 `target_display_name` 遗留旧参数签名导致的编译错误。

### Changed
- 统一版权与作者署名口径为 `EDG Expand Contributors`；补全 `plugin.toml` 的 `repository`、`issues` 与全 10 模块完整描述，同步更新 `translations/zh-Hans.toml`。
- 在 `CMakeLists.txt` 中增加 `-DANVIL_SDK_DIR` / `ANVIL_SDK_DIR` 快捷配置、离线 1.29+ SDK 能力预检，以及基于依赖 stamp 的 `i18n/*.toml`、`LICENSE`、`THIRD_PARTY_NOTICES.md` 自动暂存。
- 清理文档中的旧工作区路径，统一收口构建、验收与 Release 打包准则至 `README.md`、`CONTRIBUTING.md` 与 `docs/DEVELOPMENT_CONVENTIONS.md`。
