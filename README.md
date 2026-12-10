# ForzaSpeedoVI

A lightweight, standalone **Forza / Vice City-style circular HUD speedometer** for **GTA VI (Xbox Series `v1.0.2.1`)** running on Windows PC compatibility layers (**Larp / LarpCity**, **Darner**, **VIctory**, etc.).

[中文说明](#中文说明)

## Features

- **Zero D3D12 / Present Hooks**: Renders via Windows GDI+ anti-aliased vector paths and outlined TrueType typography (`Bahnschrift`) onto a click-through transparent layered window (`WS_EX_LAYERED | WS_EX_TRANSPARENT`). **100% compatible with DLSS / FSR / Streamline Frame Generation** with zero flicker or hook conflicts.
- **Real Engine Telemetry (`v1.0.2.1`)**:
  - **Live 3D Speed**: Directly reads the physics engine linear velocity (`ENTITY_GET_VELOCITY`) — zero lag, zero high-speed jitter, matches the in-car dashboard.
  - **Real Transmission Gear**: Reads live gear state (`P`, `N`, `R`, `1`–`9`) from `VEH_TRANSMISSION`.
  - **Real Engine RPM & Redline**: Reads live angular velocity and redline (`VEHICLE_PARTS`).
  - **Real Pedals & Handbrake**: Live throttle (Vice Mint arc), brake (Hot Pink arc), and `HB` / `BRK` pill badges (`VEH_CONTROLS`).
  - **Graceful Fallback**: Automatically falls back to speed-based estimation on vehicles without a transmission/engine (e.g., bicycles).
  - **Startup Signature Verification**: Verifies binary prologue signatures before calling any telemetry getter.
- **Smart Auto-Hide**: Automatically hides on foot, during pause/frontend/map screens, or when the game window loses focus.
- **DPI-Aware Scaling**: Scales cleanly from 720p to 4K+.

## Hotkeys

| Key | Action |
| --- | --- |
| `F7` | Toggle `KM/H` ↔ `MPH` |
| `Ctrl + F7` | Show / Hide speedometer |

## Installation

1. Download `forza-speedo.dll` from [Releases](https://github.com/Suxto/ForzaSpeedoVI/releases).
2. Drop `forza-speedo.dll` into your launcher's `mods\` folder (e.g. `Larp\mods\forza-speedo.dll`).
3. Launch the game and enter any vehicle.

## Build from Source

Requires **MinGW-w64** (`g++` with C++17):

```bat
g++ -O2 -std=c++17 -shared -static -Wall -Wextra -o forza-speedo.dll src/forza_speedo.cpp -lgdiplus -lgdi32 -luser32
```

Or simply run `build.cmd`.

## Credits & License

- Telemetry RVAs for GTA VI Xbox Series `1.0.2.1` and Vice City HUD palette/layout inspired by **ReVIctory** (GPL-3.0-or-later).
- Licensed under **GNU General Public License v3.0 or later** (`GPL-3.0-or-later`). See [LICENSE](LICENSE).
- Contains **no** game files, assets, or copyrighted material.

---

## 中文说明

专为 **GTA VI（Xbox Series `v1.0.2.1`）** PC 兼容层（**Larp / LarpCity**、**Darner**、**VIctory** 等）打造的 **Forza / 罪恶都市风格独立圆形速度表 Mod**。

### 特性
- **零 D3D12 Hook**：使用 Windows GDI+ 抗锯齿矢量路径 + 透明穿透分层窗口渲染，**与 DLSS / FSR / Streamline 帧生成 100% 兼容**，绝不闪烁、绝不冲突。
- **100% 真实引擎遥测（`v1.0.2.1`）**：
  - 直读物理引擎 3D 线速度、真实变速箱挡位（`P / N / R / 1..9`）、真实引擎转速与红线、真实油门/刹车弧线与 `HB / BRK` 指示灯，与车内仪表盘完全一致；
  - 启动时校验目标函数前导码，对无变速箱载具（如自行车）自动平滑回退。
- **自动隐藏**：下车、按暂停、打开大地图或切出窗口时自动隐藏。

### 快捷键
- **`F7`**：切换 `KM/H` ↔ `MPH`
- **`Ctrl + F7`**：显示 / 隐藏速度表

### 安装
在 [Releases](https://github.com/Suxto/ForzaSpeedoVI/releases) 下载 `forza-speedo.dll`，放入 `Larp\mods\`（或对应兼容层的 `mods\` 目录），进游戏上车即自动显示。
