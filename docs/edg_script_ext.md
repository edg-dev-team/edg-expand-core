# EDG Script Extensions（`edg-expand-core` 内置模块：`edg_script_ext`）

面向 Europa Universalis IV 1.37.5（Steam x64）与 Anvil Plugin API 2（`>=1.28.0`）的原生 C++20 自定义脚本原语模块（隶属一体化插件 `edg-expand-core`）。

## 架构概览

| 文件 | 职责 |
| --- | --- |
| `src/core/effect_engine.hpp/.cpp` | 全插件共享的自定义 `CEffect` 注册与块解析底座（支持 1 层嵌套子块 `scopes`/`let`/`set`，解析期编译 AST，运行期零字符串解析） |
| `src/core/trigger_engine.hpp/.cpp` | 全插件共享的自定义 `CTrigger` 注册与块解析底座（挂钩 `trigger_read_trigger`，支持编译期 AST、运行期 `Evaluate`、动态 Tooltip 与 `NOT = {}` 反显） |
| `src/core/text_utils.hpp` + `src/core/localisation.hpp` | 跨模块共享的纯 C++20 定点数/字符串工具与 Mei UTF-8 本地化辅助 |
| `src/core/game_layout.hpp/.cpp` + `src/core/game_bridge.hpp` | 共享 EU4 偏移真源、SEH 读写、`GameString`、作用域解析与国家变量桥接 |
| `src/modules/edg_script_ext/value_expr.hpp` | 纯 C++20 确定性定点数（×1000 `int64_t`）顺序管线（零游戏依赖，可直接做单元测试） |
| `src/modules/edg_script_ext/formula_expr.hpp` | 纯 C++20 确定性定点数中缀公式编译器与字节码 VM（四则/取模/比较/逻辑/三元/数学函数/局部变量，零游戏依赖） |
| `src/modules/edg_script_ext/formula_runtime.hpp` | `edg_eval_var` 与 `edg_check_var_expr` 共享的 `scopes` 别名与 `let` 局部变量运行期桥接 |
| `src/modules/edg_script_ext/script_bridge.hpp` | `edg_script_ext` 专用链式作用域解析、原生 `export_to_variable` 查表、修正导出、政府机制进度条与核心资源写入 |
| `src/modules/edg_script_ext/effect_add_value_from_var.hpp` | `edg_add_value_from_var` 实现与中英双语动态 Tooltip |
| `src/modules/edg_script_ext/effect_transfer_var.hpp` | `edg_transfer_var` 跨作用域变量搬运与快捷赋值/累加 |
| `src/modules/edg_script_ext/effect_eval_var.hpp` | `edg_eval_var` 公式计算、局部变量、多变量 `set = {}` 写入与游戏数据直接导出 |
| `src/modules/edg_script_ext/trigger_check_var_expr.hpp` | `edg_check_var_expr` Trigger 块只读实时公式比较与动态 Tooltip（支持 `NOT = {}`） |
| `src/modules/edg_script_ext/primitive_logic.hpp` | P1~P5 零依赖纯逻辑核心（焚掠点数/军科衰减计算、动态 `#` 编号插值与二进制拆解、施工类型掩码、兵种选择器） |
| `src/modules/edg_script_ext/effect_raze_province.hpp` | `edg_raze_province`（单省/全境参数化焚掠）与 `edg_can_raze_province`（资格实时判定） |
| `src/modules/edg_script_ext/effect_sync_dynamic.hpp` | `edg_sync_dynamic_modifier`（`tier`/`binary` 动态修正同步）、`edg_sync_dynamic_flag` 与 `edg_has_dynamic_flag` |
| `src/modules/edg_script_ext/trigger_province_queries.hpp` | `edg_subject_chain_holds`（任意深度递归宗主链持有判定）与 `edg_has_any_construction`（省份在建状态位掩码检测） |
| `src/modules/edg_script_ext/effect_manipulate_units.hpp` | `edg_manipulate_units`（公式驱动陆海军批量生成 `spawn`、移除 `kill`、原地升级改装 `refit`、比例俘获 `capture`） |
| `src/modules/edg_script_ext/edg_script_ext.cpp` | 模块入口，注册自定义 Effect/Trigger 并订阅模块级挂起事件 |

