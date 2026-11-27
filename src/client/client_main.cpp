// ============================================================
//  client_main.cpp — 主窗口过程 + WinMain (程序入口)
//  (由 client.cpp 拆出; 共享声明见 client_shared.h)
// ============================================================
#include "client_shared.h"
#include "client_ui_internal.h"
#include <algorithm>
#include <commctrl.h>
#include <imm.h>
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "imm32.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace
{
constexpr DWORD kMainStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;

RECT InitialWindowBounds()
{
	RECT work{};
	if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0))
		return {0, 0, 1180, 790};
	const LONG width = (std::min)(1240L, work.right - work.left);
	const LONG height = (std::min)(830L, work.bottom - work.top);
	const LONG x = work.left + (work.right - work.left - width) / 2;
	const LONG y = work.top + (work.bottom - work.top - height) / 2;
	return {x, y, x + width, y + height};
}
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_CREATE:
	{
		g_hwnd = hwnd;
		HINSTANCE hInst = GetModuleHandleA(NULL);

		Mk(hwnd, "STATIC", "被控端地址", 0, 0, 0, 0, 0, IDC_UI_HOST_LABEL);
		HWND hostEdit = Mk(hwnd, "EDIT", g_ip, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, IDC_EDIT_IP);
		SendMessageA(hostEdit, EM_SETLIMITTEXT, _countof(g_ip) - 1, 0);
		Mk(hwnd, "STATIC", "端口", 0, 0, 0, 0, 0, IDC_UI_PORT_LABEL);
		char portText[6];
		sprintf_s(portText, "%d", g_port);
		HWND portEdit = Mk(hwnd, "EDIT", portText, WS_BORDER | WS_TABSTOP | ES_NUMBER, 0, 0, 0, 0, IDC_EDIT_PORT);
		SendMessageA(portEdit, EM_SETLIMITTEXT, 5, 0);
		Mk(hwnd, "BUTTON", "连接", BS_DEFPUSHBUTTON, 282, 8, 66, 24, IDC_BTN_CONNECT);
		Mk(hwnd, "BUTTON", "断开", BS_PUSHBUTTON, 354, 8, 66, 24, IDC_BTN_DISCONNECT);
		Mk(hwnd, "STATIC", "帧率", 0, 0, 0, 0, 0, IDC_UI_FPS_LABEL);
		HWND cf = Mk(hwnd, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 468, 8, 62, 200, IDC_COMBO_FPS);
		Mk(hwnd, "STATIC", "编码", 0, 0, 0, 0, 0, IDC_UI_ENCODER_LABEL);
		HWND ce = Mk(hwnd, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 578, 8, 76, 200, IDC_COMBO_ENC);
		Mk(hwnd, "STATIC", "画质", 0, 0, 0, 0, 0, IDC_UI_QUALITY_LABEL);
		HWND cq = Mk(hwnd, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 702, 8, 70, 200, IDC_COMBO_Q);
		Mk(hwnd, "STATIC", "未连接", SS_CENTER, 0, 0, 0, 0, IDC_UI_CONNECTION_STATE);
		Mk(hwnd, "STATIC", "填写被控端地址和端口", SS_ENDELLIPSIS, 0, 0, 0, 0, IDC_STATIC_STATUS);

		const int fpsItems[] = {2, 5, 10, 15, 20, 30};
		const int selectedFps = g_fps.load();
		for (int fps : fpsItems)
		{
			char text[8];
			sprintf_s(text, "%d", fps);
			const auto index = SendMessageA(cf, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
			if (fps == selectedFps && index >= 0)
				SendMessageA(cf, CB_SETCURSEL, index, 0);
		}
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
		if (!g_view)
			return -1;
		DragAcceptFiles(g_view, TRUE);
		DragAcceptFiles(hwnd, TRUE);
		ExtAllowDropMessages(g_view);
		ExtAllowDropMessages(hwnd);
		ImmAssociateContext(hwnd, NULL);
		ImmAssociateContext(g_view, NULL);

		g_frame_evt = CreateEventA(NULL, FALSE, FALSE, NULL);   /* 乒乓式请求用的“已回帧”事件 */
		g_stat_base = GetTickCount64();
		SetTimer(hwnd, 1, 500, NULL);                          /* 状态栏每 0.5s 刷新 */
		SetTimer(hwnd, 2, 300, NULL);                          /* 剪贴板轮询兜底 */
		AddClipboardFormatListener(hwnd);                      /* 复制后立即同步, 不再等 300ms */

		ExtCreateControls(hwnd);
		Layout(hwnd);
		FilesInitListDrag(hwnd);           /* 文件列表: 按住拖出 = 拖拽下载 */
		UpdateStatusBar(hwnd);
		LogLine("控制端就绪：填写被控端 IP/端口后点“连接”");
	}
	return 0;

	case WM_SIZE:
		if (wParam != SIZE_MINIMIZED)
		{
			Layout(hwnd);
			ExtLayout(hwnd);
		}
		return 0;

	case WM_GETMINMAXINFO:
	{
		DefWindowProcA(hwnd, msg, wParam, lParam);
		auto& limits = *reinterpret_cast<MINMAXINFO*>(lParam);
		RECT frame{0, 0, kUiMinClientWidth, kUiMinClientHeight};
		AdjustWindowRectEx(&frame, kMainStyle, FALSE, 0);
		limits.ptMinTrackSize.x = frame.right - frame.left;
		limits.ptMinTrackSize.y = frame.bottom - frame.top;
		MONITORINFO monitor{};
		monitor.cbSize = sizeof(monitor);
		if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
		{
			limits.ptMinTrackSize.x = (std::min)(limits.ptMinTrackSize.x, monitor.rcWork.right - monitor.rcWork.left);
			limits.ptMinTrackSize.y = (std::min)(limits.ptMinTrackSize.y, monitor.rcWork.bottom - monitor.rcWork.top);
		}
	}
	return 0;

	case WM_PAINT:
	{
		PAINTSTRUCT paint{};
		ExtPaintChrome(hwnd, BeginPaint(hwnd, &paint));
		EndPaint(hwnd, &paint);
		return 0;
	}

	case WM_PRINTCLIENT:
		ExtPaintChrome(hwnd, reinterpret_cast<HDC>(wParam));
		return 0;

	case WM_APP_LOG:
	{
		MSG pending{};
		while (PeekMessageA(&pending, hwnd, WM_APP_LOG, WM_APP_LOG, PM_REMOVE)) {}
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
		if (g_view)
			InvalidateRect(g_view, NULL, FALSE);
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
		if (HWND target = g_connected ? g_view : GetDlgItem(hwnd, IDC_EDIT_IP))
			SetFocus(target);
		return 0;

	case WM_APP_CLIP_APPLY:
		CClipApplyPending();
		return 0;

	case WM_RENDERFORMAT:
		if (wParam == CF_HDROP)
		{
			CClipRenderFiles();
			return 0;
		}
		break;

	case WM_RENDERALLFORMATS:
		return 0;   /* 关闭窗口时不启动新的网络传输 */

	case WM_DESTROYCLIPBOARD:
		CClipLostOwnership();
		return 0;

	case WM_CLIPBOARDUPDATE:               /* 本机剪贴板变化: 立即同步 */
		CClipPollLocal(true);
		return 0;

	case WM_TIMER:
	{
		ExtLocalRecTick();                     /* 键鼠录制到时自动停 */
		if (wParam == 2)                       /* 剪贴板轮询兜底(事件通知见 WM_CLIPBOARDUPDATE) */
		{
			CClipPollLocal(false);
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
			ConPrint("警告：被控端版本过旧：它不响应版本查询(v3 新命令)。");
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
		if (const auto brush = ExtStaticColors(hwnd, reinterpret_cast<HDC>(wParam), reinterpret_cast<HWND>(lParam)))
			return reinterpret_cast<LRESULT>(brush);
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
			DisconnectClient();
			LogLine("已断开连接");
			break;

		case IDC_BTN_REFRESH:
		{
			std::string path;
			GetPathEdit(path);
			ExtReqListPath(path);
			break;
		}

		case IDC_BTN_UP:
		{
			std::string path = FileBrowseDirectory();
			if (path.size() > 3)
			{
				if (path.back() == '\\' || path.back() == '/')
					path.pop_back();
				const auto separator = path.find_last_of("\\/");
				if (separator != std::string::npos)
				{
					auto parent = path.substr(0, separator);
					if (parent.size() == 2 && parent[1] == ':')
						parent += "\\";
					ExtReqListPath(parent);
				}
			}
			break;
		}

		case IDC_BTN_DOWNLOAD:
		{
			FileSelection selected;
			if (!GetSelectedFile(selected))
				LogLine("请先在当前连接的列表中选中一个文件");
			else if (selected.entry.kind == 'D')
				LogLine("目录不支持下载，双击可进入");
			else
				DoDownload(selected);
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
			const auto connection = ClientConnection();
			const auto directory = FileBrowseDirectory();
			if (SendFileOp(RC_OP_MKDIR, JoinPath(directory, name), "", connection))
				ExtReqListPath(directory, connection);
			break;
		}

		case IDC_BTN_RENAME:
		{
			FileSelection selected;
			std::string name;
			if (!GetSelectedFile(selected))
			{
				LogLine("请先在当前连接的列表中选中要重命名的项");
				break;
			}
			GetNameEdit(name);
			if (name.empty())
			{
				LogLine("请在“名称”框输入新名称");
				break;
			}
			if (SendFileOp(RC_OP_RENAME, JoinPath(selected.directory, selected.entry.name),
				JoinPath(selected.directory, name), selected.connection))
				ExtReqListPath(selected.directory, selected.connection);
			break;
		}

		case IDC_BTN_DELETE:
		{
			FileSelection selected;
			if (!GetSelectedFile(selected))
			{
				LogLine("请先在当前连接的列表中选中要删除的项");
				break;
			}
			const auto full = JoinPath(selected.directory, selected.entry.name);
			char confirm[600];
			_snprintf_s(confirm, _TRUNCATE, "确认删除被控端上的：\n%s\n\n该操作不可撤销！", full.c_str());
			if (MessageBoxA(hwnd, confirm, "删除确认", MB_YESNO | MB_ICONWARNING) == IDYES &&
				SendFileOp(RC_OP_DELETE, full, "", selected.connection))
				ExtReqListPath(selected.directory, selected.connection);
			break;
		}

		case IDC_LIST_FILES:
			if (code == LBN_DBLCLK)
			{
				FileSelection selected;
				if (GetSelectedFile(selected))
				{
					if (selected.entry.kind == 'D')
						ExtReqListPath(JoinPath(selected.directory, selected.entry.name), selected.connection);
					else
						DoDownload(selected);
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
					g_fps.store(f);
					ApplyScreenCtrl(false);   /* 只调速率，无需重建基准帧 */
					LogLine("帧率设置为 %d fps", f);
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
		CancelPendingConnection();
		InterlockedExchange(&g_running, 0);
		InterlockedExchange(&g_auto_reconnect, 0);
		if (ClientSocket() != INVALID_SOCKET)
		{
			SendCmdPacket(CMD_DISCONNECT, NULL, 0);
			SetClientSocket(INVALID_SOCKET);
		}
		SetConnected(false);
		DestroyWindow(hwnd);
		return 0;

	case WM_DESTROY:
		KillTimer(hwnd, 1);
		KillTimer(hwnd, 2);
		RemoveClipboardFormatListener(hwnd);
		EnterCriticalSection(&g_state_lock);
		CacheFree();
		LeaveCriticalSection(&g_state_lock);
		g_hwnd = NULL;
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcA(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
	InitializeCriticalSection(&g_send_lock);
	InitializeCriticalSection(&g_state_lock);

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
	if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
	{
		MessageBoxA(NULL, "无法初始化网络组件。", "RemoteControl 启动失败", MB_OK | MB_ICONERROR);
		return 1;
	}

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

	if (FAILED(OleInitialize(NULL)))
	{
		MessageBoxA(NULL, "无法初始化 Windows 拖放组件。", "RemoteControl 启动失败", MB_OK | MB_ICONERROR);
		WSACleanup();
		return 1;
	}
	INITCOMMONCONTROLSEX commonControls{sizeof(commonControls), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_TAB_CLASSES};
	InitCommonControlsEx(&commonControls);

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

	const RECT initial = InitialWindowBounds();
	HWND hwnd = CreateWindowExA(0, MAIN_CLASS, "RemoteControl 控制端",
		kMainStyle, initial.left, initial.top, initial.right - initial.left, initial.bottom - initial.top,
		NULL, NULL, hInstance, NULL);
	if (hwnd == NULL)
	{
		MessageBoxA(NULL, "创建窗口失败！", "错误", MB_OK | MB_ICONERROR);
		OleUninitialize();
		WSACleanup();
		return 1;
	}
	ShowWindow(hwnd, nCmdShow);
	UpdateWindow(hwnd);
	if (HWND hostEdit = GetDlgItem(hwnd, IDC_EDIT_IP))
	{
		SetFocus(hostEdit);
		SendMessageA(hostEdit, EM_SETSEL, 0, -1);
	}

	DWORD tid = 0;
	HANDLE h;
	ViewInstallKbHook();   /* 画面有焦点时, Win/Alt+Tab/Alt+F4 等优先给被控端 */
	h = CreateThread(NULL, 0, RecvThread, NULL, 0, &tid);      if (h) CloseHandle(h);
	h = CreateThread(NULL, 0, HeartbeatThread, NULL, 0, &tid); if (h) CloseHandle(h);
	h = CreateThread(NULL, 0, ScreenThread, NULL, 0, &tid);    if (h) CloseHandle(h);

	MSG msg;
	while (GetMessageA(&msg, NULL, 0, 0) > 0)
	{
		if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
			(msg.hwnd == GetDlgItem(hwnd, IDC_EDIT_IP) || msg.hwnd == GetDlgItem(hwnd, IDC_EDIT_PORT)))
		{
			if (HWND connect = GetDlgItem(hwnd, IDC_BTN_CONNECT); connect && IsWindowEnabled(connect))
				SendMessageA(hwnd, WM_COMMAND, MAKEWPARAM(IDC_BTN_CONNECT, BN_CLICKED), reinterpret_cast<LPARAM>(connect));
			continue;
		}
		if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && (!g_connected || msg.hwnd != g_view) &&
			IsDialogMessageA(hwnd, &msg))
			continue;
		TranslateMessage(&msg);
		DispatchMessageA(&msg);
	}

	WSACleanup();
	OleUninitialize();
	return 0;
}
