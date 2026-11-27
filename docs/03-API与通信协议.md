# API 与通信协议

本文对应 `RemoteControl.sln` 的 Windows 控制端和被控端。下文用 **C** 表示控制端 `client.exe`，用 **A** 表示被控端 `RemoteControl.exe`。方向以应用层消息的发送方为准。

## 接口与端口

| 接口 | 使用方式 | 职责 |
|---|---|---|
| 远程会话 | C 主动连接 A 的 IPv4 TCP 地址，默认端口 `9999`，由 A 的 `--port <端口>` 配置 | 画面、输入、文件、剪贴板、设备状态与媒体流 |
| 局域网发现 | C 向 IPv4 UDP `9998` 广播，A 向请求来源地址和端口单播响应 | 获取被控端地址、TCP 端口和协议版本 |
| 本地程序入口 | `client.exe [IPv4地址] [端口]` 或 `client.exe --dev "<设备子命令>"` | 打开控制端窗口并预填地址，或无窗口运行设备命令 |
| 被控端程序入口 | `RemoteControl.exe --port <端口> --root "<目录>" --log "<文件>"` | 配置监听端口、文件范围和日志位置 |
| 守护服务入口 | `RCSvc.exe --install`、`--uninstall`、`--run` | 在本机安装、卸载服务或前台调试，远程会话由被控端进程提供 |

C 使用 IPv4 数字地址建立 TCP 连接。A 绑定 `0.0.0.0:<端口>`，按顺序处理连接，一次只有一个活动会话。其他连接可能已完成 TCP 握手，但要等当前会话退出才进入应用层消息处理。窗口内的 `help`、`ls`、`audio` 等是控制端解释的本地命令，需要远程操作时再由控制端发送相应消息。TCP 探测只确认端口可连接，可用 `CMD_TESTCONNECT` 验证 RemoteControl 应用层响应。 [会话监听](../src/agent/agent_session.cpp) · [连接实现](../src/client/client.cpp) · [使用手册](02-使用手册.md)

## TCP 包格式

所有多字节整数按**小端序**传输。下文的 `i32`、`u32`、`u64` 和 `u16` 分别表示 32 位有符号、32 位无符号、64 位无符号和 16 位无符号整数。定长字节数组的长度包括字符串的 NUL 结束位置。结构表按线上字段顺序排列。

| 偏移 | 长度 | 字段 | 规则 |
|---:|---:|---|---|
| 0 | 4 | `magic:i32` | 固定 `0x12345678`，线上字节 `78 56 34 12` |
| 4 | 4 | `cmd:i32` | 命令号 |
| 8 | 4 | `body_len:i32` | 负载字节数，范围 `0..16,777,216` |
| 12 | `body_len` | `body` | 内容由命令号解释。零长度消息只有包头 |

例如，空负载的 `CMD_HELLO`（201）为 `78 56 34 12 C9 00 00 00 00 00 00 00`。TCP 按字节流接收，需要累计完整的 `12 + body_len` 字节。一次读取可能只包含包的一部分，也可能包含多个包。当前拆包器会寻找魔数并跳过长度非法的候选包头。不同业务消息可交错到达，应按命令号和业务字段分发。包头没有通用请求编号，文件数据用 `file_id` 关联，剪贴板数据用协商后的批次编号与文件索引关联。 [封包与流式拆包实现](../src/common/packet_framing.h)

## 建连、心跳与发现

