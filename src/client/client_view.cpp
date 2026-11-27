#include "client_shared.h"
#include "client_view_render.h"
#include <algorithm>
#include <windowsx.h>

namespace
{
constexpr UINT_PTR kPointerFlushTimer = 1;
constexpr unsigned kLeft = 1, kRight = 2, kMiddle = 4, kX1 = 8, kX2 = 16;
unsigned pressedButtons = 0;
ULONGLONG pointerConnection = 0;
int lastRemoteX = 0, lastRemoteY = 0;
}

static bool ViewSendMouse(int action, int xPos, int yPos, int delta = 0,
	bool clamp = false, ULONGLONG expectedConnection = 0)
{
	if (InterlockedCompareExchange(&g_input_block, 0, 0) != 0)
		return false;
	if (g_view == NULL)
		return false;
	const auto connection = ClientConnection();
	if (expectedConnection && expectedConnection != connection)
		return false;
	RECT rc;
	GetClientRect(g_view, &rc);
	const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
	if (cw <= 0 || ch <= 0)
		return false;

	int rw = 0, rh = 0;
	EnterCriticalSection(&g_state_lock);
	if (ViewHasCurrentFrame())
	{
		rw = g_image.GetWidth();
		rh = g_image.GetHeight();
	}
	LeaveCriticalSection(&g_state_lock);
	if (rw <= 0 || rh <= 0)
		return false;

	RECT d;
	CalcDstRect(cw, ch, rw, rh, d);
	const int dw = d.right - d.left, dh = d.bottom - d.top;
	if (dw <= 0 || dh <= 0)
		return false;
	if (clamp)
	{
		xPos = std::clamp(xPos, static_cast<int>(d.left), static_cast<int>(d.right) - 1);
		yPos = std::clamp(yPos, static_cast<int>(d.top), static_cast<int>(d.bottom) - 1);
	}
	if (xPos < d.left || yPos < d.top || xPos >= d.right || yPos >= d.bottom)
		return false;

	Mouse m;
	memset(&m, 0, sizeof(m));
	m.action = action;
	m.ptXY.x = static_cast<int>(static_cast<long long>(xPos - d.left) * rw / dw);
	m.ptXY.y = static_cast<int>(static_cast<long long>(yPos - d.top) * rh / dh);
	m.delta = delta;                 /* 滚轮增量(±120 的倍数), 非滚轮事件为 0 */
	if (!SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m), connection))
		return false;
	lastRemoteX = m.ptXY.x;
	lastRemoteY = m.ptXY.y;
	ExtLocalRecMouse(action, m.ptXY.x, m.ptXY.y, delta);
	return true;
}

/* v13: 鼠标移动节流/合并。
   原实现每次 WM_MOUSEMOVE 都立刻发一个包 —— 鼠标一动就是每秒几百个包,被控端要逐个 SendInput,
   输入队列越堆越长,点击/拖拽就会"卡一下"。这里把移动合并到最多约 120 次/秒,坐标只保留最新值;
   按键/滚轮事件发送前先补发最后位置,保证点击落点精确。 */
static int   s_mv_pend_x = 0, s_mv_pend_y = 0;
static bool s_movePending = false;
static ULONGLONG s_moveConnection = 0;
static DWORD s_mv_last_tick = 0;
static void ViewFlushMove()
{
	if (g_view)
		KillTimer(g_view, kPointerFlushTimer);
	if (!s_movePending)
		return;
	const int mx = s_mv_pend_x, my = s_mv_pend_y;
	s_movePending = false;
	s_mv_last_tick = GetTickCount();
	ViewSendMouse(MOUSE_MOVE, mx, my, 0, pressedButtons && pointerConnection == s_moveConnection, s_moveConnection);
}
static void ViewSendMove(int mx, int my)
{
	s_mv_pend_x = mx;
	s_mv_pend_y = my;
	s_movePending = true;
	s_moveConnection = ClientConnection();
	if (GetTickCount() - s_mv_last_tick >= 8)
		ViewFlushMove();
	else if (g_view)
		SetTimer(g_view, kPointerFlushTimer, 10, NULL);
}

