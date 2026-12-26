# EDG Expand Core (`edg-expand-core`)

`edg-expand-core` 是归墟之门拓展（**EDG Expand**，EU4 1.37.5 Steam x64 + Anvil API 2）的一体化原生插件套件，将原先分散的独立插件与后续新增能力统一整合为单个模块化 DLL（`edg_expand_core.dll`），并基于 Anvil `[[modules]]`（ADR 0011 / ADR 0013）提供 **10 个内置模块**的独立开关与铁人/联机权限隔离。

## 目录结构

```text
edg-expand-core/
├── CMakeLists.txt                  # 单一 DLL 构建脚本（edg_expand_core.dll + 离线 SDK 1.29+ 能力预检 + 资产/协议拷贝）
├── CMakePresets.json               # 独立构建预设（VS2022 / Ninja 双预设 + check 目标）
├── .gitattributes                  # Release 源码归档 export-ignore 规则（自动剔除 CI/编辑器/AI 辅助配置）
├── plugin.toml                     # 插件元信息与 10 个 [[modules]] 声明
├── symbols.toml / symbols.lock     # 合并去重后的统一符号表（284 项纯 SHA-256 摘要）与验签锁文件
├── settings.toml                   # 统一配置（按 module 归属分组，共 25 项）
├── translations/zh-Hans.toml       # Anvil 宿主菜单中文翻译（仅对应 plugin.toml / settings.toml）
├── i18n/                           # 外置插件 UI 多语言真源（en.toml / zh-Hans.toml，支持局内热重载）
├── LICENSE / THIRD_PARTY_NOTICES.md # MIT 开源许可与第三方组件声明（随 Release 包一同分发）
├── CHANGELOG.md / CONTRIBUTING.md / SECURITY.md / AGENTS.md
├── tools/
│   ├── check_repo_hygiene.py       # 仓库合规、symbols.lock 一致性、翻译与 i18n 离线校验
│   ├── gen_i18n_header.py          # 构建期 i18n 键/占位符一致性校验与内置兜底头生成器
│   └── package_release.py          # 严格白名单 Release ZIP 打包、黑名单拦截与 SHA256SUMS 生成器
├── third_party/imgui/              # 离线打包 MIT Dear ImGui v1.93.1（供 edg_macro_actions 使用）
├── src/
│   ├── plugin_entry.cpp            # 唯一 ANVIL_PLUGIN 入口，编排 core 与 10 大模块初始化
│   ├── core/                       # 跨模块共享底座
│   │   ├── module.hpp              # 统一模块上下文契约（ModuleContext）
│   │   ├── text_utils.hpp          # 纯 C++20 共享文本/大小写/定点数/色码/UTF-8 路径工具（可供单测直接包含）
│   │   ├── eu4dll_codec.hpp        # 纯 C++20 EU4DLL 双字节转义 -> UTF-8 解码与 § 色码分段解析器
│   │   ├── localisation.hpp        # 统一中英语言探测、Mei UTF-8 判定与本地化查询
│   │   ├── game_layout.hpp/.cpp    # EU4 1.37.5 内存偏移唯一真源（单次初始化）
│   │   ├── game_bridge.hpp         # 统一 SEH 读写 / GameString / 作用域 / 变量 / 政府机制进度桥接
│   │   ├── command_bridge.hpp      # 统一 CCustomGuiDatabase 检索与联机安全 CClickCustomButtonCommand 投递桥
│   │   ├── effect_engine.hpp/.cpp  # 唯一原生 CEffect 解析与执行引擎（单次 Hook，支持 1 层嵌套子块）
│   │   ├── trigger_engine.hpp/.cpp # 唯一原生 CTrigger 解析与求值引擎（单次 Hook，支持 NOT={} 反显）
│   │   └── on_action_engine.hpp/.cpp # 唯一原生 COnAction 注册与分发引擎（直连 common/on_actions/*.txt）
│   └── modules/                    # 按引擎机制域划分的 10 个功能模块
│       ├── edg_mod_patcher/        # 键级 Clausewitz AST 脚本覆写与 STORE-ZIP 挂载
│       ├── edg_special_units/      # 独立实例级特殊兵种框架（types/state/definitions/runtime_store/script_hooks/ui_combat_hooks/macro_queue_hooks）
│       ├── edg_script_ext/         # 原生自定义脚本原语（12 个 Effect/Trigger：公式/变量/焚掠/动态修正与Flag/属国链/在建/部队操作）
│       ├── edg_power_rules/        # 外交关系维护与月度君主点数规则引擎
│       ├── edg_map_modes/          # 只读自定义地图模式与筛选面板
│       ├── edg_engine_fixes/       # 非玩法引擎稳定性修复（重复本地化 _alloca 栈溢出修复）
│       ├── edg_vanilla_fixes/      # 原版脚本/数据库加载器硬编码 Bug 修复（peace_treaties / government_mechanics）
│       ├── edg_building_actions/   # 原生建筑生命周期 on_actions 事件总线与 edg_action_building 触发器
│       ├── edg_dynamic_flags/      # 只读触发器驱动动态国家旗帜（扩展图集 + 革命旗覆盖 + 2D/3D 同步）
│       └── edg_macro_actions/      # 数据驱动 Dear ImGui 省份宏编辑器、宏分配器与大地图左键刷省
├── tests/                          # 统一纯 C++20 单元测试目录（run_all_tests.py，共 10 个测试套件）
└── docs/                           # 开发约定与统一/分模块接口文档
    ├── API_REFERENCE.md            # 全套件统一接口参考手册（10 大模块 Effect/Trigger/on_actions/补丁/配置总览）
    ├── DEVELOPMENT_CONVENTIONS.md  # 模块落位、防重复造轮子清单、命名与验收规范（开发必读）
    ├── edg_mod_patcher.md
    ├── edg_script_ext.md
    ├── edg_power_rules.md
    ├── edg_building_actions.md
    ├── edg_map_modes.md
    ├── edg_dynamic_flags.md
    └── edg_macro_actions.md
```

