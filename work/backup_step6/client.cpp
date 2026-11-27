// ============================================================
//  RemoteControl 控制端 (Client)  v2.0
//  新特性: 文件浏览/上传/下载/删除/重命名/新建目录
//          心跳保活 + 断线自动重连 / 画质帧率调节 / 参数化连接
// ============================================================
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <atlimage.h>
#include <commdlg.h>
#include <string>
#include <vector>
#include <deque>
#include <cstdarg>
#include "..\\common\\protocol.h"
#include "android_apk_data.h"   /* 内嵌安卓被控端 APK(一键生成用, 由 temp\android\embed_apk.py 生成) */
#include "client_shared.h"   /* 拆分后的跨模块声明 */
#include <mmsystem.h>
#include <gdiplus.h>
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")

#pragma comment(lib,"ws2_32.lib")
#pragma comment(lib,"comdlg32.lib")
#include <shellapi.h>
#include <windowsx.h>
#include <imm.h>
#include <commctrl.h>
#pragma comment(lib,"imm32.lib")
#pragma comment(lib,"comctl32.lib")
#pragma comment(lib,"shell32.lib")

/* 前置声明: 下面鼠标/拖放增强块要用到(定义在文件后部) */
void ConPrint(const char* fmt, ...);
std::string ExtGbk2Utf8(const std::string& g);
std::string ExtUtf8ToGbk(const std::string& u);



/* ---------------- 全局状态 ---------------- */
/* 进程共享状态 / 画面视图状态 / 录制定位状态 / kIds* 控件数组 / 通用小工具
   已移到 client_locals.cpp, 声明见 client_shared.h */





void LogLine(const char* fmt, ...);
void PostStatus(const char* text);
void SetConnected(bool on);
bool SendCmdPacket(int cmd, const char* body, int len);
bool SendClipboard(int op, const std::string& text);   /* 扩展区实现(自动 GBK->UTF-8) */
LRESULT CALLBACK ExtCmdInProc(HWND, UINT, WPARAM, LPARAM);

/* ---------------- 日志/状态 (线程安全) ---------------- */
void LogLine(const char* fmt, ...)
{
	char msg[1200];
	va_list ap;
	va_start(ap, fmt);
	_vsnprintf_s(msg, sizeof(msg) - 1, _TRUNCATE, fmt, ap);
	va_end(ap);

	SYSTEMTIME st;
	GetLocalTime(&st);
	char line[1300];
	_snprintf_s(line, _TRUNCATE, "[%02d:%02d:%02d] %s", st.wHour, st.wMinute, st.wSecond, msg);

	EnterCriticalSection(&g_state_lock);
	g_logs.push_back(line);
	if (g_logs.size() > 500)
		g_logs.pop_front();
	LeaveCriticalSection(&g_state_lock);

	if (g_hwnd != NULL)
		PostMessageA(g_hwnd, WM_APP_LOG, 0, 0);
	OutputDebugStringA(line);
}

void PostStatus(const char* text)
{
	if (g_hwnd == NULL)
		return;
	std::string* p = new std::string(text);
	PostMessageA(g_hwnd, WM_APP_STATUS, 0, (LPARAM)p);
}

/* ---------------- 网络发送 ---------------- */
bool SendAll(SOCKET s, const char* data, int len)
{
	int sent = 0;
	while (sent < len)
	{
		int n = send(s, data + sent, len - sent, 0);
		if (n <= 0)
			return false;
		sent += n;
	}
	return true;
}

bool SendCmdPacket(int cmd, const char* body, int len)
{
	if (g_sock == INVALID_SOCKET)
		return false;
	Packet* p = PackPacket(cmd, body, len);
	EnterCriticalSection(&g_send_lock);
	bool ok = SendAll(g_sock, (char*)&p->header.magic, GetPacketLen(p));
	LeaveCriticalSection(&g_send_lock);
	free(p);
	return ok;
}