后续新增**无状态脚本原语**（不额外 Hook 业务结算逻辑）时，在 `src/modules/edg_script_ext/` 下新增 `effect_<name>.hpp` 并在 `edg_script_ext.cpp` 调用 `EffectEngine::instance().register_effect(...)`；若涉及有状态规则与结算 Hook，请放入 `edg_power_rules`（详见 [DEVELOPMENT_CONVENTIONS.md](DEVELOPMENT_CONVENTIONS.md)）。

## `edg_add_value_from_var` 完整语法

```txt
edg_add_value_from_var = {
    # 1. 写入目标（必填，除非指定了 target_var 或 power_type）
    target = adm_power          # 支持见下方目标列表；写 var:<name> 可直接回写脚本变量
    mode = add                  # 可选：add（默认，增量）| set（直接设为计算结果）；也支持 set = yes

    # 政府机制进度条专用参数（仅 target = government_power 时）
    # mechanic = ...            # 政府机制名（省略时自动在当前国家所有激活机制中匹配 power_type）
    # power_type = ...          # 进度条名（若该机制仅含 1 条进度条则可省略）

    # 2. 数据源与来源作用域
    from = ROOT                 # 可选：默认 THIS；支持 EU4 原生任意作用域（ROOT/FROM/PREV/owner/overlord/emperor/event_target:xxx/FRA 等）
    var = my_var                # 初始值来源：脚本变量（也可写 export = legitimacy 或 base = 10）
    default = 0                 # 可选：源变量/导出值不存在时的兜底数值

    # 3. 运算管线（按块内书写顺序执行，支持重复组合；所有运算均支持 常量 / var:<名> / export:<键> / var:<作用域>.<名>）
    add = 10                    # 也支持 add_var / add_export
    sub = var:penalty           # 也支持 subtract / sub_var / sub_export
    mult = 1.5                  # 也支持 multiply / mult_var / mult_export
    div = var:divisor           # 也支持 divide / div_var / div_export（除零安全跳过）
    abs = no                    # 可选：yes 取绝对值
    negate = no                 # 可选：yes 取反
    round = none                # 可选：none（保留3位小数）/ floor / ceil / nearest(round) / trunc

    # 4. 最终上下限（无论写在块中何处，均在运算末尾生效；如需中途截断可用 clamp_min / clamp_max）
    min = 0                     # 也支持 min_var / min_export
    max = 500                   # 也支持 max_var / max_export

    # 5. Tooltip 控制
    hidden = no                 # 可选：yes 静默执行不生成 tooltip
    tooltip = MY_LOC_KEY        # 可选：使用自定义本地化键覆盖自动生成的 tooltip
}
```

### 支持的 `target` 目标

* **首批核心目标**：`treasury`（别名 `ducats`/`cash`/`gold`）、`adm_power`（`adm`）、`dip_power`（`dip`）、`mil_power`（`mil`）、`prestige`、`legitimacy`、`reform_progress`（`government_reform_progress`）、`government_power`（`gov_power`）、`var:<变量名>`（或 `target_var = <变量名>`）。
* **附加国家属性**：`stability`、`republican_tradition`、`horde_unity`、`devotion`、`meritocracy`、`army_tradition`、`navy_tradition`、`corruption`、`war_exhaustion`、`manpower`、`absolutism`。
* **直接省份属性（P4，省份作用域）**：`base_tax`、`base_production`（`base_prod`）、`base_manpower`（`base_mp`）、`local_autonomy`（`autonomy`）、`devastation`（均支持 `mode = add | set` 与上下限钳位，其中三类基础发展度保底不低于 `1`）。

### 支持的 `export` 临时导出

