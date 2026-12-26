# EDG Expand Core 开发约定与防重复造轮子规范

本文档约定 `edg-expand-core`（`plugins/edg_expand_core/`）的模块划分边界、共享底座复用清单、接口命名规范、安全红线与提交流程。新增或修改任何原生能力前，请先对照本约定。

---

## 一、架构分层与模块落位原则

`edg-expand-core` 采用**“共享底座（`src/core/`）+ 领域模块（`src/modules/<domain>/`）”**两层结构，打包为单一 DLL（`edg_expand_core.dll`），通过 Anvil `[[modules]]` 实现独立开关与铁人/联机权限隔离。

### 1.1 按“引擎机制域（Domain）”落位，而非按“入口形态”合并

注册自定义 `CEffect` 是 `core::EffectEngine` 提供的横向底座能力，**不是**把两个模块合并的理由。新增功能按以下决策表落位：

| 功能特征 | 应落位目录 / 模块 | 说明与反例 |
| --- | --- | --- |
| 跨 2 个及以上模块复用的纯工具、内存布局、桥接或公共引擎 | `src/core/` | 字符串/定点数、本地化、SEH 内存桥接、`GameLayout`、`EffectEngine` 等 |
| **无状态脚本原语**：仅扩展 Paradox 脚本语法（新 Effect / 新 Trigger / 变量算术 / 作用域读写），**不挂钩** EU4 业务结算逻辑 | `src/modules/edg_script_ext/` | 例：`edg_add_value_from_var`、未来的自定义数值比较/变量读写原语 |
| **有状态玩法规则**：以持久化状态（如国家变量）+ EU4 引擎结算 Hook 覆写原版数值规则 | `src/modules/edg_power_rules/` | 例：`edg_set_dip_upkeep_rule` + 月度点数/警报 Hook；**禁止**因为带 Effect 入口就并入 `edg_script_ext` |
| 启动期 VFS 覆写与 Clausewitz AST 键级补丁 | `src/modules/edg_mod_patcher/` | 只处理 `edg_anvil_patches/` 预筛、AST 改写与内存 STORE-ZIP 挂载 |
| 独立实例级特殊兵种生态（联队实例、宏建造器、招募消耗、底条与存档 `cat=`） | `src/modules/edg_special_units/` | 内部继续按 `types`/`state`/`definitions`/`runtime_store`/`script_hooks`/`ui_combat_hooks`/`macro_queue_hooks` 拆分 |
| 纯只读界面/地图拓展（`affects_gameplay = false`，不改校验和，兼容铁人） | `src/modules/edg_map_modes/` | 必须保持严格只读，延迟至 `ANVIL_EVENT_PLUGINS_LOADED` 绑定 `anvil-map` / `anvil-overlay` |
| 非玩法引擎稳定性/崩溃修复（`affects_gameplay = false`，不改校验和） | `src/modules/edg_engine_fixes/` | 例：原版重复本地化 `_alloca` 栈溢出（`0x16FB1C0`）修复；严禁影响玩法数值或校验和 |
| 原版脚本/数据库加载器与玩法硬编码 Bug 修复（`affects_gameplay = true`，铁人/联机 opt-in） | `src/modules/edg_vanilla_fixes/` | 例：`common/peace_treaties` 单文件多条约循环修复（`0x9D33D0`）、`common/government_mechanics` Pass 1 `range_modifier` 块跳过修复（`0x7B7FE0`） |
| 建筑生命周期原生 `on_actions` 事件总线与上下文触发器 | `src/modules/edg_building_actions/` | 复用 `core::OnActionEngine` 与 `core::TriggerEngine`，处理 `on_built` / `on_destroyed` 等 5 类建筑生命周期回调与 `edg_action_building` |
| 只读触发器驱动动态旗帜渲染拓展（`affects_gameplay = false`，兼容铁人） | `src/modules/edg_dynamic_flags/` | 扫描 `common/edg_dynamic_flags/*.txt`，独立扩展图集页、2D/3D 旗帜同步与革命旗视觉覆写 |
| 通用数据驱动省份宏编辑器、宏分配器与大地图刷省 UI | `src/modules/edg_macro_actions/` | 独立 D3D9 Dear ImGui 面板 + `core/command_bridge.hpp` 原生指令投递 + `anvil-map` 动态高亮与 `CProvinceSelection::Select` 刷省拦截 |
| 全新独立机制域（与现有 10 个域均无重叠，且需独立开关） | 新建 `src/modules/<new_domain>/` | 同步在 `plugin.toml` 追加 `[[modules]]` 并遵循下文接入与文档登记规范 |

