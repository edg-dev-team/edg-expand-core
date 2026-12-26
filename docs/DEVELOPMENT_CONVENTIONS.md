# EDG Expand Core 开发约定与防重复造轮子规范

本文档约定 `edg-expand-core` 的模块划分边界、共享底座复用清单、接口命名规范、安全红线与提交流程。新增或修改任何原生能力前，请先对照本约定与根目录 [CONTRIBUTING.md](../CONTRIBUTING.md)。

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
| `src/core/ui_i18n.hpp` + `i18n/*.toml` | **纯 C++20**（零 Anvil/Windows 依赖；运行时热重载在 `core/localisation.hpp`） | `parse_i18n_toml`、`format_i18n_template`（安全命名占位符 `{name}`）、`utf8_section_sign_to_eu4_byte`（UTF-8 `§` → 单字节 `\xA7`）、`yml_key_for_i18n_id`（`section.key` → `EDG_UI_<SECTION>_<KEY>`）、`UiI18nStore`（含 `lookup_english`）；由 `tools/gen_i18n_header.py` 在构建期从 `i18n/{en,zh-Hans}.toml` 校验对齐并自动生成 `ui_i18n.gen.hpp` 内置兜底 |
| `src/core/localisation.hpp` | 运行期（依赖 Anvil + `game_bridge`） | `MeiTextService`、`is_chinese_ui_language`、`game_text_is_utf8`、`should_use_zh_game_text`、`localise_key_or_empty`、`try_localise_utf8`、`PluginUiI18n`（`plugin_ui_i18n()`）、`lookup_game_ui_text`、`format_game_ui_text` |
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
     - Mod 脚本推荐守卫：`edg_expand_core_all_plugins_active = yes`（定义于 `EDG Expand/common/scripted_triggers/EDG_EXPAND_core_plugins.txt`）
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

## 三（续）、插件 UI 本地化（`i18n/`）与 Mod 双目录兼容规范

`edg-expand-core` 统一采用 **“三套文件严格分域 + Variant A 外置 `i18n/` 单一真源 + 双渲染通道安全门控”** 的本地化体系，确保玩家热改译文零成本、编译期防漏键且同时兼容 **Mei（UTF-8）** 与 **非 Mei（传统 EU4DLL 双字节汉化）** 两类环境。

### 3.1 三套本地化文件边界铁律（严禁混用）

| 目录 / 文件 | 归属与用途 | 校验 / 生成机制 | 红线 |
| --- | --- | --- | --- |
| `translations/*.toml` | **仅限** Anvil 宿主菜单读取的 `plugin.toml` 与 `settings.toml` 文本 | `anvil check` 按英文原文精确匹配校验 | **严禁**塞入模块 UI 键（会导致 `anvil check` 硬报错） |
| `i18n/{zh-Hans,en}.toml` | **全插件唯一 UI 文案真源**（按模块分节 `[macro]`、`[map]`、`[script]`、`[special_units]`、`[building]`、`[power_rules]`） | CMake 构建前自动运行 `tools/gen_i18n_header.py`，强校验中/英键集合与 `{占位符}` 完全一致，生成 `ui_i18n.gen.hpp` 内置兜底并经依赖 stamp 随包同步 `i18n/` | **严禁**在 `src/modules/` 源码中硬编码中文或中英双语 UI 字符串；**严禁**使用外置 `printf`/`%s` 格式化串，一律用安全命名占位符 `{name}` + `format_i18n_template` |
| `<Mod>/backup_localisation/*_l_english.yml` → `localisation/replace/*.yml` | 游戏内容文案、子模组覆写（`EDG_UI_<SECTION>_<KEY>` 或历史专属键 `EDG_MAP_*`/`EDG_DIP_UPKEEP_*`）与无 Mei 传统汉化双字节层 | 只编辑可读 UTF-8（带 BOM）源，改完运行 `EDG Expand` 内置 `tools/transcode_mod.py encode --write` 生成 `replace/` | **严禁**手工编辑或正则处理 `replace/`；词条内禁多余空格、括号统一用英文半角 `()`、已有留空 key（`KEY:0 ""`）跳过不补 |

> **日志边界**：写入 `anvil.log` 的开发者诊断日志（`host.info` / `host.warn`）保持简洁英文，**不**迁入 `i18n/`。

### 3.2 插件 C++ 侧两类渲染通道的调用规范

1. **纯 UTF-8 渲染通道**（Dear ImGui、`anvil-overlay`、`anvil-panel`、`anvil-map`——如 `edg_macro_actions`、`edg_map_modes`）：
   - 查表优先级：**历史 `.yml` 键（如有） > 标准 `.yml` 覆写键（`EDG_UI_<SECTION>_<KEY>`） > 外置 `i18n/<lang>.toml` > 编译期 `ui_i18n.gen.hpp` 兜底**。
   - 语言判定使用 `is_chinese_ui_language(g_panels, true)`，直接调用 `plugin_ui_i18n().lookup(i18n_key::..., g_panels, true)`；点击「重载配置」按钮时调用 `plugin_ui_i18n().reload(g_panels, true)` 即时热生效。