直接接入 EU4 原生 `export_to_variable` 国家/省份查表，支持游戏内所有标准导出键（如 `legitimacy`、`treasury`、`monthly_income`、`adm_power`、`prestige`、`total_development`、`num_of_cities`、`absolutism`、`reform_progress` 等），并额外支持：
* `modifier:<修正键>`（如 `export:modifier:discipline`、`export:modifier:raze_power_gain`）
* `gov_power:<进度条名>`、`gov_power:<机制名>/<进度条名>` 或 `gov_power:<机制名>:<进度条名>`
* **省份直读快速导出（P4）**：`base_tax`、`base_production`、`base_manpower`、`development`、`local_autonomy`、`devastation`、`loot`（`remaining_loot`）
* **国家级省份发展度高速聚合导出（P4，免全图脚本遍历）**：
  * 自有省份汇总：`owned_base_tax`、`owned_base_production`、`owned_base_manpower`、`owned_development`
  * 已占领敌方省份汇总（`controller == THIS && owner != THIS`）：`occupied_enemy_base_tax`、`occupied_enemy_base_production`、`occupied_enemy_base_manpower`、`occupied_enemy_development`、`occupied_enemy_provinces`

---

## `edg_transfer_var` 完整语法（跨作用域变量搬运）

```paradox
edg_transfer_var = {
    from = owner            # 可选：来源作用域，默认 THIS（支持 ROOT/FROM/PREV/owner/overlord/capital_scope/event_target:xxx/TAG）
    to = THIS               # 可选：目标作用域，默认 THIS
    var = global_dev        # 来源变量名（也可写 export = total_development 直接跨作用域导出）
    as = emp_step           # 可选：目标变量名；省略时默认与 var 同名

    mode = set              # 可选：set（默认）| add | sub | mult | div
    default = 0             # 可选：来源缺失时的兜底值
    round = none            # 可选：none | floor | ceil | nearest | trunc
    min = 0                 # 可选：下限钳位（常量 / var: / export:）
    max = 1000              # 可选：上限钳位
    hidden = yes            # 可选：默认 yes（填 tooltip 时自动变为 no）
    tooltip = MY_LOC_KEY    # 可选：自定义本地化提示键
}
```

---

## `edg_eval_var` 完整语法（公式求值与多变量写入）

```paradox
edg_eval_var = {
    # 可选：作用域别名（供 expr 内 var:ov.xxx / export:ov.xxx 使用）
    scopes = {
        ov = overlord
        tgt = event_target:edg_target
    }

    # 可选：栈上临时局部变量（按顺序求值，不污染存档变量表）
    let = {
        base_inc = "export:ROOT.monthly_income * 0.5 + var:ov.tax_bonus"
        denom = "max(1, var:tgt.total_cities)"
    }

    # 单变量写入（to 可省略，也支持直接写 var = ROOT.my_result）
    to = THIS
    var = my_result
    mode = set              # 可选：set（默认）| add | sub
    expr = "clamp(floor(base_inc / denom) + (var:bonus > 0 ? 10 : 0), 0, 100)"

    # 也支持同一块内顺序写入多个存档变量（支持跨作用域前缀，如 ROOT.res_b）
    set = {
        res_a = "base_inc * 2"
        ROOT.res_b = "var:res_a + 10"
    }

    round = none            # 可选：便捷后处理
    min = 0                 # 可选
    max = 100               # 可选
    hidden = yes            # 可选：默认 yes
    tooltip = MY_LOC_KEY    # 可选
}
```

---

## `edg_check_var_expr` 完整语法（Trigger 块只读实时比较）

```paradox
# 完整块写法（支持 scopes / let / tooltip / hidden）
edg_check_var_expr = {
    scopes = {
        ov = overlord
    }
    let = {
        threshold = "export:ov.total_development * 0.25 + 50"
    }
    expr = "(var:my_score + export:prestige * 0.5) >= threshold && exists(var:my_score)"
    hidden = no             # 可选：默认 no（顶层比较表达式自动展示左右实时值，并支持 NOT = {} 反显）
    tooltip = MY_CHECK_LOC  # 可选：自定义本地化键
}

# 简写形态（直接写公式字符串）
edg_check_var_expr = "var:my_score >= export:ROOT.monthly_income * 2"
```

