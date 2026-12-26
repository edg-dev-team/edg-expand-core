# EDG Dynamic Flags (`edg_dynamic_flags`)

`edg_dynamic_flags` 是 `edg-expand-core` 内置的**只读动态国家旗帜模块**（`affects_gameplay = false`，兼容铁人成就与联机），通过 EU4 原生脚本触发器（`anvil-script.triggers`，`ROOT = country`）在游戏运行期动态切换国家 2D 盾牌、外交/省份/事件界面旗帜及 3D 地图/军队/舰队/首都旗帜，并支持在规则中覆盖革命三色旗。

---

## 一、核心特性

1. **纯原生触发器驱动**：无需新增自定义脚本 Effect 或侵入存档格式；规则文件里的 `trigger = { ... }` 直接由 EU4 自身解析器编译，支持全部原版触发器与 Mod 自定义 `scripted_trigger`。
2. **原生兼容铁人模式与无插件环境**：模块声明为 `affects_gameplay = false`；未安装 Anvil 插件的玩家加载同一个 Mod 不会报脚本错误，仅回退显示原版静态旗帜。
3. **扩展图集架构（零原版缓存污染）**：启动期通过 PhysFS 扫描 Mod 旗帜图片（`.tga` / `.dds`），按需缩放至原版单旗尺寸（常规 `128×128`）并打包为独立内存图集页 `flagmapN`，不修改用户目录 `flagfiles_*.tga` 缓存。
4. **支持覆盖革命三色旗与自定义国纹章**：通过 `override_revolutionary = yes` / `override_custom_flag = yes` 仅在纯渲染分流点覆盖视觉输出，不改变任何玩法层革命判定。
5. **2D + 3D 同步刷新与防串档保障**：切换旗帜后 2D UI 盾牌与地图上已存在的 3D 军队/舰队/首都旗帜均在下一帧即时刷新；退回主菜单、切档或挂起模块时自动恢复全部基线槽位。

---

## 二、目录结构与规则语法

### 2.1 目录约定（遵循 PhysFS 虚拟文件系统与 Mod 覆写顺序）

- **规则目录**：`common/edg_dynamic_flags/*.txt`（可通过设置项 `dynamic_flags_rules_dir` 自定义）
- **默认旗帜图片目录**：`gfx/dynamic_flags/*.tga` 或 `gfx/dynamic_flags/*.dds`（支持 24/32 位未压缩/RLE TGA，以及 DXT1/DXT3/DXT5/未压缩 DDS）

### 2.2 规则语法示例

```paradox
# common/edg_dynamic_flags/EDG_EXPAND_FRADynamicFlags.txt

edg_flag_fra_bourbon_empire = {
    # 限定国家 TAG（可选；支持单 tag = FRA 或列表 tags = { FRA RFR }；省略则为全局规则）
    tags = { FRA }

    # 目标旗帜：无 '/' 时默认在 gfx/dynamic_flags/ 下查找，无扩展名时默认补 .tga；
    # 含 '/' 时按完整 VFS 相对路径查找（例如 "gfx/flags/RFR.tga"）。
    flag = "fra_bourbon_empire.tga"

    # 匹配优先级：整数，越大越优先；同优先级按加载顺序后加载胜出（默认 100）
    priority = 200

    # 当国家处于革命状态时，是否用此图片旗帜覆盖原版三色旗（默认 no）
    override_revolutionary = no

    # 当国家为自定义国/附庸国/殖民领时，是否覆盖纹章旗帜（默认 no）
    override_custom_flag = no

    # EU4 原生国家作用域触发条件（ROOT = 当前被评估的国家）
    # 注释（含中文注释）会在编译前自动剥离，不影响 EU4 原生 ASCII 解析
    trigger = {
        government = monarchy
        government_rank = 3
        owns_core_province = 183
    }
}

edg_flag_fra_napoleon_eagle = {
    tags = { FRA }
    flag = "fra_napoleon_eagle.dds"
    priority = 500
    override_revolutionary = yes
    trigger = {
        is_revolutionary = yes
        has_reform = revolutionary_empire_reform
    }
}
```

### 2.3 匹配与恢复规则

- 每个国家在候选规则中按 `priority` 降序（同优先级按加载顺序降序）依次求值，**命中第一条即短路返回**。
- 若所有规则均不命中，自动恢复为该国原版默认旗帜与默认革命三色旗行为。
- 国家变身（`change_tag`）后自动按新 TAG 匹配规则，不会残留旧 TAG 状态。
- 同名规则 ID 在后加载文件/子模组中定义时会覆盖先加载的同名规则。

---

## 三、设置项说明（`settings.toml`）

| 设置键 | 默认值 | 说明 |
|---|---|---|
| `dynamic_flags_rules_dir` | `"common/edg_dynamic_flags"` | 扫描 `*.txt` 规则文件的 VFS 目录（需重启生效） |
| `dynamic_flags_monthly_only` | `false` | 关闭：玩家实时响应且 AI 按日分片评估（每月初全量同步）；开启：AI 仅每月初全量评估 |
| `dynamic_flags_ai_batch_size` | `16` | 非 `monthly_only` 模式下，每日最多分片评估的 AI 国家数量（1–256） |
| `dynamic_flags_debug_log` | `false` | 开启后在 `anvil.log` 输出切旗轨迹与图片缩放诊断信息（带速率限制） |

---

## 四、已知边界

- **作用时机**：规则求值依赖 Anvil `anvil-script.triggers`（局内世界会话），因此仅在**进入局内（含载入存档后）**动态生效；退回主菜单/选国大厅时自动还原基线旗帜以防串档。
- **Trigger 上限**：`anvil-script.triggers` 单模块上限为 1024 个独立编译触发器；模块会自动对相同 `trigger` 文本做去重共享以节省额度。
