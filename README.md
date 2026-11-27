# RemoteControl — C++/Win32 局域网远程桌面

被控端后台静默运行（抓屏 / 键鼠注入 / 文件传输 / 剪贴板 / 声音 / 摄像头），控制端是 Win32 GUI。
自研二进制协议 + 流式拆包，双端共用 `src/common/protocol.h`。

## 项目文档

从 [项目文档入口](docs/README.md) 查看架构设计、使用手册、API 与通信协议、功能需求和构建维护说明。

## 目录结构

```
1/
├─ RemoteControl.sln          解决方案（VS2022 直接打开）
├─ src/
│  ├─ common/                 双端共用协议
│  │  ├─ protocol.h           命令号、消息结构和协议常量
│  │  ├─ packet_framing.h     TCP 封包、流式拆包和帧长度校验
│  │  └─ rc_phase4.h          声音/摄像头/麦克风协议扩展
│  ├─ agent/                  被控端（RemoteControl.exe）
│  │  ├─ agent_main.cpp       主程序：参数解析、监听、主循环
│  │  ├─ agent_session.cpp    会话：连接管理、心跳、命令分发
│  │  ├─ agent_screen.cpp     抓屏与变化区域检测
│  │  ├─ agent_screen_codec.cpp PNG/JPEG 帧编码
│  │  ├─ agent_input.cpp      键鼠输入注入
│  │  ├─ agent_fs.cpp         文件浏览与目录操作
│  │  ├─ agent_paths.cpp      路径编码、规范化和文件沙箱
│  │  ├─ agent_transfer.cpp   上传、下载与会话内传输状态
│  │  ├─ agent_clip.cpp       剪贴板协商、通知与会话状态
│  │  ├─ agent_clip_win.cpp   Windows 剪贴板读写与格式转换
│  │  ├─ agent_clip_files.cpp 剪贴板文件校验与暂存
│  │  ├─ agent_deploy.cpp     开机自启/部署
│  │  ├─ audio_capture.cpp    WASAPI 环回/麦克风采集
│  │  ├─ audio_endpoints.cpp  音频设备枚举、排序与设备初始化辅助
│  │  ├─ audio_samples.cpp    PCM 格式识别、转换与增益
│  │  ├─ camera_capture.cpp   Media Foundation 摄像头采集
│  │  ├─ camera_formats.cpp   像素格式转换与 JPEG 编码
│  │  ├─ rc_service.cpp/.h    内置守护服务
│  │  └─ RemoteControl.vcxproj
│  ├─ client/                 控制端（client.exe）
│  │  ├─ client.cpp           公共核心：日志/网络发送/连接状态/client.ini
│  │  ├─ client_core.h        日志和连接的轻量公共接口
│  │  ├─ client_main.cpp      程序入口 + 主窗口过程
│  │  ├─ client_ui.cpp        面板命令与连接事件
│  │  ├─ client_ui_panel.cpp  控件创建与页签状态
│  │  ├─ client_ui_layout.cpp 面板排版
│  │  ├─ client_ui_view.cpp   缩放、全屏与截图操作
│  │  ├─ client_view.cpp      远程视图窗口与鼠标转发
│  │  ├─ client_render.cpp    画面帧解码、绘制与缓存
│  │  ├─ client_keyboard.cpp  键盘钩子与异步转发
│  │  ├─ client_session.cpp   连接、收包线程、心跳和画面请求
│  │  ├─ client_packets.cpp   回包分发与业务响应
│  │  ├─ client_files.cpp     文件浏览与文件页命令
│  │  ├─ client_drag_files.cpp  文件拖出、下载与 OLE 交接
│  │  ├─ client_file_transfer.cpp  文件传输、进度与下载文件提交
│  │  ├─ client_console.cpp   控制台控件、输出与历史
│  │  ├─ client_commands.cpp  命令分发与帮助
│  │  ├─ client_locals.cpp    跨模块共享状态 + 通用小工具
│  │  ├─ client_shared.h      跨模块共享声明（原型/全局/控件 ID）
│  │  ├─ client_clip.cpp      剪贴板协议、协商与同步状态
│  │  ├─ client_clipboard_win.cpp   Windows 剪贴板格式与粘贴
│  │  ├─ client_clipboard_files.cpp 剪贴板文件流与接收暂存
│  │  ├─ client_device.cpp    设备列表与界面命令
│  │  ├─ client_device_discovery.cpp  TCP 探测与局域网发现
│  │  ├─ client_recording.cpp  键鼠录制与保存
│  │  ├─ client_replay.cpp    事件解析与键鼠回放
│  │  ├─ client_camera.cpp    摄像头小窗口
│  │  ├─ client_audio.cpp     声音/麦克风回传播放
│  │  ├─ client_android_export.cpp  安卓 APK 导出与保存对话框
│  │  ├─ android_apk_data.h   生成物：内嵌安卓被控端 APK
│  │  └─ client.vcxproj
│  └─ service/                独立守护服务（RCSvc.exe）
│     ├─ RCSvc.cpp            命令行入口与启动路径解析
│     ├─ service_install.cpp  Windows 服务安装、配置、启停与卸载
│     ├─ service_runtime.cpp  服务状态与交互式会话中的 agent 进程管理
│     └─ RCSvc.vcxproj
├─ docs/                      架构、手册、协议、需求与维护文档
├─ tools/                     启动被控端.bat、网络测试.bat
├─ samples/                   测试用数据
└─ _archive/backups/          整理前的历史备份
```

