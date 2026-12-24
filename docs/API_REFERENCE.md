# EDG Expand Core (`edg-expand-core`) 统一接口参考手册

本文档汇总一体化插件 **`edg-expand-core`**（EU4 1.37.5 Steam x64 + Anvil API 2）全部 6 个内置 `[[modules]]` 面向 Mod 作者开放的脚本 Effect、Trigger、补丁 DSL、配置文件与本地化接口，作为总览速查手册使用。各模块底层实现细节可进一步查阅同目录下的分模块文档。

---

## 总览速查表

| 模块 (`[[modules]]`) | 玩法影响 | 对外接口 / 配置入口 | 详细分文档 |
|---|---|---|---|
| **通用守卫** | — | `has_dlc = "anvil:edg-expand-core"`（无插件环境降级判断） | — |
| `edg_script_ext` | `true` | Effect：`edg_add_value_from_var`、`edg_transfer_var`、`edg_eval_var`<br>Trigger：`edg_check_var_expr` | [edg_script_ext.md](edg_script_ext.md) |
| `edg_power_rules` | `true` | Effect：`edg_set_dip_upkeep_rule` | [edg_power_rules.md](edg_power_rules.md) |
| `edg_building_actions` | `true` | `common/on_actions/*.txt`：`on_built` / `on_destroyed` / `on_obsolete` / `on_construction_started` / `on_construction_canceled`<br>Trigger：`edg_action_building` | [edg_building_actions.md](edg_building_actions.md) |
| `edg_mod_patcher` | `true` | 目录：`edg_anvil_patches/{missions,events,decisions,common/*}/*.txt` | [edg_mod_patcher.md](edg_mod_patcher.md) |
| `edg_special_units` | `true` | 目录：`common/edg_special_units/*.txt`<br>Effect：`edg_special_units_spawn`、`edg_special_units_recruit`、原生 `create_unit_forcelimit_percentage`<br>Trigger：原生 `num_of_special_units` | 本文第四节 |
| `edg_map_modes` | `false`（铁人兼容） | 目录：`edg_map_modes/*.txt`（特有修正与建筑配置）+ 3 个内置地图模式 | [edg_map_modes.md](edg_map_modes.md) |
| `edg_engine_fixes` | `false`（铁人兼容） | 零配置自动生效（修复原版重复本地化 `_alloca` 栈溢出闪退） | — |

### 统一无插件守卫

```paradox
has_dlc = "anvil:edg-expand-core"
```

---

## 一、原生脚本原语（`edg_script_ext`）

所有数值运算全程使用 **千分比定点数（`×1000 int64_t`）** + 128 位安全乘除（零浮点，保证联机确定性），写回 EU4 变量时按 `int32_t`（`±2,147,483.647`）饱和钳位，除零/模零安全返回 `0`。

### 1.1 `edg_add_value_from_var`（线性管线写入资源/变量/进度条）

```paradox
edg_add_value_from_var = {
    target = adm_power          # 必填（或写 target_var / power_type）；支持 var:<名> 回写变量
    mode = add                  # 可选：add（默认）| set；也支持 set = yes
    # mechanic = ...            # 仅 target = government_power 时可选
    # power_type = ...          # 仅 target = government_power 时使用

    from = ROOT                 # 可选：来源作用域，默认 THIS（支持任意 EU4 原生作用域）
    var = my_var                # 初始值：var = <名> | export = <键> | base = <常量>
    default = 0                 # 可选：源缺失时的兜底值

    # 顺序运算管线（支持常量 / var:<名> / export:<键> / var:<作用域>.<名>）
    add = 10                    # 别名：add_var / add_export
    sub = var:penalty           # 别名：subtract / sub_var / sub_export
    mult = 1.5                  # 别名：multiply / mult_var / mult_export
    div = var:divisor           # 别名：divide / div_var / div_export
    abs = no                    # 可选：取绝对值
    negate = no                 # 可选：取反
    round = none                # 可选：none | floor | ceil | nearest(round) | trunc

    min = 0                     # 最终上下限（支持 min_var / min_export / max_var / max_export）
    max = 500
    hidden = no                 # 可选：yes 静默执行
    tooltip = MY_LOC_KEY        # 可选：自定义本地化提示键
}
```

- **支持的 `target`**：`treasury`（`ducats`/`cash`/`gold`）、`adm_power`（`adm`）、`dip_power`（`dip`）、`mil_power`（`mil`）、`prestige`、`legitimacy`、`republican_tradition`、`horde_unity`、`devotion`、`meritocracy`、`reform_progress`（`government_reform_progress`）、`government_power`（`gov_power`）、`stability`、`army_tradition`、`navy_tradition`、`corruption`、`war_exhaustion`、`manpower`、`absolutism`、`var:<变量名>`。
- **支持的 `export`**：全部 EU4 原生 `export_to_variable` 国家/省份键，外加 `modifier:<修正键>`、`gov_power:<进度条名>`、`gov_power:<机制名>/<进度条名>`（或冒号 `:` 分隔）、`trigger_value:<触发器名>`。