static void ReleasePointerButtons(HWND hwnd)
{
	s_movePending = false;
	KillTimer(hwnd, kPointerFlushTimer);
	const unsigned buttons = pressedButtons;
	pressedButtons = 0;
	if (buttons && g_connected && pointerConnection == ClientConnection())
	{
		constexpr unsigned masks[] = {kLeft, kRight, kMiddle, kX1, kX2};
		constexpr int actions[] = {MOUSE_LUP, MOUSE_RUP, MOUSE_MUP, MOUSE_X1UP, MOUSE_X2UP};
		for (size_t i = 0; i < _countof(masks); ++i)
		{
			if (!(buttons & masks[i]))
				continue;
			const Mouse release{actions[i], {lastRemoteX, lastRemoteY}, 0};
			if (SendCmdPacket(CMD_MOUSE, reinterpret_cast<const char*>(&release), sizeof(release), pointerConnection))
				ExtLocalRecMouse(actions[i], lastRemoteX, lastRemoteY, 0);
		}
	}
	if (GetCapture() == hwnd)
		ReleaseCapture();
}

static void HandlePointerButton(HWND hwnd, int action, unsigned button, int x, int y, bool down)
{
	const auto connection = ClientConnection();
	if (pressedButtons && pointerConnection != connection)
		ReleasePointerButtons(hwnd);
	ViewFlushMove();
	if (down)
	{
		SetFocus(hwnd);
		if (ViewSendMouse(action, x, y, 0, false, connection))
		{
			pointerConnection = connection;
			pressedButtons |= button;
			SetCapture(hwnd);
		}
	}
	else if (pressedButtons & button)
	{
		if (!ViewSendMouse(action, x, y, 0, true, pointerConnection))
		{
			ReleasePointerButtons(hwnd);
			return;
		}
		pressedButtons &= ~button;
		if (!pressedButtons && GetCapture() == hwnd)
			ReleaseCapture();
	}
}