bool SendText(int cmd, const std::string& text)
{
	return SendCmdPacket(cmd, text.data(), (int)text.size());
}

/* ---------------- 连接管理 ---------------- */
void SetConnected(bool on)
{
	InterlockedExchange(&g_connected, on ? 1 : 0);
	if (on)
	{
		InterlockedExchange(&g_need_full, 1);   /* 新连接：先要一帧整屏建立基准 */
		InterlockedExchange(&g_frame_pending, 0);
		g_stat_frames = 0;
		g_stat_bytes = 0;
		g_stat_base = GetTickCount64();
	}
	if (g_hwnd != NULL)
		PostMessageA(g_hwnd, WM_APP_STATUS, 0, NULL);
}

/* v12: 记住上次成功连接的地址(同目录 client.ini) -> 下次打开自动填 */
static char g_ini_path[MAX_PATH] = { 0 };
static void IniPath()
{
	if (g_ini_path[0]) return;
	GetModuleFileNameA(NULL, g_ini_path, MAX_PATH);
	char* p = strrchr(g_ini_path, '\\');
	if (p) *(p + 1) = 0;
	strncat_s(g_ini_path, "client.ini", _TRUNCATE);
}
static void LoadSettings()
{
	IniPath();
	char buf[128] = { 0 };
	GetPrivateProfileStringA("conn", "ip", g_ip, buf, sizeof(buf) - 1, g_ini_path);
	if (buf[0]) strncpy_s(g_ip, buf, _TRUNCATE);
	int port = GetPrivateProfileIntA("conn", "port", g_port, g_ini_path);
	if (port > 0 && port < 65536) g_port = port;
}
void SaveSettings()
{
	IniPath();
	WritePrivateProfileStringA("conn", "ip", g_ip, g_ini_path);
	char pb[16] = { 0 };
	sprintf_s(pb, "%d", g_port);
	WritePrivateProfileStringA("conn", "port", pb, g_ini_path);
}

SOCKET ConnectTo(const char* ip, int port)
{
	SOCKADDR_IN addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((u_short)port);
	addr.sin_addr.S_un.S_addr = inet_addr(ip);
	if (addr.sin_addr.S_un.S_addr == INADDR_NONE)
		return INVALID_SOCKET;

	SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
	if (s == INVALID_SOCKET)
		return INVALID_SOCKET;

	/* v11-fix: 原来的写法是阻塞 connect —— 连不可达地址时要等 Windows 的
	   SYN 重试(约 21 秒)才返回，期间 UI 线程被卡住 = 用户看到的"一连接就卡死"。
	   改成: 非阻塞 connect + select 等待 3 秒 + 期间抽空处理窗口消息(界面不冻结)。 */
	u_long nb = 1;
	ioctlsocket(s, FIONBIO, &nb);
	int rc = connect(s, (SOCKADDR*)&addr, sizeof(addr));
	if (rc == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK)
	{
		closesocket(s);
		return INVALID_SOCKET;
	}
	if (rc == SOCKET_ERROR)
	{
		const ULONGLONG t0 = GetTickCount64();
		bool ok = false;
		while (GetTickCount64() - t0 < 3000)
		{
			fd_set wf, ef;
			FD_ZERO(&wf); FD_ZERO(&ef);
			FD_SET(s, &wf); FD_SET(s, &ef);
			timeval tv;
			tv.tv_sec = 0; tv.tv_usec = 50 * 1000;
			int n = select(0, NULL, &wf, &ef, &tv);
			if (n > 0)
			{
				int err = 0, elen = sizeof(err);
				getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&err, &elen);
				ok = (err == 0);
				break;
			}
			MSG msg;
			while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))
			{
				if (msg.message == WM_QUIT) break;
				TranslateMessage(&msg);
				DispatchMessage(&msg);
			}
		}
		if (!ok)
		{
			closesocket(s);
			WSASetLastError(WSAETIMEDOUT);
			return INVALID_SOCKET;
		}
	}
	nb = 0;
	ioctlsocket(s, FIONBIO, &nb);      /* 恢复阻塞模式(收发超时按下面设置) */

	int timeout = 3000;
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char*)&timeout, sizeof(timeout));

	/* 连接成功后：1 秒接收超时用于周期性检查状态 */
	int rcvto = 1000;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char*)&rcvto, sizeof(rcvto));
	BOOL ka = TRUE;
	setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, (char*)&ka, sizeof(ka));
	/* 关闭 Nagle: 键鼠小包立即发出，不再等 40ms 合并 —— 手感"跟手"的关键之一 */
	{
		int nodelay = 1;
		setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char*)&nodelay, sizeof(nodelay));
	}
	return s;
}





LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_CREATE:
	{
		g_hwnd = hwnd;
		HINSTANCE hInst = GetModuleHandleA(NULL);

		Mk(hwnd, "STATIC", "IP:", 0, 10, 12, 22, 18, -1);
		Mk(hwnd, "EDIT", g_ip, WS_BORDER | ES_AUTOHSCROLL, 34, 8, 130, 22, IDC_EDIT_IP);
		Mk(hwnd, "STATIC", "端口:", 0, 172, 12, 40, 18, -1);
		Mk(hwnd, "EDIT", "9999", WS_BORDER | ES_NUMBER, 214, 8, 60, 22, IDC_EDIT_PORT);
		Mk(hwnd, "BUTTON", "连接", BS_PUSHBUTTON, 282, 8, 66, 24, IDC_BTN_CONNECT);
		Mk(hwnd, "BUTTON", "断开", BS_PUSHBUTTON, 354, 8, 66, 24, IDC_BTN_DISCONNECT);
		Mk(hwnd, "STATIC", "帧率:", 0, 428, 12, 38, 18, -1);
		HWND cf = Mk(hwnd, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 468, 8, 62, 200, IDC_COMBO_FPS);
		Mk(hwnd, "STATIC", "编码:", 0, 538, 12, 38, 18, -1);
		HWND ce = Mk(hwnd, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 578, 8, 76, 200, IDC_COMBO_ENC);
		Mk(hwnd, "STATIC", "画质:", 0, 662, 12, 38, 18, -1);
		HWND cq = Mk(hwnd, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 702, 8, 70, 200, IDC_COMBO_Q);
		/* 状态栏：整宽一条放在窗口最底部，任何窗口尺寸都看得见（Layout 会重排） */
		Mk(hwnd, "STATIC", "未连接 —— 填写被控端 IP/端口后点“连接”", 0, 8, 0, 400, 18, IDC_STATIC_STATUS);

		const char* fpsItems[] = { "2", "5", "10", "15", "20", "30" };
		for (int i = 0; i < 6; ++i)
			SendMessageA(cf, CB_ADDSTRING, 0, (LPARAM)fpsItems[i]);
		SendMessageA(cf, CB_SETCURSEL, 2, 0);
		SendMessageA(ce, CB_ADDSTRING, 0, (LPARAM)"PNG");
		SendMessageA(ce, CB_ADDSTRING, 0, (LPARAM)"JPEG");
		SendMessageA(ce, CB_SETCURSEL, 1, 0);      /* 默认 JPEG：明显更省带宽、更流畅 */
		g_encoder = RC_ENC_JPEG;
		const char* qItems[] = { "30", "50", "70", "90" };
		for (int i = 0; i < 4; ++i)
			SendMessageA(cq, CB_ADDSTRING, 0, (LPARAM)qItems[i]);
		SendMessageA(cq, CB_SETCURSEL, 2, 0);      /* 默认 70 */
		g_quality = 70;

		/* 面板 */
		Mk(hwnd, "STATIC", "路径:", 0, 0, 46, 44, 18, IDC_LBL_PATH);
		Mk(hwnd, "EDIT", g_cur_path, WS_BORDER | ES_AUTOHSCROLL, 0, 44, 100, 22, IDC_EDIT_PATH);
		Mk(hwnd, "BUTTON", "刷新", BS_PUSHBUTTON, 0, 72, 70, 24, IDC_BTN_REFRESH);
		Mk(hwnd, "BUTTON", "上一级", BS_PUSHBUTTON, 0, 72, 70, 24, IDC_BTN_UP);
		Mk(hwnd, "BUTTON", "下载", BS_PUSHBUTTON, 0, 72, 70, 24, IDC_BTN_DOWNLOAD);
		Mk(hwnd, "BUTTON", "上传", BS_PUSHBUTTON, 0, 72, 70, 24, IDC_BTN_UPLOAD);
		Mk(hwnd, "BUTTON", "新建目录", BS_PUSHBUTTON, 0, 102, 70, 24, IDC_BTN_MKDIR);
		Mk(hwnd, "BUTTON", "重命名", BS_PUSHBUTTON, 0, 102, 70, 24, IDC_BTN_RENAME);
		Mk(hwnd, "BUTTON", "删除", BS_PUSHBUTTON, 0, 102, 70, 24, IDC_BTN_DELETE);
		Mk(hwnd, "STATIC", "名称:", 0, 0, 138, 44, 18, IDC_LBL_NAME);
		Mk(hwnd, "EDIT", "", WS_BORDER | ES_AUTOHSCROLL, 0, 134, 100, 22, IDC_EDIT_NAME);
		Mk(hwnd, "LISTBOX", "", WS_BORDER | WS_VSCROLL | LBS_NOTIFY | WS_TABSTOP, 0, 162, 100, 100, IDC_LIST_FILES);
		Mk(hwnd, "EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
			0, 300, 100, 100, IDC_EDIT_LOG);

		g_view = CreateWindowExA(0, VIEW_CLASS, "", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
			8, 44, 100, 100, hwnd, NULL, hInst, NULL);
	DragAcceptFiles(g_view, TRUE);
	DragAcceptFiles(hwnd, TRUE);   /* 整个窗口也接受拖放(含工具条/边框) */
	/* 控制端若以管理员运行: UIPI 会拦掉资源管理器(中完整性)发来的拖放消息, 必须显式放行 */
	ExtAllowDropMessages(g_view);
	ExtAllowDropMessages(hwnd);
	ImmAssociateContext(hwnd, NULL);
	ImmAssociateContext(g_view, NULL);   /* 画面窗口禁用输入法, 避免本地输入法抢占远程输入 */   /* 画面窗口接受文件拖放(拖进来即上传) */
		SetFocus(g_view);

		g_frame_evt = CreateEventA(NULL, FALSE, FALSE, NULL);   /* 乒乓式请求用的“已回帧”事件 */
		g_stat_base = GetTickCount64();
		SetTimer(hwnd, 1, 500, NULL);                          /* 状态栏每 0.5s 刷新 */
		SetTimer(hwnd, 2, 300, NULL);                          /* v9: 剪贴板同步轮询 */

		Layout(hwnd);
		ExtCreateControls(hwnd);
		UpdateStatusBar(hwnd);
		LogLine("控制端就绪：填写被控端 IP/端口后点“连接”");
	}
	return 0;

	case WM_SIZE:
		Layout(hwnd);
		ExtLayout(hwnd);
		return 0;

	case WM_GETMINMAXINFO:
	{
		MINMAXINFO* mmi = (MINMAXINFO*)lParam;
		mmi->ptMinTrackSize.x = 900;
		mmi->ptMinTrackSize.y = 620;
	}
	return 0;

	case WM_APP_LOG:
	{
		HWND ed = GetDlgItem(hwnd, IDC_EDIT_LOG);
		if (ed != NULL)
		{
			std::string all;
			EnterCriticalSection(&g_state_lock);
			size_t start = g_logs.size() > 120 ? g_logs.size() - 120 : 0;
			for (size_t i = start; i < g_logs.size(); ++i)
			{
				all += g_logs[i];
				all += "\r\n";
			}
			LeaveCriticalSection(&g_state_lock);
			SetWindowTextA(ed, all.c_str());
			SendMessageA(ed, EM_SETSEL, (WPARAM)-1, -1);
			SendMessageA(ed, EM_SCROLLCARET, 0, 0);
		}
	}
	return 0;

	case WM_APP_FILLLIST:
		FillFileList();
		return 0;

	case WM_APP_STATUS:
		UpdateStatusBar(hwnd);
		ExtOnConnected();
		return 0;

	case WM_NOTIFY:
		if (ExtOnNotify(hwnd, lParam))
			return 0;
		break;

	case WM_APP_SETPAGE:

		ExtSetPage(hwnd, (int)wParam);

		return 0;



	case WM_APP_CONSOLE:
		ExtConsoleRefresh(hwnd);
		return 0;

	case WM_SETFOCUS:
		/* 主窗口拿到焦点(切回本程序/点击空白处)时把键盘直接交给远程画面: 连上就能直接打字 */
		if (g_view != NULL)
			SetFocus(g_view);
		return 0;

	case WM_TIMER:
	{
		if (wParam == 2)                       /* v9: 剪贴板同步轮询(300ms) */
		{
			if (g_connected && InterlockedCompareExchange(&g_cclip_auto, 0, 0) != 0 &&
				InterlockedCompareExchange(&g_cclip_ready, 0, 0) != 0 &&
				InterlockedCompareExchange(&g_cclip_hold, 0, 0) == 0)
			{
				const DWORD sq = GetClipboardSequenceNumber();
				/* 只处理有内容的格式; 不是支持的格式就不记账, 免得把这次变化当"已处理"丢掉 */
				if (sq != 0 && sq != g_cclip_last_seq &&
					(IsClipboardFormatAvailable(CF_UNICODETEXT) || IsClipboardFormatAvailable(CF_HDROP) ||
					 IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_TEXT)))
				{
					g_cclip_last_seq = sq;
					g_cclip_local_tick = GetTickCount();
					CClipOfferSelf();
				}
			}
			return 0;
		}
		const ULONGLONG now = GetTickCount64();
		const ULONGLONG base = g_stat_base;
		if (base != 0 && now > base)
		{
			const ULONGLONG dt = now - base;
			if (dt >= 400)
			{
				const LONG frames = InterlockedExchange(&g_stat_frames, 0);
				const LONG bytes = InterlockedExchange(&g_stat_bytes, 0);
				g_stat_fps_x10 = (int)((ULONGLONG)frames * 10000 / dt);
				g_stat_kbps = (int)((ULONGLONG)bytes * 1000 / dt / 1024);
				g_stat_base = now;
			}
		}
		else
		{
			g_stat_base = now;
		}
		/* 版本握手超时: 连接上了、也发了 CMD_HELLO，但 2 秒内没有任何版本回包
		   → 对端是旧版被控端(不认识 v3 新命令)，此时必须明确告警，而不是让用户面对"没有响应"。 */
		if (g_connected && g_hello_tick != 0 && !g_server_hello && !g_hello_warned &&
			GetTickCount64() - g_hello_tick > 2000)
		{
			InterlockedExchange(&g_hello_warned, 1);
			LogLine("被控端未响应版本查询(CMD_HELLO) —— 疑似旧版被控端");
			ConPrint("");
			ConPrint("⚠ 被控端版本过旧：它不响应版本查询(v3 新命令)。");
			ConPrint("  症状: ping 有回包，但 系统信息/定位/截图/录制/剪贴板 都没有任何回应。");
			ConPrint("  解决: 把最新的 RemoteControl.exe 复制到被控端机器覆盖并重启该程序。");
			ExtConsoleRefresh(hwnd);
		}
		{
			static bool s_kbHinted = false;
			if (!s_kbHinted)
			{
				s_kbHinted = true;
				LogLine("键盘已接管: 鼠标移到远程画面上即可直接打字; 中文请用 type <文本>");
			}
		}
		UpdateStatusBar(hwnd);
	}
	return 0;

	case WM_CTLCOLORSTATIC:
		if ((HWND)lParam == GetDlgItem(hwnd, IDC_STATIC_STATUS))
		{
			HDC dc = (HDC)wParam;
			SetBkMode(dc, TRANSPARENT);
			SetTextColor(dc, g_connected ? RGB(0, 140, 0) : RGB(200, 0, 0));
			return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
		}
		break;

	case WM_COMMAND:
	{
		int id = LOWORD(wParam);
		int code = HIWORD(wParam);
		if (ExtOnCommand(hwnd, id, code))
			return 0;

		switch (id)
		{
		case IDC_PAGEBTN0: ExtSetPage(hwnd, 0); break;
		case IDC_PAGEBTN1: ExtSetPage(hwnd, 1); break;
		case IDC_PAGEBTN2: ExtSetPage(hwnd, 2); break;
		case IDC_PAGEBTN3: ExtSetPage(hwnd, 3); break;

		case IDC_BTN_CONNECT:
			DoConnect();
			break;

		case IDC_BTN_DISCONNECT:
			g_manual_disconnect = 1;
			if (g_sock != INVALID_SOCKET)
			{
				SendCmdPacket(CMD_DISCONNECT, NULL, 0);
				closesocket(g_sock);
				g_sock = INVALID_SOCKET;
			}
			SetConnected(false);
			LogLine("已断开连接");
			break;

		case IDC_BTN_REFRESH:
		{
			std::string p;
			GetPathEdit(p);
			strncpy_s(g_cur_path, p.c_str(), _TRUNCATE);
			SendText(CMD_FILE_LIST, g_cur_path);
			break;
		}

		case IDC_BTN_UP:
		{
			std::string p = g_cur_path;
			if (p.size() > 3)
			{
				if (p.back() == '\\' || p.back() == '/')
					p.pop_back();
				size_t pos = p.find_last_of("\\/");
				if (pos != std::string::npos)
				{
					std::string up = p.substr(0, pos);
					if (up.size() == 2 && up[1] == ':')
						up += "\\";
					strncpy_s(g_cur_path, up.c_str(), _TRUNCATE);
					SetWindowTextA(GetDlgItem(hwnd, IDC_EDIT_PATH), g_cur_path);
					SendText(CMD_FILE_LIST, g_cur_path);
				}
			}
			break;
		}

		case IDC_BTN_DOWNLOAD:
		{
			FileEntry e;
			if (!GetSelectedEntry(e))
			{
				LogLine("请先在列表中选中一个文件");
				break;
			}
			if (e.kind == 'D')
			{
				LogLine("目录不支持下载，双击可进入");
				break;
			}
			DoDownload(e, JoinPath(g_cur_path, e.name));
			break;
		}

		case IDC_BTN_UPLOAD:
			if (!g_connected)
				LogLine("未连接，无法上传");
			else
				StartUpload();
			break;

		case IDC_BTN_MKDIR:
		{
			std::string name;
			GetNameEdit(name);
			if (name.empty())
			{
				LogLine("请在“名称”框输入新目录名");
				break;
			}
			SendFileOp(RC_OP_MKDIR, JoinPath(g_cur_path, name), "");
			SendText(CMD_FILE_LIST, g_cur_path);
			break;
		}

		case IDC_BTN_RENAME:
		{
			FileEntry e;
			std::string name;
			if (!GetSelectedEntry(e))
			{
				LogLine("请先在列表中选中要重命名的项");
				break;
			}
			GetNameEdit(name);
			if (name.empty())
			{
				LogLine("请在“名称”框输入新名称");
				break;
			}
			SendFileOp(RC_OP_RENAME, JoinPath(g_cur_path, e.name), JoinPath(g_cur_path, name));
			SendText(CMD_FILE_LIST, g_cur_path);
			break;
		}

		case IDC_BTN_DELETE:
		{
			FileEntry e;
			if (!GetSelectedEntry(e))
			{
				LogLine("请先在列表中选中要删除的项");
				break;
			}
			std::string full = JoinPath(g_cur_path, e.name);
			char confirm[600];
			_snprintf_s(confirm, _TRUNCATE, "确认删除被控端上的：\n%s\n\n该操作不可撤销！", full.c_str());
			if (MessageBoxA(hwnd, confirm, "删除确认", MB_YESNO | MB_ICONWARNING) == IDYES)
			{
				SendFileOp(RC_OP_DELETE, full, "");
				SendText(CMD_FILE_LIST, g_cur_path);
			}
			break;
		}

		case IDC_LIST_FILES:
			if (code == LBN_DBLCLK)
			{
				FileEntry e;
				if (GetSelectedEntry(e))
				{
					if (e.kind == 'D')
					{
						std::string p = JoinPath(g_cur_path, e.name);
						strncpy_s(g_cur_path, p.c_str(), _TRUNCATE);
						SetWindowTextA(GetDlgItem(hwnd, IDC_EDIT_PATH), g_cur_path);
						SendText(CMD_FILE_LIST, g_cur_path);
					}
					else
					{
						DoDownload(e, JoinPath(g_cur_path, e.name));
					}
				}
			}
			break;

		case IDC_COMBO_FPS:
			if (code == CBN_SELCHANGE)
			{
				char buf[16] = { 0 };
				GetWindowTextA(GetDlgItem(hwnd, IDC_COMBO_FPS), buf, sizeof(buf) - 1);
				int f = atoi(buf);
				if (f > 0)
				{
					g_fps = f;
					ApplyScreenCtrl(false);   /* 只调速率，无需重建基准帧 */
					LogLine("帧率设置为 %d fps", g_fps);
				}
			}
			break;

		case IDC_COMBO_ENC:
			if (code == CBN_SELCHANGE)
			{
				char buf[16] = { 0 };
				GetWindowTextA(GetDlgItem(hwnd, IDC_COMBO_ENC), buf, sizeof(buf) - 1);
				g_encoder = (_stricmp(buf, "JPEG") == 0) ? RC_ENC_JPEG : RC_ENC_PNG;
				ApplyScreenCtrl(true);    /* 编码变了：重建基准帧 */
				LogLine("编码方式: %s", g_encoder == RC_ENC_JPEG ? "JPEG" : "PNG");
			}
			break;
		}
	}
	return 0;

	case WM_HSCROLL:
	{
		HWND h = (HWND)lParam;
		if (h != NULL && h == GetDlgItem(hwnd, IDC_SLD_AUDSYS))
		{
			SndSetVolume(&g_sndSys, (int)SendMessageA(h, TBM_GETPOS, 0, 0));
			ExtAudioUpdateUI(hwnd);
			return 0;
		}
		if (h != NULL && h == GetDlgItem(hwnd, IDC_SLD_AUDMIC))
		{
			SndSetVolume(&g_sndMic, (int)SendMessageA(h, TBM_GETPOS, 0, 0));
			ExtAudioUpdateUI(hwnd);
			return 0;
		}
		break;
	}

	case WM_IME_SETCONTEXT:
		lParam &= ~(LPARAM)ISC_SHOWUICOMPOSITIONWINDOW;   /* 本机输入法不在远程画面上弹候选窗 */
		break;

	case WM_IME_STARTCOMPOSITION:
	case WM_IME_COMPOSITION:
		return 0;

	case WM_CLOSE:
		InterlockedExchange(&g_running, 0);
		InterlockedExchange(&g_auto_reconnect, 0);
		if (g_sock != INVALID_SOCKET)
		{
			SendCmdPacket(CMD_DISCONNECT, NULL, 0);
			closesocket(g_sock);
			g_sock = INVALID_SOCKET;
		}
		DestroyWindow(hwnd);
		return 0;

	case WM_DESTROY:
		KillTimer(hwnd, 1);
		EnterCriticalSection(&g_state_lock);
		CacheFree();
		LeaveCriticalSection(&g_state_lock);
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcA(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
	InitializeCriticalSection(&g_send_lock);
	InitializeCriticalSection(&g_state_lock);
	InitializeCriticalSection(&g_cclip_lock);            /* v9: 剪贴板通道 */
	g_cclip_last_seq = GetClipboardSequenceNumber();

	LoadSettings();   /* v12: 先读 client.ini, 随后命令行参数可覆盖 */

	/* 命令行: client.exe [IP] [端口] */
	if (lpCmdLine != NULL && lpCmdLine[0] != 0)
	{
		char buf[256] = { 0 };
		strncpy_s(buf, lpCmdLine, _TRUNCATE);
		char* ctx = NULL;
		char* tok = strtok_s(buf, " \t", &ctx);
		if (tok != NULL)
			strncpy_s(g_ip, tok, _TRUNCATE);
		tok = strtok_s(NULL, " \t", &ctx);
		if (tok != NULL)
		{
			int p = atoi(tok);
			if (p > 0 && p < 65536)
				g_port = p;
		}
	}

	WSADATA wsaData;
	WSAStartup(MAKEWORD(2, 2), &wsaData);

	/* --dev "<子命令>": 无头执行设备命令(脚本/自测用, 不创建窗口) */
	if (lpCmdLine != NULL && _strnicmp(lpCmdLine, "--dev", 5) == 0 &&
		(lpCmdLine[5] == '\0' || lpCmdLine[5] == ' ' || lpCmdLine[5] == '\t'))
	{
		InterlockedExchange(&g_dev_headless, 1);
		DevEnsureLock();
		int rc = DevHeadlessMain(std::string(lpCmdLine + 5));
		WSACleanup();
		return rc;
	}

	WNDCLASSEXA wc;
	memset(&wc, 0, sizeof(wc));
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = MainProc;
	wc.hInstance = hInstance;
	wc.hCursor = LoadCursor(NULL, IDC_ARROW);
	wc.lpszClassName = MAIN_CLASS;
	wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
	RegisterClassExA(&wc);

	WNDCLASSEXA vc;
	memset(&vc, 0, sizeof(vc));
	vc.cbSize = sizeof(vc);
	vc.style = CS_DBLCLKS;
	vc.lpfnWndProc = ViewProc;
	vc.hInstance = hInstance;
	vc.hCursor = LoadCursor(NULL, IDC_ARROW);
	vc.lpszClassName = VIEW_CLASS;
	RegisterClassExA(&vc);

	HWND hwnd = CreateWindowExA(0, MAIN_CLASS, "RemoteControl 控制端 v2.0 - 未连接",
		WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1180, 820,
		NULL, NULL, hInstance, NULL);
	if (hwnd == NULL)
	{
		MessageBoxA(NULL, "创建窗口失败！", "错误", MB_OK | MB_ICONERROR);
		return 0;
	}
	ShowWindow(hwnd, nCmdShow);
	UpdateWindow(hwnd);

	DWORD tid = 0;
	HANDLE h;
	h = CreateThread(NULL, 0, RecvThread, NULL, 0, &tid);      if (h) CloseHandle(h);
	h = CreateThread(NULL, 0, HeartbeatThread, NULL, 0, &tid); if (h) CloseHandle(h);
	h = CreateThread(NULL, 0, ScreenThread, NULL, 0, &tid);    if (h) CloseHandle(h);

	MSG msg;
	while (GetMessageA(&msg, NULL, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessageA(&msg);
	}

	WSACleanup();
	return 0;
}
