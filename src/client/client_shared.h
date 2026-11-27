#pragma once
/*
 * 控制端跨模块共享声明。
 * 拆分 client.cpp 时把「被两个以上模块用到」的东西放这里：全局状态、类型、函数原型。
 * 只被单个模块用到的静态 helper 不要往这里加。
 */
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include "client_core.h"
#include <ws2tcpip.h>
#include <shellapi.h>          /* HDROP / DragQueryFile (文件拖放) */
#include <mmsystem.h>
#include <atlimage.h>          /* CImage: 远程画面基准图 (g_image) */
#include <string>
#include <vector>
#include <deque>
#include <cstdarg>
#include <atomic>
#include "..\\common\\protocol.h"

/* ================= 进程共享状态 (定义在 client.cpp) ================= */
extern HWND   g_hwnd;                    /* 主窗口 */
extern HWND   g_view;                    /* 远程画面子窗口 */
extern CRITICAL_SECTION g_send_lock;
extern CRITICAL_SECTION g_state_lock;
extern volatile LONG g_running;
extern volatile LONG g_connected;
extern volatile LONG g_need_full_render;   /* 窗口尺寸刚变过: 下一帧起整屏重建 */
extern volatile LONG g_auto_reconnect;
extern char   g_ip[64];
extern int    g_port;
extern std::deque<std::string> g_logs;
extern char   g_cur_path[512];       /* 被控端当前目录(文件页/命令台共用) */
extern std::atomic<int> g_fps;
extern int    g_encoder;
extern volatile LONG g_manual_disconnect;
extern volatile ULONGLONG g_hello_tick;
extern volatile LONG g_server_hello;
extern volatile LONG g_hello_warned;
extern int    g_server_proto;

/* ---------------- 远程画面 / 视图状态 (定义在 client_locals.cpp) ---------------- */
extern CImage g_image;
extern HDC      g_cacheDC;
extern HBITMAP  g_cacheBmp;
extern HGDIOBJ  g_cacheOld;
extern int      g_cacheW, g_cacheH;
extern volatile LONG g_need_full;
extern volatile LONG g_frame_pending;
extern HANDLE   g_frame_evt;
extern volatile ULONGLONG g_last_req_tick;
extern volatile LONG g_last_rtt;
extern volatile LONG g_stat_frames;
extern volatile LONG g_stat_bytes;
extern volatile ULONGLONG g_stat_base;
extern int      g_stat_fps_x10;
extern int      g_stat_kbps;
extern int      g_quality;
extern LONG     g_view_fit;          /* 铺展模式: 0=适应 1=铺满 2=手动缩放 */
extern LONG     g_view_zoom;         /* 手动缩放百分比 20~400 */
extern LONG     g_fullscreen;
extern WINDOWPLACEMENT g_fs_wp;
#define RC_FS_MAXWND 200
extern HWND     g_fs_saved[RC_FS_MAXWND];
extern int      g_fs_count;

/* ---------------- 录制 / 定位 (定义在 client_locals.cpp) ---------------- */
extern int  g_locate_x, g_locate_y;
extern int  g_locate_sw, g_locate_sh;
extern bool g_locate_on;

/* ---------------- kIds*: 分页控件 ID 表 (定义在 client_locals.cpp) ---------------- */
extern const int kIdsFiles[13];
extern const int kIdsCmd[6];
extern const int kIdsRec[16];
extern const int kIdsAud[5];
extern const int kIdsTool[19];

/* ---------------- 窗口消息 / 窗口类名 ---------------- */
#define WM_APP_LOG      (WM_APP + 1)
#define WM_APP_STATUS   (WM_APP + 2)
#define WM_APP_FILLLIST (WM_APP + 3)
#define WM_APP_SCREEN   (WM_APP + 4)
#define WM_APP_CONSOLE  (WM_APP + 5)
#define WM_APP_CLIP_APPLY (WM_APP + 10)
#define WM_APP_SETPAGE  (WM_APP + 9)   /* wParam=页号: 供外部/测试切换页 */

#define VIEW_CLASS  "RCViewClass"
#define MAIN_CLASS  "RCMainClass"

/* ================= 文件页 / 传输 (client_files.cpp) ================= */
struct FileEntry { char kind; std::string name; unsigned long long size; std::string time; };