LRESULT CALLBACK ViewProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	int x = (int)(short)LOWORD(lParam);
	int y = (int)(short)HIWORD(lParam);

	switch (msg)
	{
	case WM_ERASEBKGND:
		return 1;                  /* 全部由后台缓冲绘制，禁止系统擦背景(消除闪烁) */

	case WM_SIZE:
	{
		ViewResizeCache();
		InterlockedExchange(&g_need_full_render, 1);
		if (g_connected)
		{
			static ULONGLONG s_lastFullReq = 0;      /* 拖拽过程中防抖 */
			const ULONGLONG nowMs = GetTickCount64();
			if (nowMs - s_lastFullReq > 250)
			{
				s_lastFullReq = nowMs;
				InterlockedExchange(&g_need_full, 1);
			}
		}
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;
	}

	case WM_PAINT:
		PaintRemoteView(hwnd);
		return 0;

	case WM_PRINTCLIENT:
		PrintRemoteView(hwnd, reinterpret_cast<HDC>(wParam));
		return 0;

	case WM_TIMER:
		if (wParam == kPointerFlushTimer)
		{
			ViewFlushMove();
			return 0;
		}
		break;

	case WM_MOUSEMOVE:
	{
		/* 鼠标一移到远程画面上就把键盘焦点交给画面窗口:
		   否则焦点还停在 IP/命令行输入框里, 用户直接敲键盘时按键根本到不了被控端。
		   正在文本框/列表里操作(焦点是 Edit/ListBox)时不抢焦点。 */
		HWND f = GetFocus();
		if (g_connected && f != hwnd)
		{
			char cls[40] = { 0 };
			bool typing = false;
			if (f != NULL && GetClassNameA(f, cls, sizeof(cls) - 1) != 0)
				typing = (_stricmp(cls, "Edit") == 0 || _stricmp(cls, "ListBox") == 0);
			if (!typing)
				SetFocus(hwnd);
		}
		ViewSendMove(x, y);
	}
	break;
	/* 按下时抓捕获、抬起才释放: 拖拽/框选时鼠标移出窗口也不会丢抬起事件 */
	case WM_LBUTTONDOWN: HandlePointerButton(hwnd, MOUSE_LDOWN, kLeft, x, y, true); break;
	case WM_LBUTTONUP: HandlePointerButton(hwnd, MOUSE_LUP, kLeft, x, y, false); break;
	case WM_RBUTTONDOWN: HandlePointerButton(hwnd, MOUSE_RDOWN, kRight, x, y, true); break;
	case WM_RBUTTONUP: HandlePointerButton(hwnd, MOUSE_RUP, kRight, x, y, false); break;
	case WM_MBUTTONDOWN: HandlePointerButton(hwnd, MOUSE_MDOWN, kMiddle, x, y, true); break;
	case WM_MBUTTONUP: HandlePointerButton(hwnd, MOUSE_MUP, kMiddle, x, y, false); break;
	case WM_CAPTURECHANGED:
	case WM_CANCELMODE:
		ReleasePointerButtons(hwnd);
		break;
	case WM_LBUTTONDBLCLK:  ViewFlushMove(); ViewSendMouse(MOUSE_LDCLICK, x, y); break;
	case WM_RBUTTONDBLCLK:  ViewFlushMove(); ViewSendMouse(MOUSE_RDCLICK, x, y); break;
	case WM_XBUTTONDOWN:
	{
		const int b = GET_XBUTTON_WPARAM(wParam);
		HandlePointerButton(hwnd, b == XBUTTON1 ? MOUSE_X1DOWN : MOUSE_X2DOWN, b == XBUTTON1 ? kX1 : kX2, x, y, true);
		return TRUE;
	}
	case WM_XBUTTONUP:
	{
		const int b = GET_XBUTTON_WPARAM(wParam);
		HandlePointerButton(hwnd, b == XBUTTON1 ? MOUSE_X1UP : MOUSE_X2UP, b == XBUTTON1 ? kX1 : kX2, x, y, false);
		return TRUE;
	}
	/* 滚轮: lParam 是屏幕坐标, 先换算成客户区坐标, 再映射成被控端坐标 */
	case WM_MOUSEWHEEL:
	case WM_MOUSEHWHEEL:
	{
		POINT sp; sp.x = GET_X_LPARAM(lParam); sp.y = GET_Y_LPARAM(lParam);
		ScreenToClient(hwnd, &sp);
		ViewFlushMove(); ViewSendMouse((msg == WM_MOUSEWHEEL) ? MOUSE_WHEEL : MOUSE_HWHEEL, sp.x, sp.y,
		              GET_WHEEL_DELTA_WPARAM(wParam));
		break;
	}
	/* 把本地文件直接拖到远程画面上 = 上传到被控端当前目录 */
	case WM_DROPFILES:
		OnFilesDropped((HDROP)wParam);
		break;

	case WM_KEYDOWN:
	case WM_SYSKEYDOWN:
	{
		if ((int)wParam == VK_PROCESSKEY) break;   /* 输入法已吃掉该键, 不发假码 */
		if (InterlockedCompareExchange(&g_input_block, 0, 0) != 0) break;   /* 本机回放期间不转发 */
		/* 全屏时 Esc 退出全屏(钩子未接管时的兜底); 其余 Esc 原样给远端 */
		if ((int)wParam == VK_ESCAPE && InterlockedCompareExchange(&g_fullscreen, 0, 0) != 0)
		{
			HWND root = GetAncestor(hwnd, GA_ROOT);
			if (root != NULL) ExtSetFullScreen(root, false);
			break;
		}
		KeyBoard kb;
		memset(&kb, 0, sizeof(kb));
		kb.virtual_code = (int)wParam;
		kb.key_status = RC_KEY_DOWN;
		kb.scan_code = (unsigned int)((lParam >> 16) & 0xFF);
		kb.flags = ((lParam >> 24) & 1) ? RC_KF_EXTENDED : 0;
		ExtLocalRecKey((int)wParam, true);            /* 录制(控制端) */
		SendCmdPacket(CMD_KEYBOARD, (char*)&kb, sizeof(kb));
	}
	break;

	case WM_KEYUP:
	case WM_SYSKEYUP:
	{
		if (InterlockedCompareExchange(&g_input_block, 0, 0) != 0) break;   /* 本机回放期间不转发 */
		KeyBoard kb;
		memset(&kb, 0, sizeof(kb));
		kb.virtual_code = (int)wParam;
		kb.key_status = RC_KEY_UP;
		kb.scan_code = (unsigned int)((lParam >> 16) & 0xFF);
		kb.flags = ((lParam >> 24) & 1) ? RC_KF_EXTENDED : 0;
		ExtLocalRecKey((int)wParam, false);           /* 录制(控制端) */
		SendCmdPacket(CMD_KEYBOARD, (char*)&kb, sizeof(kb));
	}
	break;
	}
	return DefWindowProcA(hwnd, msg, wParam, lParam);
}