2. **EU4 原生引擎文本通道**（`CEffect::GetDesc`、`CTrigger::GetDesc`、原版 `GameString` Tooltip——如 `edg_script_ext`、`edg_special_units`、`edg_building_actions`、`edg_power_rules`）：
   - **必须**统一调用 `edg::core::lookup_game_ui_text(i18n_key::..., legacy_yml_key)` 或 `edg::core::format_game_ui_text(...)`：
     1. 先查 `.yml`（历史键 → `EDG_UI_<SECTION>_<KEY>`），使无 Mei 玩家也能通过 `localisation/replace/` 看到中文。
     2. `.yml` 缺键时由 `should_use_zh_game_text()` 门控：Mei 激活且中文界面读 `zh-Hans`，**否则强制 `lookup_english()`**，绝不向非 UTF-8 渲染管线输出 UTF-8 中文乱码。
     3. 自动经 `utf8_section_sign_to_eu4_byte()` 将 `i18n/*.toml` 中可读的 UTF-8 `§`（`0xC2 0xA7`）转为 EU4 原生单字节 `\xA7`，同时保留 `产`（`E4 BA A7`）等汉字续字节无损。因此 `i18n/*.toml` 内统一直接书写可读 `§Y{var}§!` 即可。

### 3.3 新增 / 修改一条插件 UI 文案的标准步骤