std::string JoinPath(const std::string& dir, const std::string& name);
void GetPathEdit(std::string& out);
void GetNameEdit(std::string& out);
struct FileSelection
{
	FileEntry entry;
	std::string directory;
	ULONGLONG connection = 0;
};
bool GetSelectedFile(FileSelection& selection);
void FillFileList();
std::string FileBrowseDirectory();
void DoDownload(const FileSelection& selected);
void StartUpload();
bool SendFileOp(int op, const std::string& p1, const std::string& p2, ULONGLONG connection = 0);
void UploadLocalList(const std::wstring* paths, int cnt);
void OnFilesDropped(HDROP hd);
bool FilesOnPacket(Packet* p, ULONGLONG connection);          /* 文件页/传输相关回包 */
bool ExtReqListPath(const std::string& path, ULONGLONG connection = 0);
void ExtStartDownload(const std::string& remote, const std::string& localIn);
bool ExtStartUpload(const std::string& local, const std::string& remoteIn);
void FilesInitListDrag(HWND hwnd);      /* 文件列表拖出(拖拽下载)接管 */

/* ================= 基础设施 (定义在 client.cpp) ================= */
/* ---------------- 主窗口控件 ID（模块里要读写主窗口控件） ---------------- */
#define IDC_EDIT_IP        1001
#define IDC_EDIT_PORT      1002
#define IDC_BTN_CONNECT    1003
#define IDC_BTN_DISCONNECT 1004
#define IDC_EDIT_PATH      1005
#define IDC_BTN_REFRESH    1006
#define IDC_LIST_FILES     1007
#define IDC_BTN_UP         1008
#define IDC_BTN_DOWNLOAD   1009
#define IDC_BTN_UPLOAD     1010
#define IDC_BTN_MKDIR      1011
#define IDC_BTN_DELETE     1012
#define IDC_BTN_RENAME     1013
#define IDC_COMBO_FPS      1014
#define IDC_EDIT_LOG       1015
#define IDC_STATIC_STATUS  1016
#define IDC_COMBO_ENC      1017
#define IDC_EDIT_NAME      1018
#define IDC_COMBO_Q        1019
#define IDC_BTN_PANEL      1089   /* v14: 收起/展开右侧面板 */

void ConPush(const std::string& s);           /* 控制台缓冲区追加一行 */
void ConPrint(const char* fmt, ...);          /* 控制台/日志双写 */
void ConClear();
void ExtRunCommand(const std::string& line);  /* 命令行解释器 (client_console.cpp) */
void ExtConsoleRefresh(HWND hwnd);
LRESULT CALLBACK ExtCmdInProc(HWND, UINT, WPARAM, LPARAM);
void ExtConsoleHook(HWND hwnd);               /* 命令输入框接管 (client_console.cpp) */
void ApplyScreenCtrl(bool forceFull, ULONGLONG connection = 0);
std::string ExtSaveShot(const std::string& pathIn);
void ExtGenerateAndroidApk(HWND hwnd);
void ExtSetFullScreen(HWND hwnd, bool on);    /* 全屏切换 (client_view.cpp 的 F11/Esc 用) */
void ExtSetFitMode(HWND hwnd, LONG mode, int zoomDelta);
void ViewNotifyResize();
void ExtAudioUpdateUI(HWND hwnd);
LRESULT CALLBACK ViewProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
void ViewInstallKbHook();                     /* 安装低级键盘钩子: 画面有焦点时接管 Win/Alt+Tab 等 */
void ViewReleaseKeys();                       /* 断线时清掉"按下未抬起"的记账 */
void HandleScreenPacket(Packet* p, ULONGLONG connection);
void CacheFree();

/* ================= 主窗口 / 扩展面板 UI (client_ui.cpp) ================= */
/* 扩展页: 0=文件 1=命令行 2=键鼠录制 3=工具 */
enum { EXT_PAGE_FILES = 0, EXT_PAGE_CMD = 1, EXT_PAGE_REC = 2, EXT_PAGE_TOOL = 3 };

HWND Mk(HWND parent, const char* cls, const char* text, DWORD style,
        int x, int y, int w, int h, int id);
void ExtCreateControls(HWND hwnd);
void ExtSetPage(HWND hwnd, int page);
void ExtLayout(HWND hwnd);
void Layout(HWND hwnd);                       /* 主窗口控件排版 */
void UpdateStatusBar(HWND hwnd);
bool ExtOnCommand(HWND hwnd, int id, int code);
bool ExtOnNotify(HWND hwnd, LPARAM lParam);
void ExtOnConnected(void);
void SaveSettings();
void LoadSettings();
DWORD WINAPI RecvThread(LPVOID);
DWORD WINAPI HeartbeatThread(LPVOID);
DWORD WINAPI ScreenThread(LPVOID);
std::string ExtTextAfterHead(const char* body, int len, int headSize);
bool ExtOnInputLog(const char* body, int len);
bool SetConnected(bool on, ULONGLONG expectedConnection = 0);
void DoConnect();
void DisconnectClient();
SOCKET ConnectTo(const char* ip, int port, ULONGLONG expectedIntent = 0);
std::string ExtExeDir();
std::string ExtTrim(const std::string& s);
std::string ExtLower(std::string s);
std::vector<std::string> ExtSplit(const std::string& line);
std::wstring ExtA2W(const std::string& s);
void RequestServerHello();
extern volatile ULONGLONG g_last_hb;
extern LONG g_panel_collapsed;      /* v14: 右侧面板收起 */