---

## 二、防重复造轮子清查表（`src/core/` 强制复用清单）

在模块内新增工具函数、游戏偏移或引擎 Hook 前，**必须先检查 `src/core/` 是否已有现成实现**；禁止在模块内私自复制以下已有能力：

| 已有共享文件 | 依赖边界 | 已提供能力（禁止模块内重复实现） |
| --- | --- | --- |
| `src/core/text_utils.hpp` | **纯 C++20**（零 Anvil/Windows 依赖，单元测试可直接 `#include`） | `kFixedScale` / `kFixedMin32` / `kFixedMax32`、`TransparentStringHash`、`ascii_lower_char`、`ascii_lower`、`iequals_ascii`、`trim_ascii_view`、`trim_ascii_copy`、`parse_bool_literal`、`parse_fixed_milli`、`format_fixed_milli`、`strip_eu4_colour_codes`、`path_from_utf8`、`utf8_from_path` |
| `src/core/eu4dll_codec.hpp` | **纯 C++20**（零 Anvil/Windows 依赖，单元测试可直接 `#include`） | `decode_game_text_to_utf8`、`parse_eu4_rich_text` / `parse_eu4_colored_text`、`fallback_eu4_icon_label`、`parse_gfx_sprites` / `resolve_eu4_text_icon_sprite`（非 Mei 双字节汉化解码、`§` 色码、`£` 闭合/开放行内图标词法与 `.gfx` 精灵路径解析） |
| `src/core/image_codec.hpp` | **纯 C++20**（零 Anvil/Windows 依赖，单元测试可直接 `#include`） | `ImageRgba`、`decode_tga`、`decode_dds`（DXT1/DXT3/DXT5/未压缩 RGB(A)）、`decode_image`、`resize_rgba_bilinear`（供 `edg_dynamic_flags` 与 `edg_macro_actions` 共用） |
| `src/core/ui_i18n.hpp` + `i18n/*.toml` | **纯 C++20**（零 Anvil/Windows 依赖；运行时热重载在 `core/localisation.hpp`） | `parse_i18n_toml`、`format_i18n_template`（安全命名占位符 `{name}`）、`yml_key_for_i18n_id`（`section.key` → `EDG_UI_<SECTION>_<KEY>`）、`UiI18nStore`；由 `tools/gen_i18n_header.py` 在构建期从 `i18n/{en,zh-Hans}.toml` 校验对齐并自动生成 `ui_i18n.gen.hpp` 内置兜底 |
| `src/core/localisation.hpp` | 运行期（依赖 Anvil + `game_bridge`） | `MeiTextService`、`is_chinese_ui_language`、`game_text_is_utf8`、`should_use_zh_game_text`、`localise_key_or_empty`、`try_localise_utf8` |
| `src/core/game_layout.hpp/.cpp` | 运行期（唯一偏移真源） | `edg::core::g_layout`（单次初始化的 EU4 1.37.5 通用基址、作用域、省份、国家变量、国家资源、玩家与 `CCustomGuiDatabase` / `CSession` 偏移）。**规则**：新增通用国家/省份/引擎偏移时，先加入 `GameLayout` 并在 `init_game_layout()` 读取，各模块直接读 `edg::core::g_layout`，不得重复调用 `host.value(...)` |
| `src/core/game_bridge.hpp` | 运行期（SEH 叶子函数 + 引擎调用桥） | `safe_read` / `safe_write` / `safe_memeq` / `safe_copy_bytes`、`GameString`（跨 CRT 堆安全 RAII）、`try_localise_key`、`append_game_string`、`inspect_scope` / `country_from_scope`、`read_country_var_raw` / `write_country_var_raw`、`country_of_tag` / `province_of_id`、`active_player_tag` / `active_player_country`、`find_gov_power_instance` / `read_country_gov_power_raw`、`post_read_compiled_trigger_seh`（补跑 `anvil-script.triggers` 编译后子触发器 `vtable[13]` 数据库指针解析，修复 `has_reform` 等延迟解析触发器） |
| `src/core/command_bridge.hpp` | 运行期（SEH 叶子函数 + 原生指令桥） | `find_custom_button_ptr` / `find_custom_window_ptr`、`eval_custom_window_potential` / `eval_custom_button_potential` / `eval_custom_button_trigger`、`describe_custom_button_raw`、`current_session_ptr_seh` / `session_can_post_commands`、`post_click_custom_button_seh`（联机安全 `CClickCustomButtonCommand` 投递） |
| `src/core/effect_engine.hpp/.cpp` | 运行期（全插件唯一 `effect_read_member` Hook） | `EffectEngine::instance().register_effect(EffectSpec)`。**规则**：任何模块新增自定义脚本 Effect 一律走 `EffectEngine` 并传入模块级 `module_suspended` 标志；禁止模块再自行 Hook `effect_read_member` |
| `src/core/trigger_engine.hpp/.cpp` | 运行期（全插件唯一 `trigger_read_member` Hook） | `TriggerEngine::instance().register_trigger(TriggerSpec)`。**规则**：任何模块新增自定义脚本 Trigger 一律走 `TriggerEngine`（自动支持 `NOT = {}` 反显与模块挂起）；禁止模块再自行 Hook `trigger_read_member` |
| `src/core/on_action_engine.hpp/.cpp` | 运行期（全插件唯一 `on_actions` 注册与分发底座） | `OnActionEngine::instance().register_action(...)` 与 `fire(...)`；直连原版 `common/on_actions/*.txt` 累加语义与零 `error.log` 报错 |
| `src/core/module.hpp` | 运行期（模块生命周期契约） | `ModuleContext::open_module("<module_id>")`；当玩家禁用某模块时返回 `std::nullopt`，模块必须零 Hook、零订阅直接返回 `false` |

