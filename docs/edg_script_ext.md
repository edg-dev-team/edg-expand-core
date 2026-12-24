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
* **附加国家属性**：`stability`、`republican_tradition`、`horde_unity`、`devotion`、`meritocracy`、`army_tradition`、`navy_tradition`、`corruption`、`war_exhaustion`、`manpower`。

### 支持的 `export` 临时导出

直接接入 EU4 原生 `export_to_variable` 国家/省份查表，支持游戏内所有标准导出键（如 `legitimacy`、`treasury`、`monthly_income`、`adm_power`、`prestige`、`total_development`、`num_of_cities`、`absolutism`、`reform_progress` 等），并额外支持：
* `modifier:<修正键>`（如 `export:modifier:discipline`）
* `gov_power:<进度条名>`、`gov_power:<机制名>/<进度条名>` 或 `gov_power:<机制名>:<进度条名>`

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

## 构建与校验

```powershell
# 1. 运行全量单元测试（含 edg_script_ext）
py -3 plugins\edg_expand_core\tests\run_all_tests.py

# 2. 构建一体化插件并校验符号
py -3 tools\build_plugin.py ^
  --source plugins\edg_expand_core ^
  --sdk downloads\anvil-sdk-v1.29-local ^
  --exe "D:\steam\steamapps\common\Europa Universalis IV\eu4.exe" ^
  --check-target edg_expand_core-check --fresh
```