## 构建

安装 Visual Studio 2022 的「使用 C++ 的桌面开发」工作负载，并选装 MSVC v143 x64/x86、Windows SDK 和 C++ ATL。打开 `RemoteControl.sln`，选择 `Release | x64` 生成。也可以在 VS2022 的 x64 Native Tools 命令提示符中进入项目根目录后运行：

```bat
MSBuild RemoteControl.sln /p:Configuration=Release /p:Platform=x64 /v:m /m
```

产物：

- `x64\Release\RemoteControl.exe` — 被控端
- `x64\Release\client.exe` — 控制端
- `x64\Release\RCSvc.exe` — 守护服务

> 编译前先结束同名的 exe，否则链接会因文件占用失败。
> 源码统一保存为 UTF-8。`Directory.Build.props` 为三个项目统一指定 MSVC 的源码字符集。

## 运行

```bat
:: 被控端（静默，无窗口）
x64\Release\RemoteControl.exe --port 9999 --root "D:\Share" --log agent.log

:: 控制端
x64\Release\client.exe 192.168.1.20 9999
```

被控端参数：`--port N`、`--root <dir>`（文件沙箱）、`--log <file>`、`--console`（调试）、
`--install/--uninstall`（开机自启）、`--stop`（结束同端口实例）、`--keep-old`、`--backup`。

使用 `--root <dir>` 启动的实例独立运行，并拒绝修改开机自启设置。安装自启服务时请单独启动部署模式。

## 已知限制

- **无认证、无加密**：能连上端口即可使用远程控制功能，仅限可信局域网。`--root` 用于限制文件类操作的路径范围。
- 键鼠注入需要被控端处于已登录的活动桌面会话。
- 每个被控端实例同一时刻处理一个控制端会话，当前会话结束后处理下一连接。

## 操作要点（v14 起）

- **连接和画面**。上方两行分别用于连接和画面设置。地址或端口输入框内可按回车连接，连接中可用「断开」取消。状态区显示连接阶段和当前会话的分辨率、帧率及延迟。文件、命令行、录制和工具通过右侧页签切换。
- **收起/展开右侧面板**：面板右上角的「收起面板」按钮，收起后画面独占窗口，退出全屏或重开程序恢复展开。
- **全屏（Ctrl+Alt+F11 或按钮）**：面板与所有控件会被隐藏，只有画面窗口接收点击，不会误触到设置。
- **拖拽下载**：在「文件操作」页的列表里按住一个文件往外拖（拖到资源管理器/桌面）——控制端会先把它下载到
  `%TEMP%\RemoteControlDrop\<时间戳>\`，随后就是普通的文件拖放。大文件期间界面仍可操作，等下载完才开始拖；
  临时目录里的文件不会自动删除，确认拷走后可自行清理。
- **声音**：连上被控端后自动开始回传系统声音（本机自测也开）；麦克风不自动开，避免啸叫，需要时在「工具」页点「麦克风」。
- **剪贴板双向同步**：勾选「剪贴板同步」后，在一端用 Ctrl+C 复制文字、富文本（HTML/RTF）、图片或普通文件，在另一端用 Ctrl+V 粘贴。
  文字分块会先在接收端组装，再写入 Windows 剪贴板。文件先校验并暂存，再交给资源管理器粘贴，大文件耗时取决于网络和文件大小。
  两端都更新后可协商完整文件流和剪贴板批次编号，避免把上一轮复制的数据粘贴进当前批次。
  被控端使用 `--root` 时，接收的剪贴板文件暂存于该目录内。
- **键盘接管（v16）**：键盘焦点在远程画面上时，**所有按键**（含 Win/Alt/Ctrl）都在本机吞掉并发给被控端，不会再出现
  "Win 键开本机开始菜单 / Alt+Tab 切本机窗口 / Alt+F4 关掉控制端"之类的问题；焦点移到面板输入框、对话框或其他程序时
  全部放行，本机 Ctrl+C/V 照常可用。按键经队列异步发送，网络拥塞不会卡住系统键盘；按下-抬起严格成对（断线后重连也不会卡键）。
  控制端自己的快捷键：**Ctrl+Alt+F11**（全屏）、**Ctrl+Alt+F12**（适应窗口）；**全屏时按 Esc 直接退出全屏**。
  F11 原样发给被控端（远端浏览器全屏可用）。**Ctrl+Shift+Esc 只在本机打开任务管理器**（全量接管下系统热键收不到，
  所以控制端直接拉起 taskmgr；远端任务管理器用命令行 `taskmgr`）。`Ctrl+Alt+Del` 是 Windows 安全序列，任何程序都拦不住。
- **键鼠录制/回放**：录制页两个下拉可选端——录制端「控制端（录本机在画面上的操作）」或「被控端（远端采样）」，
  回放端「被控端（远端执行）」或「控制端（本机 SendInput 执行）」。含滚轮；时长到点自动停止，
  回放中可点「停止」取消；录制文本可「保存文件」留档。