1. C 建立 TCP 会话后可发送 `CMD_TESTCONNECT`（200），A 以相同命令号和空负载回显。C 用空负载 `CMD_HELLO`（201）查询版本，A 返回 `CMD_HELLO_RES`（202）。
2. `HelloInfo.proto_version` 当前为 **5**，与 UDP 发现响应一致。源码中另有历史常量 `RC_PROTOCOL_VER=3`，实际回包使用 `RC_PROTO_VERSION`。C 约两秒未收到 HELLO 响应时提示对端可能过旧，HELLO 只交换版本与能力。
3. C 约每 5 秒发送空负载 `CMD_HEARTBEAT`（6），A 回显空负载。C 在接收超时分支中以约 20 秒无心跳响应为断线条件。A 在接收超时分支中以约 30 秒未收到任何字节为会话空闲条件。C 可用空负载 `CMD_DISCONNECT`（8）结束会话，无确认包。
4. UDP 发现请求为 ASCII `RC_DISCOVER_V1`，无需结尾 NUL。A 响应一个独立的 76 字节 `DiscReply`，含 `magic:i32=0x12345679`、`proto:i32`、`port:u16`、`rsv:u16=0`、`name:char[64]`。端口字段也按小端序读取。被控端 IP 取自 UDP 响应的来源地址。发现只提供连接信息，操作仍通过 TCP。 [控制端会话](../src/client/client_session.cpp) · [被控端会话和发现](../src/agent/agent_session.cpp) · [控制端发现](../src/client/client_device_discovery.cpp)

`HelloInfo` 共 72 字节，依次为 `proto_version:i32`、`caps:i32`、`build:char[64]`。当前被控端置位 `0x001` 画面、`0x002` 文件、`0x004` 系统信息、`0x008` 光标、`0x010` 键鼠录制、`0x020` 基础剪贴板、`0x040` 系统声音、`0x080` 摄像头和 `0x100` 麦克风。头文件中历史别名 `RC_CAP_CLIPADV` 与系统声音共享 `0x040`，高级剪贴板能力以独立通道 HELLO 为准。`RC_CAP_LOCALREC=0x200` 有定义，当前被控端 HELLO 未置位。 [主协议定义](../src/common/protocol.h) · [媒体扩展](../src/common/rc_phase4.h)

## 消息索引

| 编号 | 命令 | 方向 | 负载和响应 |
|---:|---|---|---|
| 1 | `CMD_SCREEN` | 双向 | C 请求通常为空，也可带 `ScreenCtrl`。A 回复 `ScreenFrameHead` 与图像字节 |
| 2 | `CMD_MOUSE` | C → A | `Mouse`。无逐条确认 |
| 4 | `CMD_KEYBOARD` | C → A | `KeyBoard`。无逐条确认 |
| 6 | `CMD_HEARTBEAT` | 双向 | 空负载请求和回显 |
| 8 | `CMD_DISCONNECT` | C → A | 空负载，结束会话 |
| 10 / 11 | `CMD_FILE_LIST` / `CMD_FILE_LIST_RES` | C → A / A → C | 目录路径字节 / 目录文本或 `err:` |
| 12 | `CMD_FILE_DOWNLOAD` | C → A | `FileRequest`，后续通过 14、15 返回数据 |
| 13 | `CMD_FILE_UPLOAD_BEGIN` | C → A | `FileRequest`，随后由 C 发送 14、15 |
| 14 | `CMD_FILE_DATA` | 双向 | `FileChunk` 与文件字节 |
| 15 | `CMD_FILE_END` | 双向 | `FileChunk`，表示结束、错误或中止 |
| 16 / 17 | `CMD_FILE_OP` / `CMD_FILE_OP_RES` | C → A / A → C | `FileOp` / `ok` 或 `err:` 文本 |
| 18 | `CMD_FILE_PROGRESS` | A → C | 上传结果、错误或改存路径提示文本 |
| 30 / 31 | `CMD_SYSINFO` / `CMD_SYSINFO_RES` | C → A / A → C | 空请求 / 主机、用户、系统、屏幕、内存、文件根及日志等诊断文本 |
| 40 | `CMD_SCREEN_CTRL` | C → A | `ScreenCtrl`，更新后续画面配置 |
| 50 / 51 | `CMD_CLIPBOARD` / `CMD_CLIPBOARD_RES` | C → A / A → C | `ClipReq` 与可选文本 / `ClipReq` 与结果文本 |
| 52 | `CMD_CLIP_CHANNEL` | 双向 | `ClipMsg` 与按子命令解释的负载 |
| 60 / 61 | `CMD_CURSOR` / `CMD_CURSOR_RES` | C → A / A → C | 空请求 / `CursorInfo` |
| 62 / 63 | `CMD_INPUT_REC` / `CMD_INPUT_LOG` | C → A / A → C | `InputRecReq` / `InputLog` 与录制或状态文本 |
| 64 | `CMD_KEYTEXT` | C → A | 严格 UTF-8 文本，A 转成 UTF-16 并通过 Windows `SendInput` 注入 |
| 70 / 71 / 72 | `CMD_AUDIO` / `CMD_AUDIO_FRAME` / `CMD_AUDIO_RES` | C → A / A → C / A → C | `AudioReq` / `AudioFrameHead` 与 PCM / 状态文本 |
| 73 / 74 / 75 | `CMD_CAMERA` / `CMD_CAMERA_FRAME` / `CMD_CAMERA_RES` | C → A / A → C / A → C | `CameraReq` / `CameraFrameHead` 与 JPEG / 状态文本 |
| 76 / 77 / 78 | `CMD_MIC` / `CMD_MIC_FRAME` / `CMD_MIC_RES` | C → A / A → C / A → C | `AudioReq` / `AudioFrameHead` 与 PCM / 状态文本 |
| 200 | `CMD_TESTCONNECT` | 双向 | 空负载应用层探测和回显 |
| 201 / 202 | `CMD_HELLO` / `CMD_HELLO_RES` | C → A / A → C | 空请求 / `HelloInfo` |
| 210 / 211 | `CMD_AUTOSTART` / `CMD_AUTOSTART_RES` | C → A / A → C | `op:i32` / `ok:`、`warn:`、`err:` 或 `status:` 等诊断文本 |