/* ================= 音频回传播放 (client_audio.cpp) ================= */
#define RC_AUD_BUFS 12

struct SndOut
{
	const char*       name;      /* "audio" / "mic" */
	const char*       label;     /* 中文名 */
	int               cmd;       /* 请求命令 */
	int               cmdRes;    /* 状态回包命令 */
	HWAVEOUT          w;
	WAVEHDR           hdr[RC_AUD_BUFS];
	std::vector<char> buf[RC_AUD_BUFS];
	int               rate, ch;
	volatile LONG     on;
	int               vol;       /* 本地播放音量 0-100 */
	int               gain;      /* 被控端采集增益 10-800(%) */
	int               dev;       /* 被控端设备序号 0=默认 */
	int               bufms;     /* 每包时长 ms */
	volatile LONG     frames, lost, bytes;
	CRITICAL_SECTION  lock;
	bool              lockInit;
	char              fmt[48];
};

SndOut* SndSys();
SndOut* SndMic();
extern SndOut g_sndSys;                  /* 系统声音播放器 (定义在 client_audio.cpp) */
extern SndOut g_sndMic;                  /* 麦克风播放器   (定义在 client_audio.cpp) */
void SndInit(SndOut* P, const char* name, const char* label, int cmd, int cmdRes);
void SndInitAll();                    /* 启动时统一初始化两个播放器(UI 按钮/自动开声音要先有 cmd) */
void SndStart(SndOut* P, int bufms);
void SndPlay(SndOut* P, const char* pcm, int bytes, int rate, int ch);
void SndStop(SndOut* P);
void SndStat(SndOut* P);
void SndList(SndOut* P);
void SndSetVolume(SndOut* P, int v);
void SndSetDev(SndOut* P, int dev);
void SndSetGain(SndOut* P, int g);
bool ExtIsLoopbackTarget();

/* ================= 摄像头小窗口 (client_camera.cpp) ================= */
extern int g_cam_reqW, g_cam_reqH;
extern int g_cam_reqFps, g_cam_reqQ;
void ExtCamStop(bool notify);
void ExtCamToggle(HWND owner);
void ExtCamPrintStatus();
void ExtCamReceive(const Packet* packet, ULONGLONG connection);
void ExtCamConnectionChanged();
void ExtAllowDropMessages(HWND h);

/* ================= 键鼠录制 / 回放 (client_replay.cpp) ================= */
extern std::string g_rec_text;           /* 最近一次录制文本 */
extern bool        g_rec_expect;         /* 正在等待录制回传 */

int  ExtVkFromName(const std::string& raw);
void ExtSendKey(int vk, bool up, ULONGLONG connection = 0);
int  ExtSendTextAscii(const std::string& text, bool& hasNonAscii);
void ExtRecAppend(const std::string& block, bool last);
void ExtRecSaveToFile(const std::string& pathIn);
DWORD WINAPI ExtReplayThread(LPVOID param);
void ExtStartRecord(int seconds, int flags);
void ExtStopRecord();
void ExtReplayStart();
void ExtLocalRecMouse(int action, int x, int y, int delta);  /* 控制端录制: 鼠标(被控端坐标) */
void ExtLocalRecKey(int vk, bool down);                      /* 控制端录制: 键盘 */
void ExtLocalRecTick();                                      /* 录制到时自动停(WM_TIMER) */
void ExtRecSetSource(int src);            /* 录制端: 0=控制端(本机操作) 1=被控端(远端采样) */
void ExtRecSetPlayTarget(int dst);        /* 回放端: 0=被控端(远端执行) 1=控制端(本机执行) */
extern volatile LONG g_input_block;       /* 控制端本机回放期间: 屏蔽向被控端转发/录制 */

/* ================= 地址簿 / 设备发现 (client_device.cpp) ================= */
struct DeviceInfo
{
	std::string ip;
	int port;
	std::string name;         /* 备注名 / 被控端主机名 */
	unsigned long long last;  /* 最后成功连接(Unix 秒) */
	int online;               /* -1 未知 0 离线 1 在线 */
	int rtt;                  /* 探测延迟 ms */
	DeviceInfo() : port(9999), last(0), online(-1), rtt(-1) {}
};

extern std::vector<DeviceInfo> g_devs;
extern CRITICAL_SECTION g_dev_lock;
extern volatile LONG g_dev_lock_ready;
extern volatile LONG g_dev_headless;     /* --dev 无头模式 */

