# AI 编码助手协作约定（AGENTS.md）

本文件面向参与 `edg-expand-core` 开发的 AI 编码助手与人类协作者，汇总必须遵守的工程与合规硬红线。修改源码前请先阅读 [docs/DEVELOPMENT_CONVENTIONS.md](docs/DEVELOPMENT_CONVENTIONS.md) 与 [CONTRIBUTING.md](CONTRIBUTING.md)。

## 1. 架构与防重复造轮子

- **按引擎机制域落位**：全部 10 个内置模块位于 `src/modules/<domain>/`，共享底座位于 `src/core/`；不新建独立插件，不因共用 `CEffect` 入口而跨模块乱合。
- **Rule of Two 下沉**：通用工具、布局偏移或桥接逻辑即将在第 2 个模块出现时，先提炼到 `src/core/`。
- **单一 Hook 真源**：
  - 自定义 `CEffect` 必须走 `src/core/effect_engine.hpp`；
  - 自定义 `CTrigger` 必须走 `src/core/trigger_engine.hpp`；
  - 自定义 `on_actions` 必须走 `src/core/on_action_engine.hpp`；
  - 通用偏移必须登记在 `src/core/game_layout.hpp/.cpp`，禁止模块内重复 `host.value(...)`。

## 2. 游戏代码、符号与安全红线

- **零原始游戏字节**：本仓库不包含 `eu4.exe` 的任何机器码字节；严禁提交含 `bytes =` 的 `symbols.toml`，提交前必须用 Anvil SDK `tools/symbols-to-digest.py` 转为 `sha256` + `size` + `is` 并刷新 `symbols.lock`。
- **游戏符号命名边界**：本仓库不收录来自 `eu4.exe` 调试符号（debug symbols）的名称；引用游戏内部函数、类与字段时，除 `eu4.exe` 自身公开输出（RTTI、日志或断言文本）外，一律按地址与功能语义命名。
- **只读模块边界**：`affects_gameplay = false` 的模块（`edg_map_modes`、`edg_engine_fixes`、`edg_dynamic_flags`）严禁写入游戏仿真状态。
- **零外部代码加载**：严禁加载插件目录外可执行代码或脚本字节码；Mod 侧读取的 `.txt`/`.tga`/`.dds`/`.toml` 一律按不可信输入做边界检查。

## 3. MSVC / C++20 / 本地化硬规则

- **SEH 隔离**：MSVC 下禁止在含 C++ 可展开对象或 `try/catch` 的函数中写 `__try/__except`，防御性内存访问必须抽离为纯 POD 叶子函数（优先复用 `src/core/game_bridge.hpp`）。
- **跨 CRT 堆安全**：操作 EU4 内部 `std::string` 必须走 `edg::core::GameString`。
- **色码单字节**：`/utf-8` 下写入 EU4 原生文本的色码必须写 `"\xA7Y"` 等单字节转义，严禁字面 `"§Y"`。
- **触发器 PostRead 与 WndProc 重入**：凡经 `anvil-script.triggers` 动态编译的触发器必须补跑 `edg::core::post_read_compiled_trigger_seh(out)`；`WndProc` 调 ImGui 必须持 `std::recursive_mutex` + `thread_local` 重入守卫。
- **三套本地化分域**：
  - `translations/*.toml` 仅放 `plugin.toml` / `settings.toml` 译文；
  - 模块 UI 文案统一放入 `i18n/{en,zh-Hans}.toml` 并成对保持占位符一致（源码禁硬编码 UI 文案）；
  - EU4 原生文本通道必须走 `edg::core::lookup_game_ui_text` / `format_game_ui_text`。

## 4. 提交前必跑验证

```bash
py -3 tools/check_repo_hygiene.py
py -3 tests/run_all_tests.py
```

若本机已配置离线 Anvil SDK，请同时运行：

```bash
cmake --preset release -DFETCHCONTENT_SOURCE_DIR_ANVIL_SDK="<path/to/anvil-sdk>" -DEU4_EXE="<path/to/eu4.exe>"
cmake --build build --config Release --parallel
cmake --build build --config Release --target edg_expand_core-check
```
