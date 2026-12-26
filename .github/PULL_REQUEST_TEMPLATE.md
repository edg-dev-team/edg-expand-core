### 关联 Issue

Closes #

### 改动说明

- 涉及模块（`core` / `edg_mod_patcher` / `edg_special_units` / `edg_script_ext` / `edg_power_rules` / `edg_map_modes` / `edg_engine_fixes` / `edg_vanilla_fixes` / `edg_building_actions` / `edg_dynamic_flags` / `edg_macro_actions`）：
- 改动动机与核心方案：
- 是否影响游戏校验和 / 联机 / 铁人（`affects_gameplay`）：`[ ] 否` / `[ ] 是`

### 合规与工程检查清单

- [ ] `symbols.toml` 不含任何原始游戏字节（`bytes =`），且不含来自 `eu4.exe` 调试符号（debug symbols）的名称
- [ ] 若改动了 `symbols.toml`，已在同 PR 中更新 `symbols.lock`
- [ ] 若新增/修改插件 UI 文案，已同步更新 `i18n/en.toml` 与 `i18n/zh-Hans.toml`
- [ ] 若改动了 `plugin.toml` / `settings.toml` 文本，已同步更新 `translations/zh-Hans.toml`
- [ ] 已更新相关模块文档与 `docs/API_REFERENCE.md`（如涉及对外接口）

### 验证状态（请如实勾选）

- [ ] **静态与单元测试**：已运行 `py -3 tools/check_repo_hygiene.py` 与 `py -3 tests/run_all_tests.py` 全部通过
- [ ] **离线 SDK 编译与验签**：已用离线 Anvil SDK 编译 Release（`/WX` 零警告）并通过 `edg_expand_core-check`
- [ ] **进游戏实机验证**（若未实测请留空并说明原因）：
  - EU4 / Anvil 版本：
  - 启用 Mod 与测试国家/场景：
  - 实测结果（可附截图或日志片段）：