> **下沉触发条件**：当某段通用工具或游戏结构访问逻辑即将在 **第 2 个模块** 出现时，立即提炼到 `src/core/`，不要复制粘贴后再事后清理。

---

## 三、命名、配置与脚本契约规范

1. **ID 与命名空间**
   - `plugin.toml` 插件 ID 固定为 `edg-expand-core`（连字符）；模块 ID 与目录名使用下划线（如 `edg_power_rules`），C++ 入口命名空间统一为 `edg::<short_name>::init(edg::core::ModuleContext&)`。
   - **禁止**各模块混用旧独立插件的 `has_dlc` 守卫（如 `anvil:edg-power-rules`），统一使用：
     - 原始检测：`has_dlc = "anvil:edg-expand-core"`
     - Mod 脚本推荐守卫：`edg_expand_core_all_plugins_active = yes`（定义于 `C:/Users/y2468/Documents/Paradox Interactive/Europa Universalis IV/mod/EDG Expand/common/scripted_triggers/EDG_EXPAND_core_plugins.txt`）
2. **自定义脚本接口命名**
   - 自定义 Effect：`edg_<verb>_<noun>`（全小写下划线，如 `edg_add_value_from_var`、`edg_set_dip_upkeep_rule`）。
   - 插件内部持久化脚本变量：`__edg_<module_short>_<field>`（双下划线开头，避免与 Mod 常规变量冲突，如 `__edg_pr_dip_flags`）。
   - 预留本地化键：`EDG_<DOMAIN>_<NAME>`（全大写，如 `EDG_DIP_UPKEEP_*`、`EDG_MAP_*`）。
3. **配置项（`settings.toml`）与翻译（`translations/zh-Hans.toml`）**
   - 配置键统一加模块短前缀（如 `mod_patcher_*`、`special_units_*`、`script_ext_*`、`power_rules_*`、`map_modes_*`、`building_actions_*`、`vanilla_fixes_*`、`dynamic_flags_*`、`macro_actions_*`）。
   - 每个配置项必须显式声明 `module = "<module_id>"` 与 `affects_gameplay = true|false`，并同步补齐 `translations/zh-Hans.toml`（`status = "checked"`），确保 `anvil check` 零警告。
