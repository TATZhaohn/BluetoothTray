# BluetoothTray · 蓝牙托盘助手

一款轻量的 Windows 蓝牙音频托盘工具：**鼠标中键单击托盘图标，即可快速重连已配对的耳机或音箱**，无需在系统蓝牙列表中反复翻找。

![新版界面示意图](docs/interface.svg)

> 上方为根据 v1.2.0 源码菜单结构绘制的界面示意图，并非实机截图；设备名与地址为示例。

## 功能

- **音频直连**：固定设备、中键连接全部、右键「连接全部蓝牙音频设备」均改用 Windows 音频驱动重连接口，不再通过禁用/启用 A2DP 服务促使设备连接。
- **固定设备（单选）**：右键 →「绑定固定设备」选择一台，再到「中键连接方式」选择「固定设备」。中键首先只尝试这一台；成功即结束。若失败或在检测窗口内未确认成功，会自动尝试其他已配对蓝牙音频设备一次，同时继续观察原设备，不无限重试。未绑定时提示先选择，不自动连接所有设备。旧版多绑定配置只读取第一台，可重新选择。
- **全部设备**：中键可设为连接全部；也可右键临时执行「连接全部蓝牙音频设备」，不改变中键偏好。并行请求未连接的目标，原本已经连接的耳机不算本轮新增成功；新连上一台就提示成功，不必等全部结束。
- **状态反馈**：待机深灰，连接中浅灰；确认成功后保持浅灰 500 ms 再闪绿色，整轮未确认成功则立即闪红色。闪 4 次，彩色与间隔各 250 ms，随后恢复深灰。关闭通知气泡仍有图标反馈。绿灯表示检测到蓝牙连接建立或播放端点已就绪，并不保证已切为默认输出或已经出声。
- **菜单和显示**：启用 Per-Monitor DPI Awareness V2，改善高分屏菜单模糊。「绑定固定设备」为悬停展开的原生二级菜单，圆点标示选中项，可取消绑定；选择后在原位置重新打开一级菜单。已移除旧版中误导性的「当前逻辑」字样。
- **保留功能**：单文件运行、单实例、开机自启、通知气泡开关；按当前 Windows 用户保存设置（`HKCU\Software\BluetoothTray` 的 `MiddleMode` / `FixedDevices` / `ShowNotifications`）。不生成运行日志，不强制结束旧进程，不删除系统托盘缓存，没有常驻高频扫描。

## 下载

- [最新版本 Release](https://github.com/TATZhaohn/BluetoothTray/releases/latest) — 直接下载 `BluetoothTray.exe`
- 当前版本 **v1.2.0**：`BluetoothTray.exe`，248,832 字节（243 KiB）
- SHA-256：`63EAB0B5D267BA22892DF175828B34376830B2DA5AC7BBDDE9617D611FE2923A`
- 单文件 exe，Windows 10 / 11 x64，无运行时依赖，MIT 许可

## 使用

1. 下载（或自行编译）`BluetoothTray.exe`，放到任意目录双击运行
2. 托盘出现图标（小图标可能被 Windows 折叠，点任务栏 `^` 展开）
3. **中键单击**托盘图标 → 按当前模式连接；**右键**图标 → 菜单
4. 固定设备：右键 →「绑定固定设备」→ 选择一台设备 → 右键 →「中键连接方式」→「固定设备」
5. 想让它开机自动运行，右键菜单勾选「开机自动启动」

> 只对**已配对**的设备生效，本工具不负责配对。

### 从旧版升级

1. 右键托盘图标 →「退出」旧版
2. 用新版 `BluetoothTray.exe` 覆盖原位置的同名文件
3. 双击启动；原有设置与开机自启保持不变

## 构建

需要 Visual Studio（含「使用 C++ 的桌面开发」工作负载）或 Build Tools，Windows 10 / 11 x64：

```bat
build.bat
```

`build.bat` 会通过 `vswhere` 自动定位 `vcvars64.bat`；如果没找到，设置环境变量 `VCVARS` 指向本机的 `...\VC\Auxiliary\Build\vcvars64.bat` 再运行。

也可以用 GitHub Actions 自动编译（见 `.github/workflows/build.yml`），push 后在 Actions 页面下载 Artifact。

`src/check-direct.cpp` 是源码自检/本机蓝牙检查程序，需要本机蓝牙适配器、已配对设备和音频端点，不参与通用构建和 CI，也不能当成任何机器都能通过的纯单元测试。

## 原理

- 通过 `bthprops.cpl` 导出的 `BluetoothFindFirstRadio` / `BluetoothFindFirstDevice` 枚举已配对的蓝牙音频设备（Class of Device major = `0x04`）
- 通过 Windows 音频设备拓扑找到与设备地址匹配的蓝牙播放端点，使用 `IKsControl` 发送 `KSPROPERTY_ONESHOT_RECONNECT` 请求重连，不再通过禁用/启用 A2DP 服务
- 状态检测结合蓝牙连接状态与音频播放端点就绪，避免只凭请求返回值判断成功
- 连接请求与检测放在后台线程，不阻塞菜单和托盘 UI

## 目录

```
BluetoothTray/
├─ build.bat                  # 一键编译
├─ src/
│  ├─ BluetoothTrayDirect.cpp # 全部源码（正式入口）
│  ├─ check-direct.cpp        # 源码自检 / 本机蓝牙检查程序
│  ├─ app.rc                  # 资源脚本（4 个图标，ID 101-104）
│  ├─ app.ico                 # 托盘 / exe 图标
│  ├─ busy.ico                # 连接中图标
│  ├─ success.ico             # 成功图标
│  └─ failure.ico             # 失败图标
└─ docs/
   └─ interface.svg           # 新版界面示意图
```

## 已知限制

- 只处理已配对设备，不做配对 / 删除
- 设备不在蓝牙范围内、或系统蓝牙服务被停用时无法连接
- 绿灯只表示蓝牙连接已建立或播放端点已就绪，不保证系统已切换默认输出或已经出声
- 固定设备只支持绑定一台；旧版多台绑定配置只读取第一台
- 不同机型和驱动的连接耗时不同，不保证与系统面板内部实现完全一致

## License

[MIT](LICENSE)

---

作者：[TATZ趙](https://tatzhao.top)
