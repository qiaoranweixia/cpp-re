// ============================================================
//  client_locals.cpp — 跨模块共享状态 + 通用小工具 (由 client.cpp 拆出)
//  声明见 client_shared.h。仅本文件允许定义这些符号。
// ============================================================
#include "client_shared.h"
#include <atlimage.h>
#include <gdiplus.h>

HWND  g_hwnd = NULL;          /* 主窗口 */
HWND  g_view = NULL;          /* 远程画面子窗口 */
CRITICAL_SECTION g_send_lock;
CRITICAL_SECTION g_state_lock;
volatile LONG g_running = 1;
volatile LONG g_connected = 0;
volatile LONG g_need_full_render = 0;   /* 窗口尺寸刚变过: 下一帧起整屏重建, 直到收到全帧帧 */
volatile ULONGLONG g_last_hb = 0;
volatile LONG g_auto_reconnect = 1;
char  g_ip[64] = "192.168.0.103";   /* v12: 实测 .103 才是被控端设备(首次连上后由 client.ini 记忆) */
int   g_port = 9999;
char  g_cur_path[512] = "";   /* 空 = 首次连接时由被控端返回起始目录(有 --root 即沙箱根) */
std::atomic<int> g_fps{30};
int   g_encoder = RC_ENC_PNG;
volatile LONG g_manual_disconnect = 0; /* 用户主动断开：不自动重连 */
/* 版本握手: 防止"连到了旧版被控端，命令发出去却永远没有回包"的困惑 */
volatile ULONGLONG g_hello_tick = 0;   /* 发出 CMD_HELLO 的时刻(0 = 未发) */
volatile LONG g_server_hello = 0;      /* 是否已收到被控端 CMD_HELLO_RES */
volatile LONG g_hello_warned = 0;      /* 是否已提示过"被控端版本过旧" */
int g_server_proto = 0;                /* 被控端协议版本 */

/* 远程画面 */
CImage g_image;

/* ---- v3：增量帧 + 双缓冲渲染 + 实时状态 ---- */
HDC      g_cacheDC = NULL;             /* 与视图客户区等大的后台缓冲，绘制时一次性 SRCCOPY，杜绝闪烁 */
HBITMAP  g_cacheBmp = NULL;
HGDIOBJ  g_cacheOld = NULL;
int      g_cacheW = 0, g_cacheH = 0;
volatile LONG g_need_full = 1;         /* 下次请求整屏(建立/重建基准帧) */
volatile LONG g_frame_pending = 0;     /* 已发包、等待回帧(乒乓式请求，避免请求堆积) */
HANDLE   g_frame_evt = NULL;
volatile ULONGLONG g_last_req_tick = 0;
volatile LONG g_last_rtt = 0;
volatile LONG g_stat_frames = 0;
volatile LONG g_stat_bytes = 0;
volatile ULONGLONG g_stat_base = 0;
int      g_stat_fps_x10 = 0;
int      g_stat_kbps = 0;
int      g_quality = 70;               /* JPEG 质量 */

std::deque<std::string> g_logs;

LONG g_view_fit = 0;            /* 当前铺展模式 */
LONG g_view_zoom = 100;         /* 手动模式缩放百分比 (20~400) */
LONG g_fullscreen = 0;
HWND g_fs_saved[RC_FS_MAXWND];  /* 全屏时被隐藏的控件 */
int  g_fs_count = 0;
WINDOWPLACEMENT g_fs_wp = { 0 };
LONG g_panel_collapsed = 0;      /* v14: 收起右侧面板, 画面独占窗口 */

int g_cam_reqW = 640, g_cam_reqH = 360; /* 请求采集分辨率(0=原生) */
int g_cam_reqFps = 15, g_cam_reqQ = 70;

std::string g_rec_text;                   /* 最近一次录制文本 */
bool g_rec_expect = false;                /* 正在等待录制回传 */
int  g_locate_x = -1, g_locate_y = -1;
int  g_locate_sw = 0, g_locate_sh = 0;
bool g_locate_on = false;                 /* 是否显示定位十字 */

/* ---------------- 通用小工具 ---------------- */
std::string ExtTrim(const std::string& s)
{
	size_t a = 0, b = s.size();
	while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
	while (b > a && (s[b-1] == ' ' || s[b-1] == '\t' || s[b-1] == '\r' || s[b-1] == '\n')) b--;
	return s.substr(a, b - a);
}
std::string ExtLower(std::string s)
{
	for (size_t i = 0; i < s.size(); ++i)
		if (s[i] >= 'A' && s[i] <= 'Z') s[i] = (char)(s[i] - 'A' + 'a');
	return s;
}
/* 按空白切词(保留引号内的空格) */
std::vector<std::string> ExtSplit(const std::string& line)
{
	std::vector<std::string> out;
	std::string cur;
	bool inQ = false;
	for (size_t i = 0; i < line.size(); ++i)
	{
		char c = line[i];
		if (c == '"') { inQ = !inQ; continue; }
		if (!inQ && (c == ' ' || c == '\t')) { if (!cur.empty()) { out.push_back(cur); cur.clear(); } continue; }
		cur += c;
	}
	if (!cur.empty()) out.push_back(cur);
	return out;
}
std::wstring ExtA2W(const std::string& s)
{
	if (s.empty()) return std::wstring();
	int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), NULL, 0);
	if (n <= 0) return std::wstring();
	std::wstring w((size_t)n, L'\0');
	MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), &w[0], n);
	return w;
}
std::string ExtExeDir()
{
	char p[MAX_PATH] = { 0 };
	GetModuleFileNameA(NULL, p, MAX_PATH);
	char* s = strrchr(p, '\\');
	if (s != NULL) *s = '\0';
	return std::string(p);
}

