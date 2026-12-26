# EDG Province Macro Editor (`edg_macro_actions`)

`edg_macro_actions` 是 `edg-expand-core` 内置的**通用数据驱动省份宏编辑器与宏分配器模块**（`affects_gameplay = true`，铁人/联机 `opt-in`）。它提供独立的 Direct3D 9 Dear ImGui 多列排序筛选省份面板、全局宏分配器（支持 `+`/`-` 同行共存与批量档位切换）、一键分帧批量施放，以及联动 `anvil-map` 动态高亮地图模式的**大地图左键直接刷省**体验。

---

## 一、核心特性与架构原理

1. **零 `.gui` 侵入 + 原生联机安全指令管线**：
   - 底层全部通过 EU4 1.37.5 原生指令 `CClickCustomButtonCommand`（token `0x3EAF`）向 `CSession::PostCommand` 投递按钮点击，与玩家手动点击省份界面上的自定义按钮完全同源，天然兼容存档与多人联机同步。
   - 配合无头 `custom_button`（仅写在 `common/custom_gui/*.txt`，无需修改 `provinceview.gui`）及 `edg_script_ext`（`edg_eval_var` / `edg_add_value_from_var`），批量档位（`x1`/`x5`/`x15`/`Max`）单次点击即可 O(1) 完成。
   - 若 Mod 未定义无头分档按钮，自动回退至 `fallback_button`（支持通过 `pre_action_button` 自动联动主 Mod 的模式切换按钮）。
2. **独立 Direct3D 9 Dear ImGui 面板**：
   - 在 `src/modules/edg_macro_actions/imgui_backend.cpp` 中链式挂钩 `Direct3DCreate9`/`Ex` → `CreateDevice`/`Ex` → `EndScene`/`Reset`/`ResetEx`，拥有完全独立的 `ImGuiContext`，绝不与 `anvil-overlay` 冲突，并在 `anvil-overlay` 激活时主动让出输入。
   - 内置 EU4 羊皮纸/暗金主题与 Windows `msyh.ttc` / `msjh.ttc` / `simhei.ttf` 内存映射中文字体，支持 `Shift+M` 快捷键（可在设置中改键）与悬浮入口按钮。
3. **宏分配器与大地图左键刷省**：
   - 顶部宏分配器实时展示国家资源池（支持 `gov_power:<mechanic>/<power_type>`、君主点数、国库、人力、国家变量等），提供批量档位切换、一键按当前筛选列表分帧批量施放，以及将任意行动作武装为**刷省画笔**。
   - 武装刷省后自动切至 `anvil-map` 第 4 标签页动态高亮模式 `edg-expand-core.macro_brush`（绿/主题色=可执行、琥珀=条件未满足、灰=不可用）；挂钩 `CProvinceSelection::Select`（`0x139C830`）拦截大地图左键点击直接施放而不弹出省份面板；右键或 `Esc` 即刻退出刷省。
4. **原生 Tooltip 实时还原 + 原版图标体系 + Mei / 非 Mei 双端中文兼容**：
   - 悬停行按钮时直接读取原生 `CCustomButton` 的 `tooltip`、条件列表（`CAndTrigger::GetDesc`）与效果列表（`CEffect::GetDesc`），支持解析 `§` 色码、闭合/开放 `£<name>` 图标与 `¤`（`GFX_icon_font_gold`）税收图标并从 PhysFS VFS 懒加载原版 DDS/TGA 真贴图渲染。
   - 表格表头默认复用原版 `GFX_sort_*` 图标，产物列按 `common/tradegoods/*.txt` 自动切片显示 `GFX_resource_icon_small` 图标，宗教列按 `common/religions/*.txt`（`icon = N`）自动切片显示 `GFX_icon_religion_small` 图标（悬停显示本地化名称），筛选栏内置支持多选与图标/省数统计的产物 List 表单；支持在配置中为资源栏、筛选栏与行操作按钮指定 `icon = "GFX_..."`（行按钮设置 `icon` 后直接渲染紧凑纯图标按钮）。
   - **插件 UI 文案外置与热重载**：全部自绘 UI 文案集中管理于插件包 `i18n/zh-Hans.toml` 与 `i18n/en.toml`（通过 `tools/gen_i18n_header.py` 在编译期自动校验键与占位符对齐并烘焙内置兜底，支持游戏 `.yml` 键 `EDG_UI_MACRO_*` 覆写），局内点击「重载配置」即可热重载外置 `i18n/*.toml` 无需重启或重编 DLL。
   - 通过 `core/eu4dll_codec.hpp` 自动识别非 Mei 环境下的 EU4DLL 双字节转义序列并还原为 UTF-8，按完整 UTF-8 码点解析以防止 `产`/`交`/`代` 等汉字续字节误触控制码。

