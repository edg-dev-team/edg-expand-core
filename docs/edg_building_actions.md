# EDG Building Actions（`edg-expand-core` 内置模块：`edg_building_actions`）

面向 Europa Universalis IV 1.37.5（Steam x64）与 Anvil Plugin API 2 的原生建筑生命周期 `on_actions` 事件总线（隶属一体化插件 `edg-expand-core`，基于 `src/core/on_action_engine.hpp/.cpp` 共享底座）。

## 架构优势

- **直接写在 `common/on_actions/*.txt`**：复用 EU4 原生 `COnActionDataBase` 与 `COnAction::Trigger`（`0x945EC0` / `0x943D00`），**无需新建任何额外目录**，支持多 Mod / 多文件自动累加、原生 `events = {}` / `random_events = {}`、直接写 Effect 与联机确定性 RNG，`error.log` 零警告。
- **全局单份解析、零建筑 Tooltip 污染**：完全不修改 `common/buildings/*.txt`，不随建筑数量倍增，宏建造器与省份建筑提示框保持 100% 干净。
- **5 处原生生命周期 Hook**：直接 Hook `CBuilding::OnBuilt`、`OnDestroyed`、`OnObsolete`、`OnConstructionStarted`、`OnConstructionCanceled`（含原版 1444 历史初始化守卫），即使原版建筑定义未写对应块，全局 `on_action` 依然 100% 触发。
- **可重入上下文触发器 `edg_action_building`**：通过 `core::TriggerEngine` 注册，使用 `thread_local` 栈记录当前触发的 `CBuilding*`，即使在 `on_destroyed` 和 `on_construction_canceled`（`has_building` 为 `no`）时也能精准识别建筑键名、工厂标志与基础造价。

---

## Mod 侧完整语法

直接在任意 Mod 的 `common/on_actions/*.txt` 中书写：

```paradox
# 1. 建筑建造完成（ROOT/THIS = 省份，FROM = 所属/建造国家）
on_built = {
    if = {
        limit = { edg_action_building = temple }
        owner = { add_adm_power = 5 }
    }
    # 同样原生支持 events = { ... } 和 random_events = { ... }
}

# 2. 建筑被拆除/摧毁（支持精确识别刚被拆除的建筑）
on_destroyed = {
    if = {
        limit = {
            edg_action_building = {
                buildings = "temple cathedral"
            }
        }
        owner = { add_prestige = -2 }
    }
}

# 3. 开始建造建筑
on_construction_started = {
    if = {
        limit = { edg_action_building = { is_manufactory = yes } }
        owner = { add_treasury = -10 }
    }
}

# 4. 取消建造建筑
on_construction_canceled = {
    if = {
        limit = { edg_action_building = { min_cost = 200 } }
        # 自定义取消高价建筑逻辑
    }
}

# 5. 建筑升级过时
on_obsolete = {
    # 任意合法 EU4 Effect / edg_eval_var / edg_transfer_var / scripted_effects
}
```

### `edg_action_building` 触发器字段

| 写法 / 字段 | 类型 | 说明 |
|---|---|---|
| `edg_action_building = temple` | 字符串简写 | 精确匹配当前触发建筑的脚本键名（不区分大小写） |
| `building = <key>` | 字符串（可重复） | 追加一个允许匹配的建筑键名 |
| `buildings = "a b c"` | 空格/逗号分隔字符串 | 批量指定允许匹配的建筑键名白名单 |
| `is_manufactory = yes / no` | 布尔 | 判断触发建筑是否为工厂类建筑 |
| `min_cost = <整数>` | 整数 | 要求触发建筑基础造价 `>= min_cost` |
| `max_cost = <整数>` | 整数 | 要求触发建筑基础造价 `<= max_cost` |
| `hidden = yes / no` | 布尔 | 是否隐藏 Tooltip |
| `tooltip = <KEY>` | 本地化键 | 自定义 Tooltip 本地化键 |

---

## 未来扩展其他自定义 `on_action`（开发者参考）

借助共享底座 [on_action_engine.hpp](file:///d:/WorkSpace_Zcode/eu4.dll/anvil-workspace/plugins/edg_expand_core/src/core/on_action_engine.hpp)，任何模块只需两行即可新增新的 `common/on_actions/*.txt` 键：

```cpp
// 初始化阶段注册
auto handle = edg::core::OnActionEngine::instance().register_on_action("edg_on_custom_event", &g_suspended);
// 引擎 Hook 触发点分派
edg::core::OnActionEngine::instance().fire(handle, scope_ptr);
```