当前派发器没有实现的保留编号包括 `20/21` Shell、`32/33/34` 进程列表与结束进程、`35` 电源、`53` 剪贴板独立清单、`65` 绝对鼠标扩展。实际鼠标坐标走消息 `2`，剪贴板清单走消息 `52` 的 `OFFER`。对于未知命令，当前派发器记录日志，调用方应自行设响应超时。 [被控端消息派发](../src/agent/agent_session.cpp) · [控制端消息派发](../src/client/client_packets.cpp)

## 画面、输入与录制

| 结构 | 字节数 | 线上字段与取值 |
|---|---:|---|
| `ScreenCtrl` | 20 | `fps:i32, quality:i32, encode:i32, monitor:i32, force_full:i32`。编码 `0=PNG`、`1=JPEG`。A 接受 16 字节旧前缀，补零处理末尾字段，帧率字段夹到 0–60，质量夹到 10–100。当前 Windows 抓屏使用主屏，C 通常发送 `monitor=1`。 |
| `ScreenFrameHead` | 32 | `x, y, w, h, full_w, full_h, format, flags` 均为 `i32`。标志 `1=整帧`、`2=局部帧`、`4=无像素`。按回包的 `format` 解码。 |
| `Mouse` | 16 | `action:i32, x:i32, y:i32, delta:i32`。坐标用被控端像素。滚轮用 `delta`，通常每格 ±120。 |
| `KeyBoard` | 16 | `virtual_code:i32, key_status:i32, scan_code:u32, flags:u32`。按下 `0`、松开 `2`，`flags` 的 `0x1` 表示扩展键。 |
| `CursorInfo` | 24 | `x, y, screen_w, screen_h, monitor_w, monitor_h` 均为 `i32`。前两项为光标位置，后两项是光标所在显示器尺寸，取不到时为零。 |
| `InputRecReq` | 16 | `flags, duration_ms, sample_ms, stop` 均为 `i32`。录鼠标位 `0x1`、键盘位 `0x2`，`flags=0` 查询。时长 `0` 表示手动停止，`stop!=0` 停止本次录制。采样间隔 5–500 ms，越界时用 15 ms。 |
| `InputLog` | 8 | `index:i32, last:i32`，后接文本字节。录制正文按不超过 48 KiB 分块，`last=1` 表示完成。状态提示也复用此消息。 |

鼠标动作 `1` 为移动，`2–7` 为左、右、中键依次按下或松开，`8–10` 为三键单击，`11–13` 为三键双击，`14/15` 为纵向和横向滚轮，`16–19` 为两个侧键按下或松开。 [输入枚举](../src/common/protocol.h) · [注入实现](../src/agent/agent_input.cpp)