---

## 二、配置文件语法（`edg_macro_actions/*.txt`）

模块自动扫描全部已启用 Mod 下的 `edg_macro_actions/*.txt`（可通过 `macro_actions_config_dir` 修改目录名），后加载 Mod 同名文件覆写先加载文件，同名 `id` 页面按覆盖规则合并，并支持面板内一键热重载。

### 2.1 顶层结构

```paradox
edg_macro_page = {
    id = "EDG_BOH_dev_redistribution"           # 页面唯一 ID（必填）
    title_key = "EDG_MACRO_BOH_DEV_TITLE"       # 标题本地化键（优先读取游戏 .yml）
    title = "Bohemia Dev Redistribution"        # 本地化键缺失时的兜底文本
    priority = 100                              # 多页面排序权重，越大越靠前

    # 国家准入条件（EU4 原生国家作用域触发器，ROOT = 当前玩家国）
    country_potential = {
        OR = {
            has_reform = EDG_BOH_commune_of_tabor
            has_reform = EDG_BOH_picart_commune
            has_reform = EDG_BOH_prague_clause
        }
    }

    # 扫描省份范围：owned（默认）| owned_and_subjects | all_land
    scope = owned

    # 可选：父 custom_window 名称；若指定，提交/显示前会自动校验其 potential
    parent_window = "EDG_BOH_province_window"

    # 可选：额外省份筛选触发器（province 作用域，ROOT = 玩家国）
    # province_potential = { is_city = yes }

    # 顶部资源池与国家统计卡片
    header_stats = {
        stat = {
            id = "tax_pool"
            label_key = "EDG_MACRO_BOH_STAT_TAX_POOL"
            label = "Tax Pool"
            icon = "GFX_icon_font_gold"         # 可选：顶部卡片原版 GFX 图标（adm/dip/mil/treasury/manpower 自动默认）
            # 支持：gov_power:<mech>/<power> | var:<变量名> | adm_power | dip_power | mil_power
            #      treasury | manpower | prestige | legitimacy | devotion | meritocracy
            #      stability | corruption | war_exhaustion | army_tradition | navy_tradition
            #      reform_progress | absolutism | monthly_income
            source = "gov_power:EDG_BOH_develpment_storage_tax_mechanic/EDG_BOH_develpment_storage_tax"
            max = 5000                          # > 0 时自动渲染进度条
            color = { 235 200 95 }
        }
    }

    # 宏分配器批量档位（可选；配置后行动作可按 tier_buttons 映射不同无头按钮）
    tiers = {
        tier = { id = "t1"   label_key = "EDG_MACRO_TIER_1"   label = "x1"  default = yes }
        tier = { id = "t5"   label_key = "EDG_MACRO_TIER_5"   label = "x5"  }
        tier = { id = "t15"  label_key = "EDG_MACRO_TIER_15"  label = "x15" }
        tier = { id = "tmax" label_key = "EDG_MACRO_TIER_MAX" label = "Max" }
    }

    # 可选：国家级工具栏快捷按钮（点击投递 country 级 custom_button）
    # toolbar_actions = {
    #     action = { id = "toggle" custom_button = "MY_BTN" label = "Toggle" color = { 160 130 70 } }
    # }

    # 可选：快捷勾选筛选器（province 作用域，ROOT = 玩家国）
    quick_filters = {
        filter = {
            id = "core"
            label_key = "EDG_MACRO_FLT_CORE"
            label = "Core"
            icon = "GFX_sort_state_core"        # 可选：筛选勾选框旁原版图标
            trigger = { is_core = ROOT }
        }
    }

    # 表格显示列：province / area / trade_good / base_tax / base_production / base_manpower
    #            development / autonomy / devastation / core / religion / culture / owner / var:<省变量名>
    #            也可写为 column = { kind = base_tax icon = "GFX_..." label = "..." } 自定义表头图标
    columns = { province area trade_good base_tax base_production base_manpower development autonomy core religion }

    default_sort = {
        column = development
        descending = yes
    }

    # 每行操作按钮（相同 group 并排紧邻；配置 `icon` 后行按钮与刷省栏直接渲染原版纯图标按钮）
    row_actions = {
        action = {
            id = "add_tax"
            group = "tax"
            label_key = "EDG_MACRO_BOH_ADD_TAX"
            label = "Add Tax"
            short_label_key = "EDG_MACRO_SHORT_ADD_TAX"
            short_label = "+Tax"
            icon = "GFX_development_button_tax" # 可选：纯图标行操作按钮（如 GFX_development_button_* / GFX_exploit_button_*）
            color = { 76 184 96 }
            allow_map_paint = yes               # 允许武装为大地图刷省画笔（默认 yes）
            allow_batch = yes                   # 允许在宏分配器一键批量施放（默认 yes）
            # 按档位绑定无头 custom_button（优先使用）
            tier_buttons = {
                t1 = "EDG_EXPAND_BOH_macro_add_tax_1"
                t5 = "EDG_EXPAND_BOH_macro_add_tax_5"
                t15 = "EDG_EXPAND_BOH_macro_add_tax_15"
                tmax = "EDG_EXPAND_BOH_macro_add_tax_max"
            }
            # 可选：若未使用档位，直接写 custom_button = "..."
            # 无头按钮未加载时的回退按钮
            fallback_button = "EDG_BOH_button_add_tax"
            # 回退至主 Mod 状态切换型按钮时可选的自动前置切换按钮
            pre_action_button = "EDG_BOH_province_control_button"
            pre_action_flag = "EDG_BOH_province_sub_flag"
            pre_action_want_set = no
        }
    }
}
```

