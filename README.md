# EDG Expand Core (`edg-expand-core`)

`edg-expand-core` 是归墟之门拓展（**EDG Expand**，EU4 1.37.5 Steam x64 + Anvil API 2）的一体化原生插件套件，将原先分散的 5 个独立插件整合为单个模块化 DLL（`edg_expand_core.dll`），并基于 Anvil `[[modules]]`（ADR 0011 / ADR 0013）实现各功能分类的独立开关与铁人/联机权限隔离。

## 目录结构

```text
plugins/edg_expand_core/
├── CMakeLists.txt                  # 单一 DLL 构建脚本（edg_expand_core.dll）
├── plugin.toml                     # 插件元信息与 [[modules]] 声明
├── symbols.toml / symbols.lock     # 合并去重后的统一符号表与验签锁文件
├── settings.toml                   # 统一配置（按 module 归属分组）
├── translations/zh-Hans.toml       # 完整中文翻译
├── src/
│   ├── plugin_entry.cpp            # 唯一 ANVIL_PLUGIN 入口，编排 core 与各模块初始化
│   ├── core/                       # 跨模块共享底座
│   │   ├── module.hpp              # 统一模块上下文契约（ModuleContext）
│   │   ├── text_utils.hpp          # 纯 C++20 共享文本/大小写/定点数/色码/UTF-8 路径工具（可供单测直接包含）
│   │   ├── localisation.hpp        # 统一中英语言探测、Mei UTF-8 判定与本地化查询
│   │   ├── game_layout.hpp/.cpp    # EU4 1.37.5 内存偏移唯一真源（单次初始化）
│   │   ├── game_bridge.hpp         # 统一 SEH 读写 / GameString / 作用域 / 变量桥接
│   │   ├── effect_engine.hpp/.cpp  # 唯一原生 CEffect 解析与执行引擎（单次 Hook，支持 1 层嵌套子块）
│   │   ├── trigger_engine.hpp/.cpp # 唯一原生 CTrigger 解析与求值引擎（单次 Hook，支持 NOT={} 反显）
│   │   └── on_action_engine.hpp/.cpp # 唯一原生 COnAction 注册与分发引擎（直连 common/on_actions/*.txt）
│   └── modules/                    # 按原插件名分类的功能模块
│       ├── edg_mod_patcher/        # 键级 Clausewitz AST 脚本覆写与 STORE-ZIP 挂载
│       ├── edg_special_units/      # 独立实例级特殊兵种框架（拆分为 types/state/definitions/runtime_store/script_hooks/ui_combat_hooks/macro_queue_hooks）
│       ├── edg_script_ext/         # 原生自定义脚本原语（edg_add_value_from_var / edg_transfer_var / edg_eval_var / edg_check_var_expr）
│       ├── edg_power_rules/        # 外交关系维护与月度君主点数规则引擎
│       ├── edg_building_actions/   # 原生建筑生命周期 on_actions 事件总线与 edg_action_building 触发器
│       ├── edg_map_modes/          # 只读自定义地图模式与筛选面板
│       └── edg_engine_fixes/       # 非玩法引擎稳定性修复（如重复本地化 _alloca 栈溢出修复）
├── tests/                          # 统一纯 C++ 单元测试目录（run_all_tests.py）
└── docs/                           # 开发约定与统一/分模块接口文档
    ├── API_REFERENCE.md            # 全套件统一接口参考手册（7 大模块 Effect/Trigger/on_actions/补丁/配置总览）
    ├── DEVELOPMENT_CONVENTIONS.md  # 模块落位、防重复造轮子清单、命名与验收规范（开发必读）
    ├── edg_mod_patcher.md
    ├── edg_script_ext.md
    ├── edg_power_rules.md
    ├── edg_building_actions.md
    └── edg_map_modes.md
```

## 内置模块一览

> 面向 Mod 作者的完整接口速查请直接查阅 **[docs/API_REFERENCE.md](docs/API_REFERENCE.md)**。

