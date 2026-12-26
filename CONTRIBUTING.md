# 参与贡献（Contributing to `edg-expand-core`）

欢迎为 **`edg-expand-core`** 提交 Bug 修复、新模块能力、单元测试、文档与多语言翻译！改动源码前，请同时阅读 [docs/DEVELOPMENT_CONVENTIONS.md](docs/DEVELOPMENT_CONVENTIONS.md)。

---

## 一、分支模型与 PR 流程

- **主干分支**：`master` 为受保护分支，禁止直接推送；所有变更统一通过 Pull Request 合入，并采用 **Squash Merge**。
- **工作分支命名**：从最新 `master` 切出短期分支（外部贡献者请先 Fork）：
  - 新功能：`feat/<module>-<topic>`（如 `feat/edg_macro_actions-filter-preset`）
  - 问题修复：`fix/<module>-<topic>`（如 `fix/core-trigger-postread`）
  - 文档/工程：`docs/<topic>`、`chore/<topic>`、`test/<topic>`
- **PR 标题规范（Conventional Commits）**：
  - 格式：`<type>(<optional scope>): <简短概括>`（末尾不加句号）
  - 允许类型：`feat`、`fix`、`perf`、`refactor`、`docs`、`test`、`build`、`ci`、`chore`、`revert`
  - 推荐 `scope`：`core`、`i18n`、`symbols`、`ci` 或 10 个内置模块 ID（如 `edg_script_ext`、`edg_macro_actions`）。
  - 示例：`feat(edg_macro_actions): 支持按宗教列排序`、`fix(core): run child CTrigger::PostRead after trigger compilation`

---

## 二、离线 Anvil SDK 构建与本地校验

本仓库依赖 Anvil API 2 及 1.29 阶段扩展（`[[modules]]`、`ANVIL_SCRIPT_TRIGGERS`、`anvil-map`、`anvil-overlay`、`AnvilHost::unsubscribe`）。在 Anvil 上游发布对应正式版 SDK 归档前，请采用**离线 SDK 构法**（详见 [docs/DEVELOPMENT_CONVENTIONS.md](docs/DEVELOPMENT_CONVENTIONS.md) 第五节）：

1. 从 [happy-dwarf-team/anvil](https://github.com/happy-dwarf-team/anvil) 构建或获取包含 `cmake/`、`include/`、`bin/anvil.exe` 的离线 Anvil SDK 目录（可通过 `-DANVIL_SDK_DIR=<path>`、环境变量 `ANVIL_SDK_DIR` 或 `-DFETCHCONTENT_SOURCE_DIR_ANVIL_SDK=<path>` 传入）。
2. 运行仓库合规检查与纯 C++20 单元测试（**无需** SDK 或 `eu4.exe`）：
   ```bash
   py -3 tools/check_repo_hygiene.py
   py -3 tests/run_all_tests.py
   ```
3. 使用 [CMakePresets.json](CMakePresets.json) 配置、编译并运行 `check` 与白名单打包预检（Ninja 环境可使用 `release-ninja` / `check-ninja`）：
   ```bash
   cmake --preset release \
     -DANVIL_SDK_DIR="<path/to/anvil-sdk>" \
     -DEU4_EXE="<path/to/Europa Universalis IV/eu4.exe>"
   cmake --build --preset release --parallel
   cmake --build --preset check
   py -3 tools/package_release.py --dry-run
   ```
4. 本机实机测试后，在 PR 描述中如实标注**验证三态**（单元测试 / 离线编译与 `anvil check` / 进游戏实机验证）。

---

## 三、核心开发与合规红线（Review 一票否决项）

1. **游戏代码与符号边界（Game Code and Names）**
   - 本仓库不包含 `eu4.exe` 的任何代码或机器码字节。
   - 在 `symbols.toml` 新增/修改符号时，开发期可临时使用 `bytes = "..."`，但**提交前必须**运行 Anvil SDK 自带的 `tools/symbols-to-digest.py` 转为 `sha256` + `size` + `is = ...`，并运行 `edg_expand_core-check` 刷新并**同 PR 提交** `symbols.lock`。
   - 本仓库不收录来自 `eu4.exe` 调试符号（debug symbols）的名称；对游戏内部函数、类与字段，除 `eu4.exe` 自身公开输出（RTTI、日志或断言文本）外，一律按地址与功能语义命名。
2. **严禁重复造轮子与越界改动**
   - 新增能力按引擎机制域落位，不新建独立插件；跨 2 个模块复用的能力先下沉至 `src/core/`。
   - 自定义 `CEffect` / `CTrigger` / `on_actions` 必须统一走 `core::EffectEngine` / `core::TriggerEngine` / `core::OnActionEngine`，禁止模块私自重复 Hook。
   - 通用偏移必须写入 `src/core/game_layout.hpp/.cpp` 唯一真源。
   - `affects_gameplay = false` 的只读/稳定性模块严禁写入游戏仿真状态。
3. **底层安全与本地化规范**
   - 严格遵守 SEH 纯 POD 叶子隔离、跨 CRT 堆 `GameString`、色码单字节 `\xA7`、动态编译触发器补跑 `post_read_compiled_trigger_seh`、`WndProc` 递归锁重入守卫与 `ANVIL_EVENT_SUSPENDED/RESUMED` 挂起响应。
   - 插件 UI 文案统一写在 `i18n/en.toml` 与 `i18n/zh-Hans.toml`（保持键与 `{占位符}` 成对一致），禁止源码硬编码 UI 中文/双语串，也禁止将模块 UI 文案塞入 `translations/*.toml`。
   - 新增算法、解析器或状态机必须抽离为无 `<anvil/...>` / `<windows.h>` 依赖的头文件，并在 `tests/` 补充单元测试注册到 `tests/run_all_tests.py`。
4. **严禁引入外部代码加载或未声明联网**
   - 禁止 `LoadLibrary*`/`CreateProcess*`/`ShellExecute*` 加载插件目录外代码，禁止自更新或未声明联网；从 Mod 目录读取的文本/贴图均按不可信输入做边界校验。

---

## 四、跨仓协同（与 `EDG Expand` 联动）

- 涉及需要 `EDG Expand` 侧配合使用的新 Effect / Trigger / 补丁指令 / 配置键时，遵循 **Core-First 原则**：
  1. 先在本仓库提 Feature Issue 敲定接口与 `affects_gameplay` 属性；
  2. 在本仓库合并代码并同步更新 [docs/API_REFERENCE.md](docs/API_REFERENCE.md) 与对应分模块文档；
  3. 再向 `EDG Expand` 提交对应脚本/补丁 PR，并在 PR 中注明所需最低 `edg-expand-core` 版本。

---

## 五、AI 辅助贡献准则

欢迎使用 AI 编程助手协助开发与编写测试，但 **PR 提交者对每一行代码、符号正确性与测试真实性负全部责任**：
- 请勿提交未经本地编译或未经单测验证的大段生成代码；
- 仓库根目录已提供 [AGENTS.md](AGENTS.md)，建议让你的 AI 助手在改动前自动加载其中的硬红线。

---

## 六、协议声明

向本仓库提交 Pull Request 即表示你同意你的原创贡献按本仓库的 [MIT License](LICENSE) 授权发布（版权统一归属 `EDG Expand Contributors`）。