C 以一问一答节奏请求画面。首次连接、重连或丢失画面基准时用 `force_full` 请求整帧。局部帧按 `(x,y,w,h)` 覆盖当前整屏缓冲。`w=h=0` 且带 `RC_FR_NODATA` 时仍算收到一帧响应，可继续请求。无像素响应也可能来自暂时无法捕获或编码的情况。文件传输活跃时，当前 C 会将请求帧率限制在 5 fps 以让出带宽。 [画面生成](../src/agent/agent_screen.cpp) · [画面请求](../src/client/client_session.cpp)

录制正文使用制表符分隔，可见 `t=<毫秒>\tmouse\tmove\t<x>\t<y>`、`t=<毫秒>\tmouse\t<left/right/middle>\t<down/up>\t<x>\t<y>`、`t=<毫秒>\tkey\t<VK十六进制>\t<down/up>`。被控端键盘记录可追加可读键名。控制端本地录制还可能带 `#screen\t<宽>\t<高>` 和 `mouse\twheel\t<delta>\t<x>\t<y>` 行。回放由控制端解析记录后发送普通鼠标或键盘消息，选择本机回放时走本机输入。 [远端录制](../src/agent/agent_recording.cpp) · [本地录制](../src/client/client_recording.cpp) · [回放实现](../src/client/client_replay.cpp)

## 文件浏览与传输

| 结构 | 字节数 | 线上字段与取值 |
|---|---:|---|
| `FileRequest` | 540 | `file_id:u32, offset:u64, file_size:u64, path:char[520]`。普通下载和上传从 `offset=0` 开始。上传 `file_size=0` 可表示零字节文件或未声明总量。 |
| `FileChunk` | 20 | `file_id:u32, offset:u64, data_len:u32, flags:u32`。数据包尾随 `data_len` 字节，每块最大 64 KiB。标志 `1=BEGIN`、`2=DATA`、`4=END`、`8=ERROR`。 |
| `FileOp` | 1044 | `op:i32, path1:char[520], path2:char[520]`。`1` 删除文件或空目录，`2` 创建目录，`3` 将 `path1` 重命名为 `path2`。 |