### 1.2 `edg_transfer_var`（跨作用域变量搬运）

```paradox
edg_transfer_var = {
    from = owner                # 可选：来源作用域，默认 THIS
    to = THIS                   # 可选：目标作用域，默认 THIS
    var = global_dev            # 来源变量名（或写 export = total_development 直接导出）
    as = emp_step               # 可选：目标变量名；省略时默认与 var 同名

    mode = set                  # 可选：set（默认）| add | sub | mult | div
    default = 0                 # 可选：来源缺失兜底值
    round = none                # 可选：none | floor | ceil | nearest | trunc
    min = 0                     # 可选：下限钳位
    max = 1000                  # 可选：上限钳位
    hidden = yes                # 可选：默认 yes（填 tooltip 时自动变为 no）
    tooltip = MY_LOC_KEY        # 可选：自定义本地化键
}
```

### 1.3 `edg_eval_var`（公式求值、局部变量与多变量写入）

```paradox
edg_eval_var = {
    # 可选：作用域别名表（供 expr 内 var:ov.xxx / export:ov.xxx 使用）
    scopes = {
        ov = overlord
        tgt = event_target:edg_target
    }

    # 可选：栈上临时局部变量（按书写顺序求值，不写入存档变量表）
    let = {
        base_inc = "export:ROOT.monthly_income * 0.5 + var:ov.tax_bonus"
        denom = "max(1, var:tgt.total_cities)"
    }

    # 单变量写入（支持 to = ROOT 或直接 var = ROOT.my_result）
    to = THIS
    var = my_result
    mode = set                  # 可选：set（默认）| add | sub
    expr = "clamp(floor(base_inc / denom) + (var:bonus > 0 ? 10 : 0), 0, 100)"

    # 多变量顺序落盘写入（支持跨作用域前缀，如 ROOT.res_b）
    set = {
        res_a = "base_inc * 2"
        ROOT.res_b = "var:res_a + 10"
    }

    round = none                # 可选：便捷后处理
    min = 0                     # 可选
    max = 100                   # 可选
    hidden = yes                # 可选：默认 yes
    tooltip = MY_LOC_KEY        # 可选
}
```

### 1.4 `edg_check_var_expr`（Trigger 块内只读实时公式比较）

```paradox
# 完整块写法
edg_check_var_expr = {
    scopes = { ov = overlord }
    let = { threshold = "export:ov.total_development * 0.25 + 50" }
    expr = "(var:my_score + export:prestige * 0.5) >= threshold && exists(var:my_score)"
    hidden = no                 # 可选：默认 no（顶层二元比较自动展示左右实时值，支持 NOT = {} 反显）
    tooltip = MY_CHECK_LOC      # 可选：自定义本地化键
}

# 简写形态
edg_check_var_expr = "var:my_score >= export:ROOT.monthly_income * 2"
```

### 1.5 公式语言支持清单（`edg_eval_var` / `edg_check_var_expr` 共用）
- **运算符**：`()`、一元 `- !`、`* / %`、`+ -`、`== != < <= > >=`、`&& ||`（短路求值）、三元 `cond ? a : b`。
- **内置函数**：`floor(x)`、`ceil(x)`、`round(x)`、`trunc(x)`、`abs(x)`、`min(a, b, ...)`、`max(a, b, ...)`、`clamp(x, lo, hi)`、`if(cond, a, b)`、`exists(var:x)`、`default(var:x, fallback)`。
- **链式作用域**：`var:` 与 `export:` 均支持多级链式前缀，如 `var:ROOT.overlord.my_var`、`export:owner.capital_scope.development`、`var:event_target:foo.score`。

---

## 二、外交维护与君主点数规则（`edg_power_rules`）

通过挂钩 `CCountry::CalcMonthlyPowerExpenses` 与 `alert_over_diplomatic_relations`，同步月度结算、顶栏/宫廷悬停明细、宫廷 `+X` 数值、攒点倒计时与顶部红旗警报。规则存入原生国家变量表，天然兼容存读档与 `change_tag`。

### `edg_set_dip_upkeep_rule`

