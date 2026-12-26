# EDG Mod Patcher（`edg-expand-core` 内置模块：`edg_mod_patcher`）

面向 Europa Universalis IV 1.37.5（Steam x64）与 Anvil Plugin API 2（`>=1.28.0`）的键级脚本覆写与注入模块（隶属一体化插件 `edg-expand-core`）。解决 EU4 原版在任务树、事件等域必须“同名文件整份覆盖”的痛点，允许子 Mod 在不复制主 Mod 整份大文件的前提下，按 Key 原地精准替换、注入、前置插入或删除条目。

## 架构概览

| 文件 | 职责 |
| --- | --- |
| `src/modules/edg_mod_patcher/clausewitz_ast.hpp` | 零拷贝字节切片 Clausewitz 词法/AST 解析器与序列化器：未改动区间原字节透传（保留注释、缩进、换行符、CP1252 与汉化转码字节），支持跨子 Mod 连续 `REPLACE -> PATCH -> INJECT` 叠加 |
| `src/modules/edg_mod_patcher/patch_engine.hpp` | 补丁语法解析、选择器求值（点号路径、`[attr=val]`、`[N]`/`[-N]`）与四域适配器（`missions/`、`events/`、`decisions/`、`common/*`） |
| `src/modules/edg_mod_patcher/store_zip.hpp` | 纯 C++20 内存无压缩 STORE-ZIP 构造器与 IEEE CRC-32 |
| `src/modules/edg_mod_patcher/edg_mod_patcher.cpp` | 模块入口：在 `0x0873BE0`（`init_vfs_and_mods`）返回后立即执行直接磁盘映射 + 多线程预筛与合成，通过 6 参 `PHYSFS_mountMemory(..., nullptr, 0)` 置顶挂载并刷新 EU4 搜索路径缓存 `[0x2357B38]` |

---

## 目录布局与覆盖域

在任意 Mod 根目录创建平行于 `common/` 的 `edg_anvil_patches/` 目录，补丁文件使用 `.txt` 后缀：

```text
<子Mod根目录>/
  edg_anvil_patches/
    missions/           # 任务树（先匹配顶层 series，未命中自动下钻第二层 mission）
      my_missions.txt
    events/             # 事件（按块内 id = <ns.num> 匹配，保留文件顶部 namespace）
      my_events.txt
    decisions/          # 决议（先匹配顶层容器，未命中自动下钻第二层决议键）
      my_decisions.txt
    common/on_actions/  # 专用多文件累加域（修改/覆写必须显式指定文件名 [file=...] 或 @target）
      my_on_actions.txt
    common/<其他子目录>/ # 单层顶层 Key 域（如 static_modifiers、ideas 等，忽略 .lua）
      my_modifiers.txt
```

- **执行顺序**：严格遵循 `dlc_load.json` 中的 Mod 加载顺序；同一 Mod 内按相对路径 ASCII 字典序依次执行，后加载子 Mod 自动叠加在先加载子 Mod 改写后的 AST 上。
- **`replace_path` 兼容**：插件读取 `.mod` 的 `replace_path` 并按 EU4 相同截断索引屏蔽被隐藏的旧目录，同时合成后的虚文件位于 PhysFS 索引 `0`，在 `replace_path` 目录下也可正常被游戏加载。
- **`common/on_actions/` 特殊语义**：
  - 原版 `on_actions` 允许多个文件定义同一批固定键（如 `on_monthly_pulse`）并累加合并。为彻底杜绝“静默命中字典序最后一个文件”的隐患：
  - **原地改写/覆盖/删除**（`PATCH`、`REPLACE`、`REMOVE`、`REMOVE_VALUE`、`PREPEND`、`REPLACE_OR_CREATE` 及带子路径的 `INJECT`）**必须**通过 `[file=xxx.txt]`（或 `[file=*]` 通配）或文件头 `@target` 显式点名目标文件，否则拒绝执行并输出 `WARN`（`TRY_*` 静默跳过）。
  - **顶层纯追加**（未指定目标文件的 `INJECT:on_monthly_pulse = { ... }`）自动写入独立虚拟累加文件 `common/on_actions/zz_edg_patcher_on_actions.txt`，借用 EU4 原生跨文件合并机制零冲突生效，且依然受 `@if_mod` / `@if_workshop` 守卫控制。
- **无插件环境检测**：可在剧本/决议 `potential` 中检查 `has_dlc = "anvil:edg-expand-core"`。

---

## 补丁语法速查

### 1. 文件级可选头指令
```pdx
@target = "00EDG_BOHMissions.txt"           # 可选：O(1) 直达指定文件（短文件名自动补全当前域目录，也支持完整路径）
@if_mod = "归墟之门"                         # 可选：按 .mod 的 name 字段守卫，不满足则静默跳过整个文件
@if_workshop = "3047072888"                 # 可选：按 remote_file_id 守卫
```

### 2. 操作符一览
所有操作符均可在补丁文件顶层或 `PATCH:` 块内递归使用：

