# EDG Map Modes（`edg-expand-core` 内置模块：`edg_map_modes`）

适用于 EU4 1.37.5（Steam x64）+ Anvil API 2（1.29+）的只读地图模式拓展模块（隶属一体化插件 `edg-expand-core`，`affects_gameplay = false`，不改游戏校验和，兼容铁人与联机）。

## 已包含的三个地图模式（位于小地图第 4 标签页）

1. **核心地图（`edg-map-modes.cores`）**
   - 严格优先级五色分级：
     1. **全核心**：纯绿 `RGB(40, 210, 60)`
     2. **自治核心**：深绿 `RGB(20, 120, 48)`
     3. **被他人占领的核心**：红色 `RGB(215, 45, 45)`（前三类严格互斥）
     4. **永久宣称**：黄色 `RGB(240, 205, 35)`（仅在无核心时显示）
     5. **临时宣称**：米黄色 `RGB(240, 228, 165)`（仅在无核心且无永久宣称时显示）
     6. **无关省份**：陆地默认中性灰（可在设置中切换保留政治底色），海洋与荒地保留底色。
   - **选定国家动态切换**：切入核心地图后自动打开“核心地图控制”浮窗；开启“点选省份自动切换国家”时，点击任意有主省份即可切换查看该国的核心与宣称，支持一键“重置为玩家国家”。

2. **特有修正与建筑（`edg-map-modes.special`）**
   - 自动扫描全部已启用 Mod 下的 `edg_map_modes/*.txt` 配置文件（不放在 `anvil/` 与 `common/` 下，不触发插件扫描也不影响游戏校验和，支持游戏内热重载），未找到外部配置时回退内置默认 3 项：
     - 建筑 `EDG_road_network`（黄色）
     - 修正 `EDG_FOI_ADU_path_of_gold_province_modifier`（黄色）
     - 修正 `EDG_FOI_ADU_path_of_gold_trade_goods_modifier`（橙色）
   - 切入模式自动弹出“特有修正与建筑筛选”浮窗：默认**仅显示玩家本国已拥有的条目**（附本国/全球省份计数），支持单项勾选、仅高亮本国省份、全选/全不选、热重载配置；省份 Tooltip 逐行列出所有已勾选的命中条目。

3. **提升发展度次数（`edg-map-modes.dev_clicks`）**
   - 通过只读内存符号直读 `CProvince` 内部提升发展度计数数组（零脚本开销、兼容旧存档与铁人模式）。
   - 按点击次数双色渐变：负值（集中/剥削/掠夺等导致净次数为负）染红色梯度，0 次浅灰，正值由浅绿逐级加深至墨绿（上限可在设置 `dev_clicks_max` 中调整），鼠标悬浮显示总提升次数与现任国家提升次数。

## 配置文件扩展写法（支持游戏本地化键）

在任意已启用 Mod 的 `edg_map_modes/` 目录下新建或编辑 `.txt` 文件（UTF-8）：

```text
entry = {
    id = "EDG_road_network"
    type = building                        # building | modifier | trigger
    key = "EDG_road_network"               # building / modifier 时填写脚本键名
    label_key = "building_EDG_road_network" # 优先从游戏 localisation/*.yml 读取当前语言文本
    label = "Road Network"                  # 当游戏里找不到 label_key 时的英文后备文本；若只写纯 ASCII 键名也会自动查本地化
    color = { 235 205 40 }
}
```

- 省略 `label_key` 与 `label` 时：`type = building` 会自动尝试查询 `building_<key>`（找不到再查 `<key>`）；`type = modifier` 会自动尝试查询 `<key>`。

## 预留的游戏 `.yml` 本地化键（用于中/英文自定义覆写）

进局后插件会优先通过 `anvil-game.world -> localised()` 查询以下键名；未定义时自动按当前语言（`zh*` 中文 / 其它语言英文）回退：

```yaml
l_english:
 EDG_MAP_NONE:0 "None"
 EDG_MAP_UNIT_PROVINCES:0 "prov."
 EDG_MAP_CORE_TARGET_COUNTRY:0 "Target Country"
 EDG_MAP_CORE_FOLLOW_SELECT:0 "Follow Selected Province"
 EDG_MAP_CORE_RESET_PLAYER:0 "Reset to Player"
 EDG_MAP_CORE_STATE:0 "Full Core"
 EDG_MAP_CORE_TERRITORIAL:0 "Territorial Core"
 EDG_MAP_CORE_FOREIGN:0 "Foreign-Held Core"
 EDG_MAP_CORE_PERM_CLAIM:0 "Permanent Claim"
 EDG_MAP_CORE_TEMP_CLAIM:0 "Claim"
 EDG_MAP_CORE_UNRELATED:0 "Unrelated"
 EDG_MAP_CORE_HELD_BY:0 "Held by"
 EDG_MAP_SPECIAL_OWNED_ONLY_LIST:0 "Only Show Owned Entries"
 EDG_MAP_SPECIAL_HIGHLIGHT_OWNED:0 "Only Highlight Owned Provinces"
 EDG_MAP_SPECIAL_SELECT_ALL:0 "Select All"
 EDG_MAP_SPECIAL_SELECT_NONE:0 "Clear All"
 EDG_MAP_SPECIAL_RELOAD:0 "Reload Config Files"
 EDG_MAP_SPECIAL_HEADING_FILTERS:0 "Filters"
 EDG_MAP_SPECIAL_HEADING_LEGEND:0 "Legend"
 EDG_MAP_SPECIAL_EMPTY_OWNED:0 "No configured entries owned by your country (uncheck above to view all)"
 EDG_MAP_SPECIAL_EMPTY_ALL:0 "No entries configured"
 EDG_MAP_SPECIAL_OWNED_TAG:0 "Owned"
 EDG_MAP_SPECIAL_WORLD_TAG:0 "World"
 EDG_MAP_SPECIAL_ENABLED:0 "Shown"
 EDG_MAP_SPECIAL_DISABLED:0 "Hidden"
 EDG_MAP_DEV_CLICKS_LABEL:0 "Development Clicks"
 EDG_MAP_DEV_CLICKS_OWNER:0 "By Current Owner"
 EDG_MAP_DEV_CLICKS_UNIT:0 ""
 EDG_MAP_DEV_CLICKS_ZERO:0 "0 (Unimproved)"
 EDG_MAP_DEV_CLICKS_NEG_SUFFIX:0 " (Negative)"
```