### 公式引擎支持的运算符与内置函数
* **运算符**：`()`、一元 `- !`、`* / %`、`+ -`、`== != < <= > >=`、`&& ||`（短路求值）、三元 `cond ? a : b`。
* **内置函数**：`floor(x)`、`ceil(x)`、`round(x)`、`trunc(x)`、`abs(x)`、`min(a, b, ...)`、`max(a, b, ...)`、`clamp(x, lo, hi)`、`if(cond, a, b)`、`exists(var:x)`、`default(var:x, fallback)`。
* **链式作用域**：`var:` 与 `export:` 均支持多级链式前缀（如 `var:ROOT.overlord.my_var`、`export:owner.capital_scope.development`、`var:event_target:foo.score`）。
* **联机确定性**：全链路千分比定点数（`×1000 int64_t` + 128 位安全 `mul_div_i64`），除零/模零安全返回 `0` 并限流记日志，写回变量按 `int32_t`（`±2,147,483.647`）饱和钳位。

### 无插件守卫

```paradox
has_dlc = "anvil:edg-expand-core"
```

---

## `edg_raze_province` 与 `edg_can_raze_province`（P1：参数化省份焚掠原语）

将原版封闭在省界面按钮中的“焚掠省份”机制开放为通用脚本原语，支持**单省焚掠**与**国家全境一键焚掠（`all_eligible = yes`）**，精确接入原版 `raze_power_gain` 修正与军科衰减公式，并允许自由开关冷却修正、核心要求与额外奖励。

```paradox
# Effect（支持省份作用域单省执行，或国家作用域 all_eligible = yes 批量执行）
edg_raze_province = {
    who = ROOT                      # 可选：受益/执行国家，默认当前国家或省份 owner
    all_eligible = no               # yes：在国家作用域一键焚掠所有满足资格的自有省份

    # 资格控制
    check_eligibility = yes         # no：跳过资格校验强制结算
    allow_core = no                 # yes：允许焚掠已拥有完整核心的省份
    ignore_cooldown = no            # yes：无视 province_razed 修正与 20 年内部时间戳冷却
    require_controlled = yes        # 是否要求由执行国控制
    require_owned = yes             # 是否要求由执行国拥有
    min_development = 4             # 最低总发展度门槛（默认 >= 4 且至少一项 > 1）

    # 冷却修正与时间戳控制
    apply_cooldown_modifier = yes   # no：不添加 province_razed 冷却修正（默认同步跳过 20 年时间戳锁定）
    cooldown_modifier = province_razed # 可选：自定义冷却修正名
    cooldown_days = 7300            # 可选：冷却修正持续天数（默认 20 年 = 7300 天）
    # update_raze_timestamp = yes   # 可选：显式覆盖内部 last_razed 时间戳写入行为

    # 产出公式与扩展奖励（支持 scopes = {} / let = {}）
    use_raze_power_gain = yes       # 是否计入国家的 raze_power_gain 修正
    respect_mil_tech_decay = yes    # 是否应用原版军科 > 3 后的每级 -4%（上限 -80%）衰减
    base_power_per_dev = 25         # 每点被焚掠发展度基础君主点（默认 25）
    power_multiplier = "1.0"        # 常量或公式：最终君主点倍率
    # dev_reduce_ratio = 0.333      # 可选：覆盖原版 (dev + 1) / 3 削减比例
    devastation = 10                # 增量荒废度（默认 +10）
    remove_loot = yes               # 是否一并提取省份剩余战利品金币
    unity_per_dev = 0.5             # 每点被焚掠发展度提供的部落团结/正统性（默认 +0.5）
    gold_per_dev = 0                # 每点被焚掠发展度额外提供的金币
    grant_core = none               # none（默认）| territorial（自治核心）| full（完整核心）
    fire_on_raze = yes              # 是否原生派发省份级 on_raze 钩子

    save_razed_dev_to = my_dev_var  # 可选：将本次累计焚掠总发展度写入国家变量
    save_razed_count_to = my_cnt    # 可选：将本次累计焚掠省份数写入国家变量
    hidden = no
    tooltip = MY_RAZE_TT
}

# Trigger（省份作用域检测单省，或 any_owned = yes 检测全国是否存在可焚掠省份）
edg_can_raze_province = {
    who = ROOT
    any_owned = no                  # yes：全国拥有省中存在至少 1 个可焚掠省即返回真（每帧 O(N) 内存直读）
    allow_core = no
    ignore_cooldown = no
    require_controlled = yes
    require_owned = yes
    min_development = 4
    cooldown_modifier = province_razed
}
```