## 内置模块一览

> 面向 Mod 作者的完整接口速查请直接查阅 **[docs/API_REFERENCE.md](docs/API_REFERENCE.md)**。

| 模块 ID (`[[modules]]`) | 分类 | 玩法影响 | 说明 |
|---|---|---|---|
| `edg_mod_patcher` | Gameplay | `true`（ironman/MP `opt-in`） | 扫描 `edg_anvil_patches/` 并通过内存 STORE-ZIP 置顶挂载改写后的脚本 |
| `edg_special_units` | Gameplay | `true`（ironman/MP `opt-in`） | 扫描 `common/edg_special_units/*.txt`，支持宏建造器、自定义消耗与底条 |
| `edg_script_ext` | Gameplay | `true`（ironman/MP `opt-in`） | 提供定点数公式/跨作用域变量、参数化焚掠、运行期 `#` 动态修正/Flag 同步、递归属国链/在建状态高速查询与批量部队生成/改装/俘获共 12 个原生 Effect/Trigger |
| `edg_power_rules` | Gameplay | `true`（ironman/MP `opt-in`） | 提供 `edg_set_dip_upkeep_rule` 与月度外交维护/警报同步 Hook |
| `edg_map_modes` | Interface | `false`（纯只读） | 核心地图、特有修正与建筑、提升发展度次数（延迟至 `anvil.plugins_loaded` 绑定 `anvil-map`） |
| `edg_engine_fixes` | Fixes | `false`（纯稳定性修复） | 修复 EU4 原版重复本地化查重循环 `_alloca` 栈溢出闪退（`0xC00000FD`）并加速启动 |
| `edg_vanilla_fixes` | Fixes | `true`（ironman/MP `opt-in`） | 修复原版 `common/peace_treaties` 单文件仅加载首条及 `common/government_mechanics` Pass 1 `range_modifier` 括号错位缺陷 |
| `edg_building_actions` | Gameplay | `true`（ironman/MP `opt-in`） | 原生建筑生命周期 `on_actions` 事件总线（`on_built` 等 5 类，直写 `common/on_actions/*.txt`）与 `edg_action_building` |
| `edg_dynamic_flags` | Interface | `false`（纯只读） | 扫描 `common/edg_dynamic_flags/*.txt`，通过原生触发器实时动态切换国家 2D 盾牌与 3D 地图/部队旗帜，支持革命旗覆盖 |
| `edg_macro_actions` | Gameplay | `true`（ironman/MP `opt-in`） | 扫描 `edg_macro_actions/*.txt`，提供独立 D3D9 Dear ImGui 省份宏编辑器、批量档位宏分配器与大地图左键刷省（经原生 `CClickCustomButtonCommand` 联机安全执行） |

## 新增功能分类指南

> 动手前请先阅读 [docs/DEVELOPMENT_CONVENTIONS.md](docs/DEVELOPMENT_CONVENTIONS.md)（含模块落位决策表与 `src/core/` 防重复造轮子清查表）。

未来新增 EDG 原生功能时，无需再新建独立插件仓库，优先按域合入已有模块；确需新建独立域时，按以下 4 步直接并入本工程：