```paradox
edg_set_dip_upkeep_rule = {
    min_monthly_dip = 3             # 整数：月度外交点保底值（<= -999 关闭保底）
    floor_mode = relations_only     # relations_only（默认，仅裁剪超限惩罚）| total_net（强保底）
    ignore_over_limit = no          # yes/no（别名 no_penalty）：yes 完全免除外交关系超限扣点
    penalty_multiplier = 1.0        # 定点数（别名 penalty_scale）：超限扣点缩放倍率
    max_penalty = -1                # 整数：超限扣点封顶上限（负数取消上限）
    tooltip_key = MY_RELIEF_LOC     # 可选（别名 tooltip）：悬停减免明细本地化键；default/none 恢复默认
    reset = no                      # yes 先清空既有字段再应用本块（默认增量合并）
    clear = no                      # yes 彻底清除该国全部外交维护规则
}
```

- **默认悬停本地化键**：`EDG_DIP_UPKEEP_WAIVED`（免除）、`EDG_DIP_UPKEEP_FLOOR_RELIEF`（保底）、`EDG_DIP_UPKEEP_RELIEF`（通用兜底）。
- **效果自动描述本地化键**：`EDG_SET_DIP_UPKEEP_FLOOR_DESC`（支持 `$VAL$`）、`EDG_SET_DIP_UPKEEP_WAIVED_DESC`、`EDG_SET_DIP_UPKEEP_CLEAR_DESC`。

---

## 三、键级脚本覆写与注入（`edg_mod_patcher`）

在任意 Mod 根目录创建 `edg_anvil_patches/` 目录（`.txt` 后缀），支持四大域：`missions/`、`events/`、`decisions/`、`common/<子目录>/`（含专用累加域 `common/on_actions/`）。

### 3.1 文件级可选头指令

```paradox
@target = "00EDG_BOHMissions.txt"   # O(1) 直达目标文件
@if_mod = "归墟之门"                 # 按 .mod 的 name 守卫
@if_workshop = "3047072888"         # 按 remote_file_id 守卫
```

### 3.2 操作符与选择器

| 操作符（`TRY_*` 版本未命中时静默跳过） | 语义 |
|---|---|
| `REPLACE:<sel> = <val\|block>` | 原地整体替换目标语句或块 |
| `REPLACE_OR_CREATE:<sel> = <val\|block>` | 存在则替换，不存在则末尾新建 |
| `INJECT:<sel> = { ... }` | 向目标 `{ ... }` 块末尾追加 |
| `PREPEND:<sel> = { ... }` | 向目标 `{ ... }` 块开头插入 |
| `PATCH:<sel> = { ... }` | 进入目标 `{ ... }` 块内部局部改写 |
| `REMOVE:<sel>`（别名 `DELETE:`） | 删除目标语句或块 |
| `REMOVE_VALUE:<sel> = { v1 v2 }` | 从目标列表块中删除指定标量值 |

- **选择器**：点号路径（`mission_1.effect`）、文件谓词（`on_monthly_pulse[file=EDG_H04OnActions.txt]` / `[file=*]`）、属性谓词（`option[name=xxx]`）、子块包含谓词（`if[has=my_flag]`）、1-based/负数序号（`option[1]`、`option[-1]`）。
- **`common/on_actions/` 规则**：顶层纯 `INJECT` 自动写入独立虚拟累加文件；原地改写/覆写/删除必须通过 `[file=...]` 或 `@target` 显式点名目标文件。

---

## 四、独立实例级特殊兵种框架（`edg_special_units`）

### 4.1 兵种定义文件（`common/edg_special_units/*.txt`）

多文件按 Mod 加载顺序与文件名升序加载，同名 `<unit_id>` 按字段增量合并：

```paradox
EDG_war_wagon = {
    branches = { infantry }                     # 允许招募分支：infantry / cavalry / artillery
    static_modifier = EDG_war_wagon_base        # 联队基础静态修正
    modifier_flag = is_EDG_war_wagon_modifier   # 联队专属修正旗标（国家/事件修正中写 <flag> = yes 仅影响该兵种）
    band = revolutionary_guard                  # 复用的原版底条槽位
    army_band_gfx = "GFX_EDG_war_wagon_band"    # 军队面板自定义底条（330x57 DXT5）
    reorg_band_gfx = "GFX_EDG_war_wagon_reorg"  # 重组窗口自定义底条（321x42 DXT5）
    title_key = "EDG_WAR_WAGON_NAME"            # 联队标题本地化键
    macro_name_key = "EDG_WAR_WAGON_MACRO"      # 宏建造器行名键（可选，默认回退 title_key）
    affects_only_key = "EDG_WAR_WAGON_ONLY"     # 专属修正黄色说明行本地化键
    allow_country_modifier = EDG_war_wagon_allow_country       # 国家招募许可（estates_preload）
    allow_province_modifier = EDG_war_wagon_allow_province     # 省份招募许可（可选）
    capacity_modifier = EDG_war_wagon_capacity                 # 固定数量上限（type = privileges）
    force_limit_fraction_modifier = EDG_war_wagon_fl_fraction  # 陆军上限占比（type = loyalty）
    macro_recruit = yes                         # 是否生成宏建造器行（默认 yes）
    recruit_zero_ducats = no                    # 是否免除金币费（默认 no）
    recruit_costs = {                           # 宏建造器每联队额外消耗（可选）
        mil_power = 10
        prestige = 2
        variable:EDG_war_wagon_supply = 5
    }
}
```