> **重要作用域提醒**：`country_potential`、`province_potential`、`quick_filters.trigger` 均通过 `anvil-script.triggers` 编译求值，其中 `ROOT` 为玩家国家、`THIS` 在省份语境下为被评估省份（**不存在 `FROM`**），因此快捷筛选条件中请始终写 `is_core = ROOT` / `religion = ROOT`，而非 `from`。相反，在 `common/custom_gui/*.txt` 内部仍按 EU4 原生约定使用 `from`（点击玩家国）与 `THIS`（目标省份）。

---

## 三、配套权威样例（`EDG Expand` 波希米亚）

在 `EDG Expand` 中已内置完整的波希米亚发展度分配/集中宏编辑器配置：
- 无头自定义按钮（24 个，3 项发展度 × 加/减 × 4 档位）：`common/custom_gui/EDG_EXPAND_BOHCustomGui.txt`
- 宏页面配置：`edg_macro_actions/EDG_EXPAND_BOHMacroActions.txt`
- 双目录中文源：`backup_localisation/EDG_EXPAND_macro_actions_l_english.yml`（通过 `EDG Expand` 仓库内置的 `tools/transcode_mod.py encode --write` 同步生成 `localisation/replace/EDG_EXPAND_macro_actions_l_english.yml`）

---

## 四、设置项说明（`settings.toml`）

| 设置键 | 默认值 | 说明 |
|---|---|---|
| `macro_actions_hotkey` | `"Shift+M"` | 局内打开/关闭省份宏编辑器窗口的快捷键 |
| `macro_actions_config_dir` | `"edg_macro_actions"` | 跨 Mod 扫描 `*.txt` 宏页面配置的目录名 |
| `macro_actions_show_toggle_button` | `true` | 当前国家存在可用宏页面时，在屏幕右上区域显示紧凑悬浮切换按钮 |
| `macro_actions_ui_scale` | `1.0` | 宏编辑器窗口字体与控件缩放倍率（`0.75`–`2.0`） |
| `macro_actions_batch_per_frame` | `32` | 一键批量执行时每帧最多投递的原生指令数（`1`–`128`），防止单帧指令队列溢出 |
| `macro_actions_right_click_cancel_paint` | `true` | 武装刷省模式后，右键点击大地图即自动退出刷省模式 |
| `macro_actions_debug_log` | `false` | 在 `anvil.log` 输出指令投递与配置重载诊断日志 |

---

## 五、已知边界与安全保障

- **挂起与切档清理**：响应 `ANVIL_EVENT_SUSPENDED`、退出会话与切换玩家国事件，自动关闭窗口、清空未完成批量队列并解除大地图刷省拦截。
- **权限边界**：严格校验 `CSession` 可提交指令状态与非观察者玩家身份；每次投递前复验 `parent_window.potential`、`button.potential` 与 `button.trigger`。
- **渲染兼容性**：`WndProc` 仅在窗口打开或刷省武装且鼠标/键盘命中 ImGui 时拦截对应按下事件，永不吞噬按键抬起（`WM_*UP`）事件，且在 `anvil-overlay` 激活时完全让渡输入。