1. 在 `i18n/zh-Hans.toml` 与 `i18n/en.toml` 对应模块分节（如 `[macro]`、`[map]`）成对新增或修改键（占位符名称两边必须完全一致）。
2. 在 C++ 中通过编译期强类型常量 `edg::core::i18n_key::<section>_<key>` 引用，不再手写字面量。
3. 正常编译（CMake 自动执行 `tools/gen_i18n_header.py` 校验对齐并刷新 `ui_i18n.gen.hpp` 与 `build/plugin/edg-expand-core/i18n/`）；若仅润色现有译文且无需更新内置兜底，可直接修改游戏目录 `anvil/plugins/edg-expand-core/i18n/zh-Hans.toml` 并在局内点击「重载配置」实时预览。
4. 配套 Mod（`EDG Expand`）侧本地化同步与体检命令：
   ```bash
   # 在 EDG Expand 仓库根目录执行
   py -3 tools/transcode_mod.py encode --write
   py -3 tools/check_mod.py loc --full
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
3. **游戏代码与符号边界（开源无版权字节原则）**
   - 合并新增符号到统一 `symbols.toml` 时先检索是否已存在同地址/同语义符号，禁止重复定义。
   - **零原始游戏字节**：本仓库不包含 `eu4.exe` 的任何机器码字节；开发期可临时使用 `bytes = "..."`，但提交 PR 前必须使用 Anvil SDK 自带的 `tools/symbols-to-digest.py` 转为 `sha256` + `size` + `is = ...` 并刷新 `symbols.lock`（CI 会自动拦截 `bytes =` 残留）。
   - **游戏符号命名边界**：本仓库不收录来自 `eu4.exe` 调试符号（debug symbols）的名称；对游戏内部函数、类与字段，除 `eu4.exe` 自身公开输出（RTTI、日志或断言文本）外，一律按地址与功能语义命名。
   - **零外部代码加载与不可信输入**：严禁加载插件目录外可执行代码/脚本字节码；从 Mod 目录读取的所有 `.txt`/`.tga`/`.dds`/`.toml` 一律视作不可信数据做边界校验。

---

## 五、构建、验收与发布准则

### 5.1 构建环境与 CMake 预设准则

- **工具链基线**：Windows x64、Visual Studio 2022（MSVC v143 / C++20）、CMake >= 3.25、Python >= 3.11（标准库零外依赖）。
- **离线 1.29+ Anvil SDK 注入**：本插件依赖 `ANVIL_SCRIPT_TRIGGERS` 与 `AnvilHost::unsubscribe` 等 1.29 阶段接口。配置时通过 `-DANVIL_SDK_DIR="<path>"`、环境变量 `ANVIL_SDK_DIR` 或 `-DFETCHCONTENT_SOURCE_DIR_ANVIL_SDK="<path>"` 指向离线 SDK；`CMakeLists.txt` 会在配置阶段校验所需头文件能力，若指向旧版 `v1.28.0` SDK 将立即报错拦截。
- **编译警告硬红线**：所有 Release 构建预设（`release` 与 `release-ninja`）默认开启 `CMAKE_COMPILE_WARNING_AS_ERROR=ON`（MSVC `/W4 /WX`）与静态 CRT（`MultiThreaded`），严禁靠关闭 `/WX` 绕过编译警告。
- **产物布局单一真源**：`CMakeLists.txt` 通过依赖追踪的 stamp 任务将 `i18n/*.toml`、`LICENSE` 与 `THIRD_PARTY_NOTICES.md` 同步到 `build/plugin/edg-expand-core/`（与 `AnvilPluginConfig.cmake` 同步的 `edg_expand_core.dll`、`plugin.toml`、`settings.toml`、`symbols.toml`、`translations/*.toml` 合为完整运行时布局）。禁止手动往 `build/plugin/edg-expand-core/` 塞临时文件。

### 5.2 变更五步验收门禁（每次改动必跑）

```bash
# 1) 仓库合规、symbols.lock 摘要一致性、翻译完整性与 i18n 对齐检查
py -3 tools/check_repo_hygiene.py

# 2) 全量纯 C++20 单元测试（10/10 套件 100% PASS，MSVC /W4 /WX，无需 SDK 或 eu4.exe）
py -3 tests/run_all_tests.py

# 3) 离线 Anvil SDK 清洁/增量 Release 构建（VS2022 预设；Ninja 环境下可用 release-ninja）
cmake --preset release \
  -DANVIL_SDK_DIR="<path/to/anvil-sdk>" \
  -DEU4_EXE="<path/to/Europa Universalis IV/eu4.exe>"
cmake --build --preset release --parallel

# 4) 清单与符号验签
cmake --build --preset check

# 5) （本机实机验证）带必需依赖跑真机镜像 load-test，并将 build/plugin/edg-expand-core/
#    部署至 <EU4>/anvil/plugins/edg-expand-core/ 后执行整套插件加载顺序与冲突校验：
"<path/to/anvil-sdk>/bin/anvil.exe" load-test build/plugin/edg-expand-core \
  --with "<EU4>/anvil/versions/<ver>/plugins/anvil-game" \
  --with "<EU4>/anvil/versions/<ver>/plugins/anvil-script" \
  --exe "<EU4>/eu4.exe" --all-modules
"<path/to/anvil-sdk>/bin/anvil.exe" check --game "<EU4>" --format json
```

### 5.3 Release 打包与无关文件剔除准则

发布任何正式版本（`vX.Y.Z`）时，严格执行以下三层隔离与发版 SOP：

1. **二进制 Release ZIP 白名单打包**：
   - 统一通过 `py -3 tools/package_release.py` 打包（禁止手工压缩 `build/` 或源码目录）；
   - 先执行 `py -3 tools/package_release.py --dry-run --expect-version vX.Y.Z` 核对白名单与剔除项，确认无过期暂存文件后再正式生成 `dist/edg-expand-core-vX.Y.Z-windows-x64.zip` 与 `dist/SHA256SUMS.txt`；
   - **唯一允许入包文件**：`edg_expand_core.dll`、`plugin.toml`、`settings.toml`、`symbols.toml`、`translations/*.toml`、`i18n/*.toml`、`LICENSE`、`THIRD_PARTY_NOTICES.md`；任何 `.pdb`/`.lib`/`.exp`/`.ilk`/`symbols.lock`/开发文档/测试文件均会被硬拦截。
2. **GitHub 源码归档剔除**：
   - 根目录 `.gitattributes` 通过 `export-ignore` 自动从 GitHub Release 自动生成的 `Source code (zip/tar.gz)` 中排除 `.github/`、`.gitignore`、`.gitattributes`、`.clang-format`、`.editorconfig`、`AGENTS.md`、`CODE_OF_CONDUCT.md`，同时保持源码归档可完整编译与运行单测；
   - 发版前可用 `git archive --format=zip HEAD` 抽检确认排除规则生效。
3. **版本对齐与发布流转 SOP**：
   - 同步更新 `plugin.toml` 的 `version` 与 `CHANGELOG.md`（将 `[Unreleased]` 收口至 `[X.Y.Z] - YYYY-MM-DD`，核对模块数、配置数与 `symbols.toml` 符号数）；
   - 通过工作分支提交 PR（遵循 Conventional Commits 标题），待 CI 必检项全部通过后 Squash Merge 至 `master`；
   - 切回最新干净 `master`，执行**全量清洁重建**（删除旧 `build/` 后重跑 5.2 全套门禁）并运行 `py -3 tools/package_release.py --expect-version vX.Y.Z`；
   - 在 `master` 对应提交上创建附注标签 `git tag -a vX.Y.Z -m "Release vX.Y.Z"` 并推送，随后通过 GitHub Release 上传 `dist/edg-expand-core-vX.Y.Z-windows-x64.zip` 与 `dist/SHA256SUMS.txt`（并在 Release Notes 中附验证三态与 SHA-256 摘要）。
