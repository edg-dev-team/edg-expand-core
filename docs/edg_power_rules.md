# EDG Power Rules（`edg-expand-core` 内置模块：`edg_power_rules`）

面向 Europa Universalis IV 1.37.5（Steam x64）与 Anvil Plugin API 2（`>=1.28.0`）的原生外交关系维护与月度君主点数规则引擎（隶属一体化插件 `edg-expand-core`）。

通过挂钩 EU4 中央月度点数支出计算（`CCountry::CalcMonthlyPowerExpenses`）并重定向顶部警报调用（`alert_over_diplomatic_relations`），一次性同步**月度实际结算、顶栏/宫廷悬停提示明细、宫廷 `+X` 数值与变色、攒点倒计时预估、顶部红旗警报横幅**五处引擎行为。规则通过 EU4 原生国家变量表（`CCountry + 0x330`）持久化，天然支持存读档、国家变身（`change_tag`）与联机校验。

---

## 脚本接口：`edg_set_dip_upkeep_rule`

可在任意国家作用域的 `effect` 块（任务奖励、事件、决议、`scripted_effects`）中调用：

```paradox
# 例 1：压力外交（不论超出多少外交关系，每月外交点保底不低于 3）
edg_set_dip_upkeep_rule = {
    min_monthly_dip = 3
}

# 例 2：威斯特伐利亚体系（彻底免除超出外交关系的外交点惩罚）
edg_set_dip_upkeep_rule = {
    ignore_over_limit = yes
}

# 例 3：组合拓展（超限惩罚减半且最多扣 2 点，并自定义悬停提示本地化键）
edg_set_dip_upkeep_rule = {
    penalty_multiplier = 0.5
    max_penalty = 2
    tooltip_key = MY_CUSTOM_RELIEF_KEY
}

# 例 4：清除当前国家全部外交维护规则，恢复原版
edg_set_dip_upkeep_rule = {
    clear = yes
}
```

### 字段说明

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `min_monthly_dip`（别名 `min_monthly_gain`） | 整数 | 月度外交点保底值；传 `<= -999` 可单独关闭保底 |
| `floor_mode` | `relations_only` / `total_net` | 默认 `relations_only`（仅裁剪外交关系超限惩罚，不白嫖吞并附庸/政策消耗）；`total_net` 为包含所有外交支出的强保底 |
| `ignore_over_limit`（别名 `no_penalty`） | `yes` / `no` | `yes` 等价于 `penalty_multiplier = 0`（完全免除超限扣点）；`no` 恢复 `1.0` |
| `penalty_multiplier`（别名 `penalty_scale`） | 定点数（如 `0.5`） | 超限扣点缩放倍率，默认 `1.0` |
| `max_penalty` | 整数 | 超限扣点封顶上限；传负数（如 `-1`）取消上限 |
| `tooltip_key`（别名 `tooltip`） | 本地化键名 | 月度外交点悬停明细的自定义词条键；传 `default` / `none` 恢复默认 |
| `reset` | `yes` / `no` | 为 `yes` 时先清空既有字段再应用本块字段（默认增量合并） |
| `clear` | `yes` / `no` | 为 `yes` 时彻底清除该国全部外交维护规则 |

### 悬停提示与本地化键

当规则产生减免时，顶栏与宫廷月度外交点悬停明细会自动追加绿色减免条目，本地化键按以下顺序查找：
1. 若规则指定了 `tooltip_key`，优先查找该键；
2. 若当前为完全免除（`ignore_over_limit = yes`），查找 `EDG_DIP_UPKEEP_WAIVED`；
3. 若当前启用了保底（`min_monthly_dip`），查找 `EDG_DIP_UPKEEP_FLOOR_RELIEF`；
4. 通用兜底键 `EDG_DIP_UPKEEP_RELIEF`（若全部未本地化则回退英文默认文案）。

任务/事件/决议面板中 `edg_set_dip_upkeep_rule` 的自动效果说明同样支持本地化键：`EDG_SET_DIP_UPKEEP_FLOOR_DESC`（支持 `$VAL$` 占位符）、`EDG_SET_DIP_UPKEEP_WAIVED_DESC`、`EDG_SET_DIP_UPKEEP_CLEAR_DESC`。

### 无插件守卫

```paradox
has_dlc = "anvil:edg-expand-core"
```

---

## 构建与单元测试

```bash
# 1. 运行全量单元测试（含 edg_power_rules）
py -3 plugins\edg_expand_core\tests\run_all_tests.py

# 2. 编译一体化插件并执行 anvil check（MSVC /W4，要求零警告）
py -3 tools\build_plugin.py ^
  --source plugins\edg_expand_core ^
  --sdk downloads\anvil-sdk-v1.29-local ^
  --exe "D:\steam\steamapps\common\Europa Universalis IV\eu4.exe" ^
  --check-target edg_expand_core-check --fresh

# 3. 部署到本机 EU4 并全量推演校验
py -3 tools\install_plugin.py --game "D:\steam\steamapps\common\Europa Universalis IV" remove --id edg-expand-core
py -3 tools\install_plugin.py --game "D:\steam\steamapps\common\Europa Universalis IV" install --src plugins\edg_expand_core\build\plugin\edg-expand-core
py -3 tools\anvil_check.py --anvil downloads\anvil-sdk-v1.28.0\_extracted\bin\anvil.exe game --game "D:\steam\steamapps\common\Europa Universalis IV" --user-dir _userdir_vanilla --format json
```