/* ---------------- 补充工具 ---------------- */
bool ExtWriteFile(const std::string& path, const std::string& data)
{
	FILE* fp = NULL;
	if (fopen_s(&fp, path.c_str(), "wb") != 0 || fp == NULL)
		return false;
	fwrite(data.data(), 1, data.size(), fp);
	fclose(fp);
	return true;
}

/* ---- 文本编码转换 (本地GBK <-> 协议UTF-8) ---- */
std::string ExtGbk2Utf8(const std::string& g)
{
	if (g.empty()) return std::string();
	int wn = MultiByteToWideChar(CP_ACP, 0, g.c_str(), (int)g.size(), NULL, 0);
	if (wn <= 0) return g;
	std::wstring w((size_t)wn, L'\0');
	MultiByteToWideChar(CP_ACP, 0, g.c_str(), (int)g.size(), &w[0], wn);
	int un = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), wn, NULL, 0, NULL, NULL);
	if (un <= 0) return g;
	std::string u((size_t)un, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.c_str(), wn, &u[0], un, NULL, NULL);
	return u;
}
std::string ExtUtf8ToGbk(const std::string& u)
{
	if (u.empty()) return std::string();
	/* 先按严格 UTF-8 解; 失败说明调用方给的是本机 ANSI(被控端旧版/纯 ASCII 状态串), 原样返回 */
	int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, u.c_str(), (int)u.size(), NULL, 0);
	if (wn <= 0) return u;
	std::wstring w((size_t)wn, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, u.c_str(), (int)u.size(), &w[0], wn);
	int an = WideCharToMultiByte(CP_ACP, 0, w.c_str(), wn, NULL, 0, NULL, NULL);
	if (an <= 0) return u;
	std::string a((size_t)an, '\0');
	WideCharToMultiByte(CP_ACP, 0, w.c_str(), wn, &a[0], an, NULL, NULL);
	return a;
}

const int kIdsFiles[] = {
	IDC_EDIT_PATH, IDC_LBL_PATH, IDC_BTN_REFRESH, IDC_BTN_UP, IDC_BTN_DOWNLOAD, IDC_BTN_UPLOAD,
	IDC_BTN_MKDIR, IDC_BTN_RENAME, IDC_BTN_DELETE, IDC_EDIT_NAME, IDC_LBL_NAME, IDC_LIST_FILES, IDC_EDIT_LOG };
const int kIdsCmd[] = { IDC_CMD_OUT, IDC_CMD_IN, IDC_BTN_RUN, IDC_BTN_CLEAR, IDC_BTN_HELP, IDC_CMD_TIP };
const int kIdsRec[] = {
	IDC_REC_LBL, IDC_EDIT_RECSEC, IDC_CHK_MOUSE, IDC_CHK_KEY, IDC_BTN_RECSTART, IDC_BTN_RECSTOP,
	IDC_BTN_RECPLAY, IDC_BTN_RECSAVE, IDC_BTN_RECCLEAR, IDC_REC_STATUS, IDC_EDIT_RECOUT, IDC_REC_TIP,
	IDC_REC_LBL2, IDC_COMBO_RECSRC, IDC_REC_LBL3, IDC_COMBO_RECDST };
const int kIdsAud[] = { IDC_BTN_AUDSYS, IDC_SLD_AUDSYS, IDC_BTN_AUDMIC, IDC_SLD_AUDMIC, IDC_AUD_STATUS };
const int kIdsTool[] = {
	IDC_BTN_SNAPSAVE, IDC_BTN_TOOLLOCATE, IDC_BTN_TOOLSYSINFO, IDC_BTN_TOOLCLIPGET, IDC_BTN_CLIPSET,
	IDC_BTN_CLIPCLR, IDC_CLIP_LBL, IDC_EDIT_CLIPTXT, IDC_TOOL_OUT, IDC_TOOL_TIP,
	IDC_BTN_GENAPK, IDC_CHK_CLIPSYNC,
	IDC_BTN_FITFILL, IDC_BTN_FITADAPT, IDC_BTN_FULLSCREEN, IDC_BTN_ZOOMIN, IDC_BTN_ZOOMOUT,
	IDC_BTN_ZOOM100, IDC_LBL_VIEWMODE };

