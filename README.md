# BluetoothTray · 蓝牙托盘助手

一个零依赖的 Windows 托盘小工具：**中键单击托盘图标，一键连接已配对的蓝牙音频设备**。支持「全部音频设备」和「固定设备（1~3 个）」两种中键连接模式。

![托盘菜单](docs/tray-screenshot.png)

Windows 11 里，蓝牙耳机从「已配对」到「已连接」通常要点 3~4 次（设置 → 蓝牙和设备 → 设备 → 连接），换耳机、重新开会时尤其麻烦。这个工具只做一件事：把它变成单击一次。

## 功能

- **中键单击托盘图标** → 按当前选择的方式连接已配对的蓝牙音频设备
- **中键连接方式**（右键菜单单选，记忆选择）：
  - **全部蓝牙音频设备** — 原有逻辑，连接全部已配对音频设备（默认）
  - **固定设备** — 只连接绑定好的 1~3 台设备，其余设备不枚举、不探测、不等待
- **绑定固定设备…** — 列出所有已配对蓝牙设备（名称 + 地址尾号区分重名），点一下勾选、再点一下取消，最多绑定 3 台；支持「清空绑定」「完成」
- 固定设备模式下的连接已专门优化：只按绑定地址查询设备信息、多台设备并行发起连接、结果检测只查绑定地址且 50ms 轮询（发起后立即检查一次）
- **右键菜单**：连接全部 / 中键连接方式 / 绑定固定设备… / 开机自动启动 / 显示通知气泡 / 退出
- 原生 Win32 + C++，单文件 `BluetoothTray.exe`（约 200 KB），**无任何运行时依赖**
- 开机自启只写 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`，不装服务、不写系统目录
- 设置保存在 `HKCU\Software\BluetoothTray`（模式、绑定设备、气泡开关），重启后保留

## 下载

- [最新版本 Release](https://github.com/TATZhaohn/BluetoothTray/releases/latest) — 直接下载编译好的 `BluetoothTray.exe`

## 使用

1. 下载（或自行编译）`BluetoothTray.exe`，双击运行
2. 托盘出现蓝紫色圆形图标（小图标可能被 Windows 折叠，点任务栏 `^` 展开）
3. 中键单击图标 → 按当前模式连接；右键图标 → 菜单
4. 要使用固定设备模式：右键 →「绑定固定设备…」→ 勾选您要用的设备 →「完成」→ 右键 →「中键连接方式」→「固定设备」
5. 想让它开机自动运行，右键菜单勾选「开机自动启动」

> 只对**已配对**的设备生效，本工具不负责配对。

## 构建

需要 Visual Studio（含「使用 C++ 的桌面开发」工作负载）或 Build Tools，仅支持 x64 Windows 10 / 11。

```bat
build.bat
```

`build.bat` 会通过 `vswhere` 自动定位 `vcvars64.bat`；如果没找到，设置环境变量 `VCVARS` 指向你本机的 `...\VC\Auxiliary\Build\vcvars64.bat` 再运行。

也可以用 GitHub Actions 自动编译（见 `.github/workflows/build.yml`），push 后在 Actions 页面下载 Artifact。

## 原理

- 通过 `bthprops.cpl` 导出的 `BluetoothFindFirstRadio` / `BluetoothFindFirstDevice` 枚举已配对的蓝牙设备
- 对蓝牙音频设备（Class of Device major = `0x04`）或绑定设备调用 `BluetoothSetServiceState` 连接 A2DP 服务（GUID `0000110B-0000-1000-8000-00805F9B34FB`）
- 固定设备模式下按绑定地址直接调用 `BluetoothGetDeviceInfo`（不枚举全部设备），每台一个线程并行连接；结果检测只查绑定地址，50ms 间隔轮询，最多 3 秒
- 「全部」模式下连接后轮询最多 3 秒，确认设备真正进入已连接状态再提示结果
- 整个程序是一个隐藏窗口 + 托盘图标 + 一个后台连接线程，退出即清理，不驻留额外进程

## 目录

```
BluetoothTray/
├─ build.bat              # 一键编译
├─ src/
│  ├─ BluetoothTray.cpp   # 全部源码
│  ├─ app.rc              # 资源脚本（图标）
│  └─ app.ico             # 托盘 / exe 图标
├─ legacy/                # 早期 PowerShell 原型（独立可用，无需编译）
│  ├─ Connect-All-Bluetooth.ps1     # 连接全部已配对音频设备
│  ├─ Connect-BluetoothDevice.ps1   # 按名字连接指定设备
│  └─ Clear-TrayIconCache.bat       # 清理任务栏图标缓存（图标不显示时用）
└─ docs/
   └─ tray-screenshot.png            # 托盘截图
```

## 已知限制

- 只处理已配对设备，不做配对 / 删除
- 耳机不在蓝牙范围内时无法连接（会提示「已请求连接，但没收到响应」）
- 系统蓝牙服务（bthserv）被停用时无法工作
- 连接本质是「请求连接 A2DP 服务」，最终是否成功由设备决定
- 固定设备模式选择后如果尚未绑定任何设备，中键会临时按「全部音频设备」的老逻辑执行

## License

[MIT](LICENSE)

---

作者：[TATZ趙](https://tatzhao.top)
