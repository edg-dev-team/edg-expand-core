# 安全策略（Security Policy）

`edg-expand-core` 作为 Anvil 原生插件（DLL）运行于《欧陆风云 IV》（Europa Universalis IV）游戏进程内，任何内存安全缺陷或越权读取都可能影响安装该插件的玩家。如发现安全隐患，请**通过私密渠道报告**，不要在公开 Issue 中直接披露可利用细节。

## 如何报告漏洞

- 请优先使用 GitHub 私有安全通告（Private Vulnerability Reporting）：
  <https://github.com/infinite-create/edg-expand-core/security/advisories/new>
- 报告中请尽量提供：
  - 受影响的 `edg-expand-core` 版本与模块 ID；
  - 复现步骤或触发恶意输入的最小样例文件（如畸形 `.txt`/`.tga`/`.dds`/`.toml`）；
  - 影响范围（如越界写、任意路径读写、提权或拒绝服务崩溃）。

本项目为社区志愿维护，我们承诺在合理时间内（目标 **30 天内**）确认响应、协商修复与公开披露窗口，并在发布安全说明时按你的意愿致谢。

## 支持版本

仅最新发布的版本（以及 `master` 主干）接收安全修复。

## 纳入安全范围

- 解析不可信外部输入（Mod 脚本、补丁文件、TGA/DDS 贴图、`i18n/*.toml`）引发的越界读写、整数溢出、堆破坏或崩溃；
- 路径穿越（Path Traversal），例如恶意配置导致读写超出允许的 Mod/数据目录；
- 意外加载外部可执行代码、放宽安全边界或 CI/发布流程凭据泄露。

## 不在安全范围

- Anvil 宿主框架自身问题：请向 [happy-dwarf-team/anvil](https://github.com/happy-dwarf-team/anvil/security/advisories/new) 报告；
- 《欧陆风云 IV》原版游戏自身问题：请向 Paradox Interactive 报告；
- 普通玩法数值平衡或单机脚本配置错误：请直接提交普通 Issue。

## 透明性承诺

本插件不进行任何网络通信、不自动下载或自更新二进制文件、不加载插件目录外的可执行代码，仅按 [README.md](README.md) 所列清单访问游戏、已启用 Mod 与本插件自身数据目录内的只读/诊断文件。