4. **Mod 侧声明式配置目录隔离**
   - 不影响校验和的纯 UI/地图配置放于 `<Mod>/edg_map_modes/*.txt`（严禁放进 `common/` 或 `anvil/`）。
   - 省份宏编辑器页面配置放于 `<Mod>/edg_macro_actions/*.txt`（配套无头按钮放于 `<Mod>/common/custom_gui/*.txt`）。
   - 键级补丁脚本放于 `<Mod>/edg_anvil_patches/{missions,events,decisions,common}/`。
   - 特殊兵种定义放于 `<Mod>/common/edg_special_units/*.txt`。
   - 动态旗帜规则放于 `<Mod>/common/edg_dynamic_flags/*.txt`（配套贴图放于 `<Mod>/gfx/dynamic_flags/*.{tga,dds}`）。
5. **Mod 侧新建条目文件命名规范（仅针对之后新建的文件，不回溯修改 EDG 本体既有文件）**
   - 在 `common/<子目录>/`（以及对称的 `edg_anvil_patches/common/<子目录>/`、`edg_anvil_patches/missions/` 等脚本域）中，针对特定国家/主体 TAG **新建**或**注入**条目文件时，文件名统一拼写为：
     `<Mod前缀>_<TAG><条目文件夹名PascalCase>.txt`（`<TAG>` 与文件夹名之间**不加下划线**）。
   - **Mod 前缀**：`EDG Expand` 使用 `EDG_EXPAND`；`EDG` 本体使用 `EDG`。
   - **目录名转换**：取所在条目文件夹名，**去掉下划线并将每个单词首字母大写**（PascalCase），例如：
     - `estates` → `EDG_EXPAND_BOHEstates.txt` / `EDG_BOHEstates.txt`
     - `estate_privileges` → `EDG_EXPAND_BOHEstatePrivileges.txt`
     - `event_modifiers` → `EDG_EXPAND_BOHEventModifiers.txt`
     - `government_reforms` → `EDG_EXPAND_BOHGovernmentReforms.txt`
     - `on_actions` → `EDG_EXPAND_H04OnActions.txt`
     - `missions` → `EDG_EXPAND_BOHMissions.txt`
   - **通用内容边界**：不归属单个 TAG 的通用内容文件，不擅自定名或选址，由用户届时指定放置位置与命名。

---

## 三（续）、Mod 本地化双目录与 Mei / 非 Mei 双端兼容规范（对齐 `edg-project`）

为了同时兼容**安装 Mei（UTF-8 插件）的玩家**与**未安装 Mei、使用传统 EU4DLL 双字节汉化包的玩家**，EDG Expand 及其配套 Mod 的本地化一律遵守 `edg-project` 的双目录转码规范：

1. **双目录严格分工（最高红线）**
   - `backup_localisation/*_l_english.yml`（主仓规范，避免无插件原版 EU4 重复加载触发 `_alloca` 栈溢出；旧子模组兼容 `localisation/l_english/*_l_english.yml`）：**可读 UTF-8（带 BOM）中文源**，所有人工与 AI 编辑**只写这里**（首行 `l_english:`、行首一个空格 ` KEY:0 "文本"`、双引号严格闭合）。严禁用转码产物或 `decode` 输出覆写此处可读源。
   - `localisation/replace/*.yml`：**EU4DLL 双字节转码生效层**（覆盖原版与汉化包同名键），**只能由 `transcode_edg.py encode --write` 生成**，严禁手工编辑或正则批处理。
   - **双端解析机制**：
     - **未装 Mei（传统汉化）**：游戏加载 `replace/` 下的双字节转码文本正常显示中文。
     - **已装 Mei（`utf8_localization = true` 默认开启）**：Mei 既支持原生 UTF-8，也会自动将 `replace/` 中的 EU4DLL 双字节转义序列实时解码为 UTF-8 显示；脚本中的 EU4DLL 转义同样由 Mei 的 `utf8_scripts = true` 自动解码。
2. **文案排版硬规则（遵循 `edg-project`）**
   - 除非特殊说明，本地化词条内部**不要出现多余空格**（中文正文、`§Y…§!` 色码及数字前后紧凑书写，避免部分界面将词条内空格误断为换行）。
   - 除非特殊要求，本地化**不要使用全角中文括号 `（）`**，统一改用英文半角括号 `()`。
   - 已有但留空的本地化 key（如 `KEY:0 ""`）默认跳过不补。
   - 脚本中游戏会直接显示的中文字面量（如 `name = "..."`）须走 `edg-project` 的 Core / Source 双文件模式，注释中的中文直接写 UTF-8 无需转码。