void DevEnsureLock();
void DevOut(const char* fmt, ...);
int  DevFindIndex(const std::string& ip, int port);
void DevAddOrUpdate(const std::string& ip, int port, const std::string& name);
void DevTouch(const std::string& ip, int port);
int  DevProbe(const std::string& ip, int port, int timeout_ms);
bool DevResolveTarget(const std::vector<std::string>& a, size_t idx, std::string& ip, int& port);
void DevPrintList(bool probe);
std::vector<std::string> DevLocalPrefixes();
int  DevUdpDiscover(int wait_ms);
int  DevTcpSweep(const std::string& prefix, int port, int timeout_ms);
void DevConnectTo(const std::string& ip, int port);
void DevHelp();
void DevCommand(std::vector<std::string>& a);
int  DevHeadlessMain(const std::string& argsIn);

/* ================= 剪贴板虚拟通道 (client_clip.cpp) ================= */
bool SendClipboard(int op, const std::string& text);
void CClipConnectionChanged(bool connected);
void CClipSetEnabled(bool enabled);
void CClipPollLocal(bool changed);
void CClipApplyPending();
void CClipRenderFiles();
void CClipLostOwnership();
bool CClipFileActive();
void CClipHandleChannel(Packet* packet);

/* ================= 通用小工具 (定义在 client_locals.cpp) ================= */
std::string ExtGbk2Utf8(const std::string& g);
std::string ExtUtf8ToGbk(const std::string& u);
bool ExtWriteFile(const std::string& path, const std::string& data);

/* ---------------- 扩展页/录制/工具/剪贴板控件 ID ---------------- */
#define IDC_TAB           1020
#define IDC_CMD_OUT       1021
#define IDC_CMD_IN        1022
#define IDC_BTN_AUDSYS    1070
#define IDC_SLD_AUDSYS    1071
#define IDC_BTN_AUDMIC    1072
#define IDC_SLD_AUDMIC    1073
#define IDC_AUD_STATUS    1074
#define IDC_BTN_RUN       1023
#define IDC_BTN_CLEAR     1024
#define IDC_BTN_HELP      1025
#define IDC_BTN_SNAP      1026
#define IDC_BTN_LOCATE    1027
#define IDC_BTN_CLIPGET   1028
#define IDC_BTN_CLIPSET   1029
#define IDC_BTN_SYSINFO   1030
#define IDC_BTN_CAM       1080   /* v7: 摄像头独立小窗口开关 */
#define IDC_EDIT_RECSEC   1031
#define IDC_BTN_RECSTART  1032
#define IDC_BTN_RECSTOP   1033
#define IDC_EDIT_RECOUT   1034
#define IDC_BTN_RECSAVE   1035
#define IDC_BTN_RECPLAY   1036
#define IDC_CHK_MOUSE     1037
#define IDC_CHK_CLIPSYNC  1081   /* v9: 剪贴板自动同步开关 */
#define IDC_BTN_FITFILL    1082   /* 铺满窗口(拉伸, 不留黑边) */
#define IDC_BTN_FITADAPT   1083   /* 适应窗口(等比, 保留黑边) */
#define IDC_BTN_FULLSCREEN 1084   /* 全屏切换 (F11) */
#define IDC_BTN_ZOOMIN     1085   /* 画面放大 +10% */
#define IDC_BTN_ZOOMOUT    1086   /* 画面缩小 -10% */
#define IDC_BTN_ZOOM100    1087   /* 1:1 原始尺寸 */
#define IDC_LBL_VIEWMODE   1088   /* 当前铺展模式文本 */
#define IDC_CHK_KEY       1038
#define IDC_EDIT_CLIPTXT  1039
#define IDC_BTN_CLIPCLR   1040
#define IDC_TOOL_OUT      1041
#define IDC_BTN_SNAPSAVE  1042
#define IDC_LBL_PATH      1043
#define IDC_LBL_NAME      1044
#define IDC_CMD_TIP       1045
#define IDC_REC_TIP       1046
#define IDC_TOOL_TIP      1047
#define IDC_REC_STATUS    1048
#define IDC_BTN_RECCLEAR  1049
#define IDC_PAGEBTN0      1060
#define IDC_PAGEBTN1      1061
#define IDC_PAGEBTN2      1062
#define IDC_PAGEBTN3      1063
#define IDC_BTN_TOOLLOCATE   1050
#define IDC_BTN_TOOLSYSINFO  1051
#define IDC_BTN_TOOLCLIPGET  1052
#define IDC_REC_LBL          1053
#define IDC_CLIP_LBL         1054
#define IDC_BTN_GENAPK       1055   /* 生成安卓被控端 APK */
#define IDC_COMBO_RECSRC  1091   /* 录制端: 控制端/被控端 */
#define IDC_COMBO_RECDST  1092   /* 回放端: 被控端/控制端 */
#define IDC_REC_LBL2      1093   /* "录制:" 标签 */
#define IDC_REC_LBL3      1094   /* "回放:" 标签 */
