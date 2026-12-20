<div align="center">

<img src="assets/icon.png" alt="LogiBatteryTray" width="88" height="88">

# LogiBatteryTray

**轻量级 Windows 11 任务栏罗技外设电量监控工具**

无需 G HUB · 零运行库依赖 · 单文件约 518 KB · 原生 C++20 / Win32 / GDI+

[![Latest Release](https://img.shields.io/github/v/release/876679875/LogiBatteryTray?style=flat-square&color=0067C0&label=Release)](https://github.com/876679875/LogiBatteryTray/releases/latest)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0078D6?style=flat-square)](https://github.com/876679875/LogiBatteryTray/releases/latest)
[![Language](https://img.shields.io/badge/C%2B%2B20-Win32%20%2B%20GDI%2B-5C2D91?style=flat-square)](#自行构建)
[![License](https://img.shields.io/github/license/876679875/LogiBatteryTray?style=flat-square&color=2DA44E)](LICENSE)

[下载安装](#快速开始) · [界面与皮肤预览](#皮肤与状态预览) · [功能一览](#功能一览) · [设备兼容](#设备支持与协议) · [自行构建](#自行构建) · [更新记录](#更新记录)

</div>

---

直接通过 **HID++ 2.0** 协议读取罗技无线、蓝牙与有线外设的电量、充电及休眠状态，以透明悬浮横条形式贴合在 Windows 11 任务栏 `^` 左侧。开机常驻内存仅约 1–2 MB，不影响设备自动休眠。

## 皮肤与状态预览

<p align="center">
  <img src="assets/preview.png" alt="LogiBatteryTray 图标皮肤与四种电量状态预览" width="700">
</p>

## 功能一览

| 维度 | 说明 |
| --- | --- |
| **任务栏原生体验** | 透明悬浮电量条默认停靠 `^` 左侧，支持全宽拖动与位置锁定；支持 Per-Monitor DPI 与 Win11 原生圆角菜单；全屏游戏、PPT 或视频时自动隐藏，按 `Win` 呼出任务栏即时同步显示（兼容原生开始菜单、Win11 24H2 `ShellHost` 及 Start11 等第三方开始菜单）。 |
| **5 种皮肤与自动设备图标** | 内置「设备图标 (自动)」「精致进度圆环」「Win11 原生电池」「竖向液面电池」「极简数字与底条」，默认按外设类型自动显示鼠标、键盘或耳机轮廓，正常 / 充电 / 低电 / 休眠四态区分明确。 |
| **多设备自由勾选与独立样式** | 开启「多设备并排显示」后，可在菜单或设备管理中自由勾选任意设备组合，未勾选设备仍保留在菜单和悬停提示中；支持为单台设备独立设置别名、完全隐藏、皮肤、图标类型、电量数字开关与正常状态颜色。 |
| **Win11 现代卡片设置窗** | 外观设置与设备管理均采用浅色卡片布局，内置「深色底 / 透明蓝底 / 浅色底」实时预览；两个窗口均为非模态独立任务栏窗口，打开设置时依然可以随时点击电量条呼出菜单。 |
| **低功耗与低电量提醒** | 默认每分钟轮询一次，结合 HID++ 被动事件实时响应插拔充电与唤醒；2 分钟无输入后暂停主动查询不打扰设备休眠；支持低电量桌面提醒（默认 20%，每次放电周期仅提醒一次）。 |
| **GitHub 在线一键更新** | 启动 30 秒后及每 6 小时后台静默检测 GitHub Releases，发现新版时托盘提醒并在菜单顶部高亮；点击后经 HTTPS 下载，校验 SHA-256、文件版本与产品名，自动替换并后台清理旧版 EXE。 |

## 快速开始

1. 前往 [**Releases**](https://github.com/876679875/LogiBatteryTray/releases/latest) 下载最新的 `LogiBatteryTray_v*.exe`。
2. 将 EXE 放到准备长期使用的目录中，直接双击运行（如曾运行过旧版，程序会自动关闭旧进程、迁移配置并清理旧文件）。
3. 电量横条会自动出现在主任务栏通知区 `^` 左侧。

### 常用操作速查

| 想做什么 | 操作方式 |
| --- | --- |
| 查看全部设备详细电量 | 鼠标悬停在任务栏电量条上，或左键 / 右键点击打开菜单 |
| 调整横条左右位置 | 菜单 →「任务栏横条」→ 取消「锁定横条位置」后左右拖动；随时可点「重置到 `^` 左侧」复位 |
| 多台设备只显示其中 2–3 台 | 开启「多设备并排显示」，在菜单顶部直接点击设备名逐台勾选或取消 |
| 给两只鼠标设不同颜色或图标 | 菜单 →「设备管理与独立样式...」→ 选中设备后覆盖图标皮肤、图标类型或正常颜色 |
| 改用传统托盘小图标 | 菜单 →「任务栏横条」→ 取消「显示横条」（或勾选「同时显示托盘小图标」） |
| 开关开机自启 / 检查更新 | 菜单底部直接切换「开机自动启动」或点击「检查更新...」 |

## 设备支持与协议

支持提供兼容 **HID++ 2.0** 电量功能的罗技 USB 有线、蓝牙及接收器（Lightspeed / Unifying / Bolt）外设，接收器自动扫描槽位 `1–6`。

| 优先级 | HID++ 2.0 Feature ID | 说明 |
| :---: | :---: | --- |
| 1 | `0x1004` | UnifiedBattery（统一电量百分比与充电状态，精度最高） |
| 2 | `0x1001` | BatteryVoltage（由电池电压换算估算电量，悬停提示带 `≈`） |
| 3 | `0x1000` | BatteryStatus（传统分档电量状态） |

<details>
<summary><strong>常见问题（点击展开）</strong></summary>

- **没有检测到设备怎么办？**  
  先晃动鼠标或按键唤醒设备，然后在右键菜单点击「重新扫描设备」。少数老款固件不提供 HID++ 2.0 电量接口。
- **悬停提示里的 `≈` 和休眠数字是什么意思？**  
  `≈` 表示当前电量来自电压或分档估算；设备进入休眠或离线时，图标切换为暖金虚线样式并保留上次有效读数。
- **配置文件存在哪里？**  
  默认保存在 EXE 同目录的 `settings.json`（绿色便携）；若程序目录只读，则自动回退到 `%LOCALAPPDATA%\LogiBatteryTray\settings.json`。
- **换了 USB 口后别名不见了？**  
  设备标识由 USB 接口路径与接收器槽位生成，更换接口或重新配对后重新设置一次别名或独立样式即可。

</details>

## 自行构建

需要 Windows 10/11 x64 环境与 **Visual Studio 2022**（安装「使用 C++ 的桌面开发」工作负载及 Windows 11 SDK）。在仓库根目录执行：

```powershell
# 编译独立 Release EXE（产物位于 build\LogiBatteryTray_v*.exe）
.\build.bat

# 编译并运行全部原生回归测试（配置、协议、更新校验、悬停、非模态与资源泄漏检查）
.\build.bat test
```

### 命令行诊断与预览导出

```powershell
# 输出本机 HID++ 设备探测与耗时日志（公开分享前请留意其中包含的设备接口标识）
.\build\LogiBatteryTray_v2.3.exe --probe | Out-Host

# 导出全套皮肤与状态对比预览图
Start-Process .\build\LogiBatteryTray_v2.3.exe -ArgumentList '--preview-sheet build\preview.png' -Wait
```

## 更新记录

### v2.3
- 启动时自动关闭并清理经验证的旧版 EXE，按需迁移并备份配置；旧文件若被杀毒软件短暂占用则转入后台静默重试，不再弹占用报错打扰。
- 外观设置与设备管理升级为非模态独立任务栏窗口，支持同时打开与实时联动，开着设置窗仍可随时点击电量条呼出菜单。
- 手动「检查更新...」结果框与警告框改为独立置前窗口并在任务栏显示，避免被其他应用遮挡。

### v2.2
- 修复全屏应用（PPT、视频、游戏等）中按 `Win` 键呼出任务栏和开始菜单时电量横条未显示或被遮挡的问题，兼容 Windows 11 24H2 `ShellHost`、Start11 等第三方开始菜单及多屏场景。
- 接入 WinEvent 事件监听并关闭横条过渡动画，实现进出全屏时与任务栏即时同步显示与隐藏。
- 优化无常驻托盘图标时的 Windows 11 通知气泡投递稳定性。

### v2.1
- 首个公开原生单文件版本：任务栏透明悬浮电量条，默认采用「设备图标 (自动)」皮肤（自动识别鼠标、键盘和耳机），支持 5 种皮肤、6 套预设与字体/颜色自定义。
- 支持多设备并排自由勾选、别名/完全隐藏及单设备独立样式覆盖。
- 外观设置与设备管理采用 Windows 11 浅色卡片样式，内置深色 / 透明蓝 / 浅色三种底色实时预览与按钮悬停反馈。
- 新增 GitHub Releases 在线更新：每 6 小时自动检测、托盘提醒与菜单高亮，点击后 HTTPS 下载并校验 SHA-256 与文件版本，自动替换并清理旧文件。

## 许可证

本项目基于 [MIT License](LICENSE) 开源。