| 操作符 | 语义 | 目标不存在时 |
| --- | --- | --- |
| `REPLACE:<sel> = <val\|block>` | 原地整体替换目标语句或 `{ ... }` 块（事件域替换事件体并保留 `country_event`/`province_event` 头） | 打 `WARN` 日志并跳过 |
| `TRY_REPLACE:<sel> = <val\|block>` | 同上 | 静默跳过 |
| `REPLACE_OR_CREATE:<sel> = <val\|block>` | 存在则原地替换；不存在则在父块末尾新建（顶层未命中且未指定 `@target` 时写入虚拟新建文件） | 自动新建 |
| `INJECT:<sel> = { ... }` | 向目标 `{ ... }` 块末尾追加内容 | 打 `WARN` 日志并跳过 |
| `TRY_INJECT:<sel> = { ... }` | 同上 | 静默跳过 |
| `PREPEND:<sel> = { ... }` | 向目标 `{ ... }` 块开头插入内容 | 打 `WARN` 日志并跳过 |
| `TRY_PREPEND:<sel> = { ... }` | 同上 | 静默跳过 |
| `PATCH:<sel> = { ... }` | 进入目标 `{ ... }` 块内部执行局部改写 | 打 `WARN` 日志并跳过 |
| `TRY_PATCH:<sel> = { ... }` | 同上 | 静默跳过 |
| `REMOVE:<sel>`（别名 `DELETE:`） | 彻底删除目标语句或块 | 打 `WARN` 日志并跳过 |
| `TRY_REMOVE:<sel>`（别名 `TRY_DELETE:`） | 同上 | 静默跳过 |
| `REMOVE_VALUE:<sel> = { v1 v2 ... }` | 从目标列表块中精准删除指定的标量值（如 `required_missions` 中的单个任务名） | 打 `WARN` 日志并跳过 |
| `TRY_REMOVE_VALUE:<sel> = { v1 v2 ... }` | 同上 | 静默跳过 |

### 3. 选择器写法
- **普通键名**：`EDG_BOH_mission_1_3`、`icon`、`effect`
- **点号路径**：`EDG_BOH_mission_1.EDG_BOH_mission_1_3.effect`
- **文件定位谓词（单条指令级）**：`on_monthly_pulse[file=EDG_H04OnActions.txt]`（短名自动补全域路径，优先级高于文件头 `@target`；支持带引号含空格文件名及通配扇出 `[file=*]` / `[file=EDG_*OnActions.txt]`）
- **属性谓词定位**：`option[name=EDG_BOHEvents.0.aa]`（精准匹配含 `name = ...` 的重复块）
- **子块内容谓词定位**：`if[has=EDG_H04_base_dip_power_flag]`（递归精确匹配子块 AST 内的键或标量值，忽略注释且避免子串误判，支持链式多条件 `if[has=a][has=b]`）
- **序号定位（1-based，负数倒数）**：`option[1]`、`option[-1]`，可与其他谓词链式组合（如 `on_monthly_pulse[file=00_on_actions.txt][1]`）

### 4. 常见写法范例
```pdx
# edg_anvil_patches/missions/boh_tweaks.txt
PATCH:EDG_BOH_mission_1_3 = {
    REPLACE:icon = mission_empire
    REMOVE_VALUE:required_missions = { EDG_BOH_mission_2_2 }
    INJECT:required_missions = { EDG_BOH_mission_1_2 }
    PREPEND:trigger = { is_at_war = no }
    INJECT:effect = { add_treasury = 777 }
}

# edg_anvil_patches/events/boh_event_tweaks.txt
PATCH:EDG_BOHEvents.0 = {
    REPLACE:picture = GOOD_WITH_MONARCH_eventPicture
    INJECT:option[name=EDG_BOHEvents.0.aa] = {
        add_adm_power = 123
    }
}
```

---

## 模块配置项（`settings.toml`）

- 模块独立开关由 Anvil `[[modules]]`（`edg_mod_patcher`）统一管理。
- `mod_patcher_dir`（默认 `"edg_anvil_patches"`）：扫描的补丁根目录名（重启生效）。
- `mod_patcher_dump_patched`（默认 `false`）：开启后将最终合成的虚拟文件导出至 `anvil/data/edg-expand-core/mod_patcher/dump/` 便于 diff 排查。
- `mod_patcher_verbose_log`（默认 `false`）：开启后记录逐个补丁文件与命中目标文件明细。

---

## 构建、校验与测试

```bash
# 1. 运行全量纯 C++20 单元测试（含 edg_mod_patcher）
py -3 tests/run_all_tests.py

# 2. 使用离线 Anvil SDK 配置、编译并运行 anvil check（详见根目录 README.md）
cmake --preset release -DFETCHCONTENT_SOURCE_DIR_ANVIL_SDK="<path/to/anvil-sdk>" -DEU4_EXE="<path/to/eu4.exe>"
cmake --build build --config Release --parallel
cmake --build build --config Release --target edg_expand_core-check
```