1. **新建分类目录**：在 `src/modules/<feature_name>/` 下创建 `module.hpp`（暴露 `namespace edg::<feature_name> { bool init(edg::core::ModuleContext& ctx); }`）与 `<feature_name>.cpp`（实现细节放入匿名命名空间或独立子命名空间）。
2. **声明模块与配置**：在 `plugin.toml` 追加 `[[modules]]` 条目；如有新符号或配置项，分别在 `symbols.toml`、`settings.toml`（标注 `module = "<feature_name>"` 与 `affects_gameplay`）及 `translations/zh-Hans.toml` 追加对应分节。
3. **注册编译与入口**：在 `CMakeLists.txt` 的 `SOURCES` 追加新 `.cpp`，在 `src/plugin_entry.cpp` 的 `load()` 中调用 `edg::<feature_name>::init(ctx)`（若需注册自定义脚本效果/触发器/on_actions，放在对应引擎 `install()` 之前）。
4. **文档、验证与部署**：同步登记到 `README.md`、`docs/API_REFERENCE.md`、`docs/DEVELOPMENT_CONVENTIONS.md` 及分模块文档 `docs/<feature_name>.md`，然后运行下方构建、单元测试与全量启动推演命令。

## 构建、测试、打包与发布

> 完整开发与发布准则见 **[docs/DEVELOPMENT_CONVENTIONS.md](docs/DEVELOPMENT_CONVENTIONS.md)** 第五节。

### 前置条件