- **目录**。消息 `10` 的负载为路径字节。空路径从 `--root` 指定目录开始，无该选项时从 `C:\` 开始。消息 `11` 成功时首行是 `@path\t<目录>\n`，随后每行是 `<D或F>\t<名称>\t<字节数>\t<本地修改时间>\n`。失败以 `err:` 开头。目录返回文本由被控端的 Windows ANSI 代码页生成。路径请求接受 UTF-8，并有 ANSI 兼容逻辑。
- **下载**。C 发送 `12`，A 以相同 `file_id` 发送零个或多个 `14`，最后发送 `15`。结束头的 `offset` 是累计到的位置，`data_len=0`。错误用 `RC_FF_ERROR`。当前 C 一次接收一个普通文件下载，并在结束校验通过后提交临时文件。
- **上传**。C 发送 `13`，紧接着发送连续偏移的 `14`，以 `15` 提交或中止。声明总量时会校验最终大小。A 使用 `18` 报告写入结果，失败时还可发送带 `RC_FF_ERROR` 的 `15`。从零偏移开始的上传先写临时文件再提交。非零偏移可在已有文件上续传，当前 GUI 默认从零开始。
- **范围**。`--root` 约束普通文件路径和被控端的剪贴板文件收发。路径校验包括根目录包含关系、危险路径分量及沙箱内的重解析点。沙箱外模式下，部分上传失败可改存被控端桌面并用 `18` 通知。消息 `210` 的 `op=0/1/2` 分别为关闭、开启、查询自启，沙箱模式只允许查询。 [文件与目录处理](../src/agent/agent_fs.cpp) · [路径解析](../src/agent/agent_paths.cpp) · [传输实现](../src/agent/agent_transfer.cpp) · [自启处理](../src/agent/agent_deploy.cpp)

## 剪贴板

基础剪贴板消息 `50` 使用 4 字节 `ClipReq`（`op:i32`）。`0` 读取、`1` 写入、`2` 清空。写入时头后附 UTF-8 文本。消息 `51` 返回操作头和内容或诊断字符串。当前 C 兼容旧版本无操作头的回包。自动双向同步使用单独的 `52` 通道。 [基础剪贴板和被控端通道](../src/agent/agent_clip.cpp) · [控制端基础响应](../src/client/client_packets.cpp)

`ClipMsg` 为 40 字节，依次为 `msg:i32, fmt:i32, seq:u32, offset:u64, size:u64, last:i32, count:i32, flags:i32`。格式位为 `0x01` 文本、`0x02` RTF、`0x04` HTML、`0x08` PNG、`0x10` 文件、`0x20` DIB、`0x40` Unicode 文本。位图在当前双方互通流程中主要以 PNG 交换。文本走 UTF-8，HTML 与 RTF 保持各自格式字节。声明的格式位代表协议可描述的格式，能否使用还取决于双方实现。

| 子命令 | 含义 | 字段与负载 |
|---:|---|---|
| 1 `HELLO` | 协商通道 | `fmt` 为格式位。C 的 `flags` 位 `0x1` 为双向同步开关，`0x2` 为完整文件流能力，`0x4` 为批次编号能力。A 回传自身的文件流和批次编号能力。 |
| 2 `OFFER` | 宣告可用内容 | 普通文本或图片以 `fmt` 和 `size` 宣告。文件以 `count` 和紧随其后的定长描述符数组宣告。 |
| 3 `REQUEST` | 请求内容 | `fmt` 选定格式。文件用 `seq` 指定零基清单索引，`offset` 指定起点。 |
| 4 `DATA` | 返回内容 | 头后接数据，`offset` 为本块起点，当前发送方使用 `size` 表示完整内容或单个文件总量，`last=1` 表示该内容或该文件的最后一块。 |
| 5 / 6 `LOCK` / `UNLOCK` | 暂停或恢复剪贴板通知 | A 在接收文件时发送，A 的接收处理也识别此标志，用于协调通知和防回环。 |
| 7 `ABORT` | 取消或失败 | 可携带诊断文本，释放对应批次的收发状态。 |
| 8 `PASTE` | 触发粘贴 | 接收端向当前前台应用模拟 Ctrl+V。实际能否粘贴取决于本地应用和权限。 |

双方协商支持批次编号后，`OFFER` 使用非零 `flags` 标识一批剪贴板内容，相关 `REQUEST`、`DATA` 和 `ABORT` 等回显同一编号。老版本兼容使用 `flags=0`。C 对旧被控端也可按块继续请求。支持完整文件流时，一次请求可连续收到一个文件的多块数据，然后再请求下一个文件。

文件清单每项 `ClipFileDesc` 为 1040 字节，依次为 `size:u64, mtime:u32, is_dir:u32, name:char[1024]`。名称用 NUL 结尾的 UTF-8。当前 A 宣告完整路径，当前 C 宣告文件名，接收方提取和验证安全文件名。C 的清单上限为 256 项，当前 Windows 文件同步适用于普通文件。文件块上限为 64 KiB。C 的内存格式限额为 4 MiB。收到被控端文件清单后，C 可先在 Windows 注册延迟文件列表，等粘贴时才请求实际内容。A 接收 C 的文件时会开始暂存。配置 `--root` 时暂存位于该根内。 [控制端通道](../src/client/client_clip.cpp) · [控制端文件剪贴板](../src/client/client_clipboard_files.cpp) · [被控端文件剪贴板](../src/agent/agent_clip_files.cpp)

## 声音、麦克风与摄像头

| 结构 | 字节数 | 线上字段与取值 |
|---|---:|---|
| `AudioReq` | 28 | `op, buf_ms, want_rate, want_ch, want_bits, dev, gain` 均为 `i32`。操作 `0=停止`、`1=启动`、`2=状态`、`3=设备列表`。包时长接受 10–500 ms，`dev=0` 为默认设备，`gain` 为 10–800 的百分比。当前采集用设备格式并转为 16 位 PCM，三个 `want_*` 字段为兼容保留。 |
| `AudioFrameHead` | 24 | `seq, rate, ch, bits, bytes, flags` 均为 `i32`，后接有符号 16 位小端交织 PCM。标志 `1=静音`、`2=首包`。 |
| `CameraReq` | 24 | `op, index, width, height, fps, quality` 均为 `i32`。操作 `0=停止`、`1=启动`、`2=查询设备`。`index=0` 为默认索引，宽高为零时使用设备格式，帧率接受 1–60，JPEG 质量接受 10–100。 |
| `CameraFrameHead` | 24 | `seq, index, w, h, format, bytes` 均为 `i32`，`format=1` 表示 JPEG，随后是图像字节。 |

系统声音与麦克风共用负载结构、使用不同编号。媒体数据在启动采集后由 A 主动推送，与其他 TCP 消息交错。启动结果和设备错误由各自的状态消息报告。当前 C 在主 HELLO 检测到系统声音能力时可自动发送启动请求，麦克风和摄像头由用户操作开启。 [音频采集](../src/agent/audio_capture.cpp) · [摄像头采集](../src/agent/camera_capture.cpp) · [媒体响应](../src/client/client_packets.cpp)

## 兼容与边界

- 协议为明文 TCP，当前实现没有登录认证或加密。版本查询及 UDP 发现不能验证设备身份，部署范围应限于受信任、经授权的网络。
- 文本编码按命令确定。键盘直投、剪贴板纯文本和文件描述符名称使用 UTF-8。目录、构建说明以及许多诊断消息沿用 Windows ANSI 或构建执行字符集。在中文 Windows 环境通常是 GBK 兼容代码页。不要把自由格式的状态文本当作稳定的结构化返回码。
- 输入注入、屏幕抓取和 Windows 剪贴板需要可用的交互桌面，音视频采集还受设备、权限和系统策略影响。守护服务只负责管理被控端进程，媒体采集和输入注入由交互式被控端实例处理。
- 修改协议时同时检查双方派发器和固定结构大小。新增能力应独立协商，当前常量、编号、负载长度和回包行为以 [封包头](../src/common/packet_framing.h)、[主协议](../src/common/protocol.h) 和 [媒体扩展](../src/common/rc_phase4.h) 为准。

## C++ 内部接口

这些接口供解决方案内部模块调用。跨进程集成使用上文的二进制协议。

| 入口 | 调用约定 | 声明 |
|---|---|---|
| `PackPacket`、`PacketStream::Append`、`PacketStream::Next` | 发送侧构造包，接收侧追加每次读取的数据并循环取完整包。构造失败或当前取不到完整包时返回空指针。构造或取出的包由调用者用 `free` 释放。 | [封包和拆包](../src/common/packet_framing.h) |
| `ClientSocket`、`ClientConnection`、`SendCmdPacket` | 工作任务启动时记住控制端连接代次，异步发送传入该代次。收到 `false` 时结束当前发送任务或报告错误。 | [控制端核心](../src/client/client_core.h) |
| `HandleServerPacket`、`HandleCommand` | TCP 解包后分发完整包。控制端分发同时接收来源连接代次。 | [控制端分发](../src/client/client_packets.h)、[被控端会话](../src/agent/agent_session.h) |
| `StartFileDownload`、`GetDownloadStatus`、`CancelFileDownload`、`StartFileUpload` | 启动普通文件任务。下载通过句柄查询或取消，异步任务可传入预期连接代次。以任务状态和回包判断传输结果。 | [文件传输接口](../src/client/client_file_transfer.h) |
| `SendSessionCmd` | 被控端工作线程使用启动时捕获的套接字和 `sessionId` 回包。连接已变更时发送会被拒绝。 | [被控端会话接口](../src/agent/agent_session.h) |
| `ResolveFilePath` | 将收到的路径转为 Windows 宽字符绝对路径并应用当前目录限制。返回失败时调用方应结束该文件操作。 | [路径接口](../src/agent/agent_paths.h) |
| `HandleScreen`、`ResetScreenSession`、`HandleClipChannel`、`ClipInReset` | 会话层调用画面及剪贴板模块，并在更换会话时重置画面基准和剪贴板状态。 | [画面接口](../src/agent/agent_screen.h)、[剪贴板接口](../src/agent/agent_clip.h) |