| 模块 ID (`[[modules]]`) | 分类 | 玩法影响 | 说明 |
|---|---|---|---|
| `edg_mod_patcher` | Gameplay | `true`（ironman/MP `opt-in`） | 扫描 `edg_anvil_patches/` 并通过内存 STORE-ZIP 置顶挂载改写后的脚本 |
| `edg_special_units` | Gameplay | `true`（ironman/MP `opt-in`） | 扫描 `common/edg_special_units/*.txt`，支持宏建造器、自定义消耗与底条 |
| `edg_script_ext` | Gameplay | `true`（ironman/MP `opt-in`） | 提供 `edg_add_value_from_var`、`edg_transfer_var`、`edg_eval_var`、`edg_check_var_expr` 定点数表达式与跨作用域原语 |
| `edg_power_rules` | Gameplay | `true`（ironman/MP `opt-in`） | 提供 `edg_set_dip_upkeep_rule` 与月度外交维护/警报同步 Hook |
| `edg_building_actions` | Gameplay | `true`（ironman/MP `opt-in`） | 原生建筑生命周期 `on_actions` 事件总线（`on_built` 等 5 类，直写 `common/on_actions/*.txt`）与 `edg_action_building` |
| `edg_map_modes` | Interface | `false`（纯只读） | 核心地图、特有修正与建筑、提升发展度次数（延迟至 `anvil.plugins_loaded` 绑定 `anvil-map`） |
| `edg_engine_fixes` | Fixes | `false`（纯稳定性修复） | 修复 EU4 原版重复本地化查重循环 `_alloca` 栈溢出闪退（`0xC00000FD`）并加速启动 |

## 新增功能分类指南

> 动手前请先阅读 [docs/DEVELOPMENT_CONVENTIONS.md](docs/DEVELOPMENT_CONVENTIONS.md)（含模块落位决策表与 `src/core/` 防重复造轮子清查表）。

未来新增 EDG 原生功能时，无需再新建独立插件仓库，优先按域合入已有模块；确需新建独立域时，按以下 4 步直接并入本工程：

1. **新建分类目录**：在 `src/modules/<feature_name>/` 下创建 `module.hpp`（暴露 `namespace edg::<feature_name> { bool init(edg::core::ModuleContext& ctx); }`）与 `<feature_name>.cpp`（实现细节放入匿名命名空间或独立子命名空间）。
2. **声明模块与配置**：在 `plugin.toml` 追加 `[[modules]]` 条目；如有新符号或配置项，分别在 `symbols.toml`、`settings.toml`（标注 `module = "<feature_name>"` 与 `affects_gameplay`）及 `translations/zh-Hans.toml` 追加对应分节。
3. **注册编译与入口**：在 `CMakeLists.txt` 的 `SOURCES` 追加新 `.cpp`，在 `src/plugin_entry.cpp` 的 `load()` 中调用 `edg::<feature_name>::init(ctx)`（若需注册自定义脚本效果，放在 `EffectEngine::install()` 之前）。
4. **验证与部署**：运行下方构建、单元测试与全量启动推演命令。

## 构建、测试与部署命令

```bash
# 1) 编译 DLL 并运行 anvil check（MSVC /W4 零警告）
py -3 tools\build_plugin.py --source plugins\edg_expand_core --sdk downloads\anvil-sdk-v1.29-local --exe "D:\steam\steamapps\common\Europa Universalis IV\eu4.exe" --check-target edg_expand_core-check --fresh

# 2) 运行全部纯 C++ 单元测试
py -3 plugins\edg_expand_core\tests\run_all_tests.py

# 3) 卸旧装新并执行游戏全量推演校验
py -3 tools\install_plugin.py --game "D:\steam\steamapps\common\Europa Universalis IV" remove --id edg-expand-core
py -3 tools\install_plugin.py --game "D:\steam\steamapps\common\Europa Universalis IV" install --src plugins\edg_expand_core\build\plugin\edg-expand-core
py -3 tools\anvil_check.py --anvil downloads\anvil-sdk-v1.28.0\_extracted\bin\anvil.exe game --game "D:\steam\steamapps\common\Europa Universalis IV" --user-dir _userdir_vanilla --format json
```

## 开源协议与免责声明

- 本项目源码基于 [MIT License](LICENSE) 开源。
- **非官方免责声明**：本项目为面向《欧陆风云4》（Europa Universalis IV）及 Anvil 生态的社区非官方模组插件，与 Paradox Interactive AB 无任何官方关联、背书或授权关系。仓库中不包含任何原版游戏二进制文件、原始字节片段或受版权保护的游戏资产（所有符号校验均基于 SHA-256 摘要），仅供技术学习与个人游戏体验扩展，使用风险由使用者自行承担。