3. **插件 C++ 侧文案与 `.yml` 联动约定**
   - 凡是希望**无 Mei 玩家也能看到中文**的插件提示/效果描述/地图标签，**必须优先声明并查询游戏 `.yml` 本地化键**（写入 `l_english/` 并同步转码到 `replace/`），通过 `edg::core::try_localise_key()` 或 `anvil-game.world->localised()` 读取。
   - 插件 C++ 代码中硬编码的中文兜底文本只能作为 Mei 激活时的回退（受 `edg::core::should_use_zh_game_text()` 保护），未装 Mei 时应安全回退英文，避免向非 UTF-8 渲染管线输出乱码字节。
   - 校验与同步命令（来自 `edg-project`）：
     ```bash
     py -3 "C:/Users/y2468/.agents/skills/edg-project/scripts/transcode_edg.py" encode --mod "<Mod根目录>" --write
     py -3 "C:/Users/y2468/.agents/skills/edg-project/scripts/check_edg.py" loc --mod "<Mod根目录>" --full
     ```

---

## 四、C++20 / Anvil / EU4 安全与测试红线

1. **纯逻辑与引擎解耦（可测试性）**
   - 所有算法、词法/AST 解析、定点数运算、配色梯度、状态转移逻辑必须放在零 `<anvil/...>` / 零 `<windows.h>` 依赖的头文件中，并在 `tests/<module>/` 提供独立纯 C++20 单元测试，登记到 `tests/run_all_tests.py`。
   - 需要工具函数时仅包含 `core/text_utils.hpp`，保持单测可直接由 `cl /std:c++20 /W4` 独立编过。
2. **MSVC / SEH / CRT / 色码铁律**
   - **SEH 隔离**：含 C++ 可展开对象或 `try/catch` 的函数禁止写 `__try/__except`；防御性内存读写与原生调用必须封装为纯 POD 叶子函数（优先复用 `core/game_bridge.hpp`）。
   - **跨 CRT 堆安全**：严禁在插件侧直接构造/析构 EU4 `std::string`，必须使用 `edg::core::GameString`。
   - **色码单字节**：`/utf-8` 源码下直接写入 EU4 文本的色码必须写 `"\xA7Y"` / `"\xA7G"` / `"\xA7R"` / `"\xA7!"`，严禁写 `"§Y"`。
   - **挂起响应**：每个玩法模块必须订阅 `ANVIL_EVENT_SUSPENDED` / `ANVIL_EVENT_RESUMED`，并把模块挂起原子标志传给 `EffectSpec::module_suspended` 与自身 Hook 管理器。
   - **只读模块纪律**：`affects_gameplay = false` 的模块严禁写入任何游戏状态内存或注册修改游戏状态的 Effect。
3. **符号表红线（开源无版权字节原则）**
   - 合并新增符号到统一 `symbols.toml` 时先检索是否已存在同地址/同语义符号，禁止重复定义。
   - 开源提交前必须使用 `symbols-to-digest.py` 消除原始游戏字节并刷新 `symbols.lock`。

---

## 五、变更验收标准（每次改动必跑）

```bash
# 1) 跑全量纯 C++20 单元测试（要求 100% PASS）
py -3 plugins\edg_expand_core\tests\run_all_tests.py

# 2) 编译 DLL 并跑 anvil check（要求 MSVC /W4 零警告、anvil check 零警告）
py -3 tools\build_plugin.py --source plugins\edg_expand_core --sdk downloads\anvil-sdk-v1.29-local --exe "D:\steam\steamapps\common\Europa Universalis IV\eu4.exe" --check-target edg_expand_core-check --fresh

# 3) 部署并跑游戏全量推演校验（确认无符号冲突与加载异常）
py -3 tools\install_plugin.py --game "D:\steam\steamapps\common\Europa Universalis IV" remove --id edg-expand-core
py -3 tools\install_plugin.py --game "D:\steam\steamapps\common\Europa Universalis IV" install --src plugins\edg_expand_core\build\plugin\edg-expand-core
py -3 tools\anvil_check.py --anvil downloads\anvil-sdk-v1.28.0\_extracted\bin\anvil.exe game --game "D:\steam\steamapps\common\Europa Universalis IV" --user-dir _userdir_vanilla --format json
```