- Windows x64 + **Visual Studio 2022（MSVC v143 / C++20）** + **CMake >= 3.25** + **Python >= 3.11**（仅依赖标准库，用于 `gen_i18n_header.py`、`check_repo_hygiene.py`、`package_release.py` 与单元测试驱动）。
- **Anvil SDK（离线 1.29+ 构法）**：本套件依赖 Anvil API 2 的 `[[modules]]` 与 1.29 阶段扩展（`ANVIL_SCRIPT_TRIGGERS`、`anvil-map`、`anvil-overlay`、`AnvilHost::unsubscribe`）。在 Anvil 上游发布对应正式版 SDK 归档前，请通过以下任一方式指向从 [Anvil 仓库](https://github.com/happy-dwarf-team/anvil) 构建或获取的离线 Anvil SDK（含 `cmake/`、`include/`、`bin/anvil.exe`）：
  - CMake 参数：`-DANVIL_SDK_DIR="<path/to/anvil-sdk>"`（或标准 `-DFETCHCONTENT_SOURCE_DIR_ANVIL_SDK="<path/to/anvil-sdk>"`）；
  - 环境变量：`ANVIL_SDK_DIR=<path/to/anvil-sdk>`。
  - 若指向过旧的 `v1.28.0` SDK，CMake 会在配置阶段直接报错提示缺失的 1.29 头文件能力，避免编译中途踩坑。`plugin.toml` 中 `anvil = ">=1.28.0"` 保持与当前 SDK 上报版本号一致。

### 1. 运行仓库合规检查与纯 C++20 单元测试（无需 Anvil SDK 或 `eu4.exe`）

```bash
py -3 tools/check_repo_hygiene.py
py -3 tests/run_all_tests.py
```

### 2. 使用离线 Anvil SDK 配置、编译与符号验签

**方式 A（Visual Studio 2022 多配置预设，常规终端可用）**：

```bash
cmake --preset release \
  -DANVIL_SDK_DIR="<path/to/anvil-sdk>" \
  -DEU4_EXE="<path/to/Europa Universalis IV/eu4.exe>"

# 编译 Release DLL（MSVC /W4 /WX，要求零警告）
cmake --build --preset release --parallel

# 符号与清单验签（有 EU4_EXE 时同步校验并维护 symbols.lock）
cmake --build --preset check
```

**方式 B（Ninja 单配置预设，需在 VS 2022 x64 Native Tools / `vcvars64` 环境中执行，增量编译更快）**：

```bash
cmake --preset release-ninja \
  -DANVIL_SDK_DIR="<path/to/anvil-sdk>" \
  -DEU4_EXE="<path/to/Europa Universalis IV/eu4.exe>"
cmake --build --preset release-ninja --parallel
cmake --build --preset check-ninja
```

若本机未配置 `EU4_EXE`，省略 `-DEU4_EXE` 即可完成离线编译与无游戏二进制的 `check`（校验 `symbols.lock`）。

若本机已安装 Anvil 与 EU4，可执行真实依赖加载测试（需通过 `--with` 传入内置依赖 `anvil-game` 与 `anvil-script`）：

```bash
"<path/to/anvil-sdk>/bin/anvil.exe" load-test build/plugin/edg-expand-core \
  --with "<EU4>/anvil/versions/<ver>/plugins/anvil-game" \
  --with "<EU4>/anvil/versions/<ver>/plugins/anvil-script" \
  --exe "<EU4>/eu4.exe" --all-modules
```

### 3. Release 白名单打包（自动剔除无关文件）

编译产物暂存于 `build/plugin/edg-expand-core/`。使用白名单打包脚本生成发布归档与校验和（严格仅打包 `edg_expand_core.dll`、`plugin.toml`、`settings.toml`、`symbols.toml`、`translations/*.toml`、`i18n/*.toml`、`LICENSE`、`THIRD_PARTY_NOTICES.md`，自动校验与源码仓逐字节一致并拦截 `.pdb`/`.lib`/`.exp`/`symbols.lock` 等无关文件）：

```bash
# 先预演核对白名单与剔除项
py -3 tools/package_release.py --dry-run

# 生成 dist/edg-expand-core-v<version>-windows-x64.zip 与 dist/SHA256SUMS.txt
py -3 tools/package_release.py
```

### 4. 本地部署与实机推演

解压 `dist/edg-expand-core-v<version>-windows-x64.zip`（或直接复制 `build/plugin/edg-expand-core/`）到：
- 游戏目录 `<EU4>/anvil/plugins/edg-expand-core/`，或
- 随 Mod 分发目录 `<Mod>/anvil/edg-expand-core/`（注意：**不要**将编译产物提交进 `EDG Expand` Git 仓库）。

部署后可用 `anvil.exe check --game "<path/to/Europa Universalis IV>" --format json` 验证整套插件加载顺序与符号无冲突。

---

## 配套 Mod 与版本兼容矩阵

| 组件 | 当前基线 | 仓库 / 说明 |
| --- | --- | --- |
| Europa Universalis IV | `1.37.5`（Steam Windows x64） | 唯一受支持的游戏版本（以 `symbols.toml` 摘要为准） |
| Anvil Loader / SDK | API 2（`>= 1.28.0`，完整特性需 1.29 SDK） | [happy-dwarf-team/anvil](https://github.com/happy-dwarf-team/anvil) |
| `edg-expand-core` | `1.0.0` | 本仓库（GitHub 主仓，`master` 分支） |
| `EDG Expand` | `0.1.0` | 配套内容与补丁 Mod（Gitee 仓库） |

---

## 插件目录外文件读取声明（透明性与安全）

为符合 Anvil 插件安全审查准则，本插件**不联网、不自更新、不加载插件目录外任何可执行代码或脚本字节码**，仅在游戏进程内通过只读/受限路径访问以下数据文件（全部按不可信输入解析）：

| 读取目标 | 所属模块 | 用途与解析方式 |
| --- | --- | --- |
| `<启用 Mod>/edg_anvil_patches/**/*.txt` | `edg_mod_patcher` | 读取声明式键级补丁指令，合成纯文本虚拟文件挂载到内存 STORE-ZIP |
| `<启用 Mod>/common/edg_special_units/*.txt` | `edg_special_units` | 读取特殊兵种文本定义（纯键值解析，不执行代码） |
| `<启用 Mod>/edg_map_modes/*.txt` | `edg_map_modes` | 读取只读自定义地图模式条目与颜色配置 |
| `<启用 Mod>/common/edg_dynamic_flags/*.txt` 及 `gfx/dynamic_flags/*.{tga,dds}` | `edg_dynamic_flags` | 读取动态旗帜规则（原生触发器）与图片像素数据 |
| `<启用 Mod>/edg_macro_actions/*.txt` | `edg_macro_actions` | 读取省份宏编辑器列、筛选与按钮布局配置 |
| `<plugin_dir>/i18n/*.toml` | `core` | 读取插件外置多语言文本（纯键值 TOML） |
| `<EU4>/anvil/data/edg-expand-core/` | `edg_mod_patcher`（仅在用户开启 `mod_patcher_dump_patched` 时写入） | 诊断导出合成后的虚拟脚本供开发者 diff |

---

## 参与贡献与安全反馈

- 开发流程、分支与 PR 规范请阅读 **[CONTRIBUTING.md](CONTRIBUTING.md)** 与 **[docs/DEVELOPMENT_CONVENTIONS.md](docs/DEVELOPMENT_CONVENTIONS.md)**。
- 社区行为准则请阅读 **[CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md)**。
- 如发现内存安全、越权访问或崩溃隐患，请按 **[SECURITY.md](SECURITY.md)** 通过私密通道报告。

## 开源协议与免责声明

- 本项目源码基于 [MIT License](LICENSE) 开源（Copyright (c) 2026 EDG Expand Contributors）；第三方组件许可汇总见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)（内嵌 Dear ImGui 遵循 MIT License，Anvil SDK 遵循 MIT License）。
- **非官方免责声明**：本项目为面向《欧陆风云4》（Europa Universalis IV）及 Anvil 生态的社区非官方模组插件，与 Paradox Interactive AB 无任何官方关联、背书或授权关系。仓库中不包含任何原版游戏二进制文件、原始字节片段或受版权保护的游戏资产（所有符号校验均基于 SHA-256 摘要），使用请遵守 Paradox User Mod Policy，使用风险由使用者自行承担。
