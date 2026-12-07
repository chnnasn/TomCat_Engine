# CoinRunner（2D C# 完整玩法与存档示例）

[English](README.md) | 简体中文 · 核对日期：2026-12-07（自动化冒烟基线：2026-10-16）· [文档索引](../../docs/README.md)

一个小型完整游戏示例，串联 C# `MonoBehaviour` 玩法脚本、Box2D Trigger 触发器、实时计分 HUD、通用引擎存档槽位（`SaveData`）与独立烘焙 Player 运行。在桌面 Editor 打开 `Project.tcproj` 即可游玩；无头 Player 会自动吃齐 4 枚金币、输出 `WIN`、持久化进度并以退出码 0 结束。

## 运行与操作

1. 从仓库根目录用 Editor 打开项目：
   ```powershell
   & ./Editor/bin/Release-windows-x86_64/TomCatInut/TomCatInut.exe Samples/CoinRunner/Project.tcproj
   ```
2. 点击 **Play** 并点击 **Game** 视口获得键盘焦点：
   - **A / D** 或 **方向键左 / 右**：左右移动
   - **Space / W / 方向键上**：跳跃
3. 选中 `Player` 可在 Inspector 直接调整公开序列化字段 **Move Speed**（默认 `3.5`）。

## 构建与回归冒烟

```powershell
# 完整 Release 回归（含 CoinRunner 三阶段存档与损坏恢复冒烟）
$env:TC_RENDERER = 'opengl'
powershell -ExecutionPolicy Bypass -File Scripts/Run-Regressions.ps1 -Configuration Release -Log

# 仅复跑 CoinRunner 冒烟（需先完成 Release 构建）
powershell -ExecutionPolicy Bypass -File Scripts/Run-CoinRunnerSmoke.ps1 -Configuration Release
```

三阶段冒烟依次验证：干净副本烘焙与首通存档、重启读档保持记录、主存档损坏后的自动备份恢复。详细技术说明与桌面交互验收项见 [英文版说明](README.md)。

![2D 游戏玩法与 C# 脚本](../../docs/portfolio/2026-12-07/03-2d-coinrunner.gif)