---

## `edg_sync_dynamic_modifier`、`edg_sync_dynamic_flag` 与 `edg_has_dynamic_flag`（P2：运行期 `#` 动态键名插值）

使用 `#` 作为运行期整数占位符（可位于前缀、中缀或后缀），自动结合 `formula_expr` 公式引擎完成动态修正档位/二进制位拆解及动态索引 Flag 同步，彻底消除多段 `if/else_if` 与二进制折半 `while` 循环。

```paradox
# 1. 动态修正同步（支持国家修正、普通省份修正与永久省份修正）
edg_sync_dynamic_modifier = {
    to = THIS                       # 可选：目标国家或省份作用域
    pattern = "EDG_SMO_revolution_rank_modifier_#"
    mode = binary                   # tier（单档互斥 [min..max]）| binary（二进制位 1,2,4..max_bit 组合）
    expr = "var:EDG_SMO_revolution_rank"
    min = 1                         # tier 模式最低档（默认 1）
    max = 64                        # tier 模式最高档；binary 模式为最高二次幂位（如 64 -> 1..64，最大表达 127）
    clamp = yes                     # 超出上限时是否钳位至上限（no 则对 tier 越界时仅清空）
    duration = -1                   # 持续天数（默认 -1 永久）
    permanent = no                  # 省份修正专用：yes 挂为永久省份修正
    hidden_modifier = no            # 是否作为隐藏修正挂载
    # scope_type = country          # 可选：country | province 强制指定目标层级
    hidden = yes
}

# 2. 动态索引 Flag 置位/清理（支持单步清空旧槽位区间 + 置位新槽位）
edg_sync_dynamic_flag = {
    to = THIS
    pattern = "EDG_BOH_tarot_card_index_link_#_flag"
    clear_min = 0                   # 可选：先批量清除 [clear_min..clear_max] 范围内的同名模式 flag
    clear_max = 21
    index = "var:EDG_BOH_tarot_card_index"  # 公式求值目标编号（若仅需清空区间可省略 index）
    action = set                    # set（默认，置位）| clear（仅清除 index 对应 flag）
}

# 3. 动态索引 Flag 实时查询 Trigger
edg_has_dynamic_flag = {
    from = ROOT                     # 可选：查询目标作用域，默认当前作用域
    pattern = "EDG_BOH_tarot_unlocked_#_flag"
    index = "var:EDG_BOH_check_card_id"
}
```

---

## `edg_subject_chain_holds` 与 `edg_has_any_construction`（P3：高速指针链与省份状态触发器）

```paradox
# 1. 任意层级递归属国链持有判定（省份与国家作用域双栖，自带环路保护）
# 简写：edg_subject_chain_holds = ROOT
edg_subject_chain_holds = {
    who = ROOT                      # 顶层宗主作用域
    max_depth = 8                   # 最大向下穿透属国层级（默认 8 层，覆盖“附庸的附庸的殖民领”）
    include_self = yes              # 是否包含宗主自身（默认 yes）
    include_tributary = no          # 是否将朝贡国等 sovereign 属国计入链条（默认 no，对齐 non_sovereign 语义）
    require_controlled = no         # 省份作用域下是否同时要求控制权也在该宗主链内
}

# 2. 省份在建工程高速位掩码判定
# 简写：edg_has_any_construction = yes / no
edg_has_any_construction = {
    # 默认检测全部民事/行政建造项：building / great_project / missionary / core / culture / canal / colonize / terraform
    # include = "building great_project"    # 可选：仅检测指定类别（支持 army / navy / all / civil / military）
    exclude = "missionary culture"          # 可选：排除指定类别
    include_military = no                   # yes：将征兵（army）与造船（navy）一并纳入检测
    by_owner_only = yes                     # 是否仅统计省份当前 owner 发起的建造
}
```