- **`recruit_costs` 内置资源（14 种）**：`adm_power`（`adm`）、`dip_power`（`dip`）、`mil_power`（`mil`）、`prestige`、`legitimacy`（`republican_tradition`/`horde_unity`）、`devotion`、`meritocracy`、`army_tradition`、`navy_tradition`、`corruption`（增加）、`war_exhaustion`（增加）、`patriarch_authority`、`piety`、`stability`，以及任意国家变量 `variable:<变量名>`。

### 4.2 特殊兵种脚本接口

```paradox
# 1. 无条件直刷（忽略许可/上限/recruit_costs；国家作用域刷在首都，省份作用域刷在当前省）
edg_special_units_spawn = "EDG_war_wagon infantry 2"

# 2. 受许可与动态上限约束招募（超额自动截断至剩余上限）
edg_special_units_recruit = "EDG_war_wagon infantry 2"

# 3. 原生按陆军上限比例刷兵（已完整接通自定义 special_unit_category）
capital_scope = {
    create_unit_forcelimit_percentage = {
        type = infantry
        special_unit_category = EDG_war_wagon
        special_unit_forcelimit_modifier = 0.05
    }
}

# 4. 原生触发器（已接通自定义 special_unit_category）
num_of_special_units = {
    special_unit_category = EDG_war_wagon
    value = 2
}
```

---

## 五、只读自定义地图模式（`edg_map_modes`）

位于小地图第 4 标签页，不改游戏校验和，完全兼容铁人与联机：
1. **核心地图（`edg-map-modes.cores`）**：全核心 / 自治核心 / 他国占领核心 / 永宣 / 临宣五色分级，支持点选省份切换目标国家。
2. **特有修正与建筑（`edg-map-modes.special`）**：扫描全部已启用 Mod 的 `edg_map_modes/*.txt`（支持游戏内热重载）。
3. **提升发展度次数（`edg-map-modes.dev_clicks`）**：只读直读 `CProvince` 内部提升发展度计数，支持负值红梯度与正值绿梯度。

### `edg_map_modes/*.txt` 配置格式

```paradox
entry = {
    id = "EDG_road_network"
    type = building                         # building | modifier | trigger
    key = "EDG_road_network"
    label_key = "building_EDG_road_network" # 优先从游戏本地化读取
    label = "Road Network"                  # 找不到 label_key 时的英文兜底
    color = { 235 205 40 }
}
```

---

## 六、非玩法引擎稳定性修复（`edg_engine_fixes`）

零配置自动生效（`affects_gameplay = false`，兼容铁人与联机）：
- 修复 EU4 原版加载多份大型本地化文件时因重复键查重循环内反复 `_alloca` 导致的栈溢出闪退（`0xC00000FD`），并显著加速本地化加载阶段。

---

## 七、原生建筑生命周期事件总线（`edg_building_actions`）

基于共享底座 `core::OnActionEngine`，**直接写在任意 Mod 的 `common/on_actions/*.txt` 中**（零额外目录、原生支持多文件累加、`events = {}`、`random_events = {}` 与直接写 Effect、`error.log` 零警告、建筑 Tooltip 零污染）。

- **支持的 5 个键**：`on_built`、`on_destroyed`、`on_obsolete`、`on_construction_started`、`on_construction_canceled`（作用域：`ROOT/THIS` = 省份，`FROM` = 所属/建造国家）。
- **上下文触发器 `edg_action_building`**：可在回调内精准识别触发建筑（即使在 `on_destroyed` / `on_construction_canceled` 时）：
  ```paradox
  edg_action_building = temple
  edg_action_building = {
      buildings = "temple cathedral"
      is_manufactory = no
      min_cost = 100
      max_cost = 500
  }
  ```

---

## 八、统一配置项（`settings.toml`）

所有开关与调试项均可在游戏内 Anvil 覆盖层直接管理：
- **模块独立开关**：`edg_mod_patcher`、`edg_special_units`、`edg_script_ext`、`edg_power_rules`、`edg_building_actions`、`edg_map_modes`、`edg_engine_fixes`。
- **常用诊断项**：`script_ext_debug_log`、`building_actions_debug_log`、`mod_patcher_dir`、`mod_patcher_dump_patched`、`mod_patcher_verbose_log`、`special_units_definition_dir`、`map_modes_dev_clicks_max` 等。