---

## `edg_manipulate_units`（P5：公式驱动陆海军批量生成 / 移除 / 原地改装 / 比例俘获）

```paradox
edg_manipulate_units = {
    mode = spawn                    # spawn（生成）| kill（按量移除）| refit（杀旧换新升级）| capture（按比例/数量夺取）
    owner = ROOT                    # 获得/操作部队的国家，默认当前作用域国家
    where = capital_scope           # 目标省份（支持作用域链或直接写省份数字 ID 如 where = 101；默认当前省或首都）
    # from = FROM                   # capture 模式专用：被夺取船只/部队的来源国家

    # 兵种分类：infantry | cavalry | artillery | heavy_ship | light_ship | galley | transport | any | all_land | all_navy
    unit_category = heavy_ship
    # to_unit_category = heavy_ship # refit 模式可选：跨兵种改装时的目标分类
    # 支持全部 23 类原版特殊兵种：man_of_war / galleon / galiot / caravel /旗舰与特种陆军（streltsy / cossacks / janissaries / banner /awa / revolutionary_guard / samurai / tercio / musketeer / mamluks / qizilbash / rajput / marines / carolean / hussars 等）
    special_type = man_of_war

    amount = "var:spawn_cnt"        # 常量、公式或 "all"（kill/refit 支持 amount = all）
    # ratio = "0.25"                # capture 模式专用：按来源国各对应兵种现存总数的比例向下取整夺取（可配合 all_navy 一次扫完四类战舰）
    max_amount = 500                # 单次操作安全上限（默认 500）
    whole_country = no              # kill / refit 模式：yes 扫描全国所有省份的本国部队，no 仅限 where 所在省
    remove_from_target = no         # capture 模式：yes 真从来源国销毁被夺走的船/兵；no 仅按比例复制生成
    skip_in_combat = no             # kill / refit / capture：yes 跳过正在交战中的部队
    costs_manpower = no             # spawn 模式：no 满编刷出（默认）；yes 应用初始受损/人力规则
    save_count_to = actual_cnt      # 可选：将实际生成/改装/夺取的总联队/船只数写入 owner 国家变量
}
```

## 注意事项：`scripted_effects` / `scripted_triggers` 中勿在双引号内使用 `$参数$`

EU4 1.37.5 原生宏展开器在处理双引号字符串（`"..."`）内部的 `$param$` 替换时存在左偏 1 字节的引擎缺陷（会吞掉 `$` 前一个字符并残留末尾 `$`）。因此：

- 在 `edg_eval_var` / `edg_check_var_expr` / `edg_sync_dynamic_flag` 的公式字符串（`expr` / `index`）中，**禁止**直接把 `$param$` 写进双引号；应先用无引号语句（`set_variable` 或无引号的 `edg_add_value_from_var`）将参数值或按参数拼接的读取结果写入临时变量，再在公式内引用该临时变量。
- 在 `edg_sync_dynamic_modifier` 中，若前缀含 `$param$` 且后缀为纯数字，改用无引号的 `prefix = MY_$code$_modifier_`（免写 `#` 与双引号）。

## 构建与校验

```bash
# 1. 运行全量纯 C++20 单元测试（含 edg_script_ext）
py -3 tests/run_all_tests.py

# 2. 使用离线 Anvil SDK 编译并校验符号（详见根目录 README.md）
cmake --preset release -DFETCHCONTENT_SOURCE_DIR_ANVIL_SDK="<path/to/anvil-sdk>" -DEU4_EXE="<path/to/eu4.exe>"
cmake --build build --config Release --parallel
cmake --build build --config Release --target edg_expand_core-check
```
