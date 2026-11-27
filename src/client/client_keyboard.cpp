#include "client_shared.h"

#include <atomic>

/* ============================================================
 *  键盘全量接管(焦点在远程画面上时)
 *  远程控制软件的通用做法: 只要键盘焦点在远程画面窗口上, 所有按键
 *  (含 Win/Alt/Ctrl 这些修饰键) 都在本地吞掉、原样发给被控端;
 *  焦点不在画面(IP/命令行输入框、对话框、其他程序)时全部放行,
 *  本地控件的 Ctrl+C/V 照常可用。全吞就不会有任何"系统快捷键漏网"。
 *  钩子里只入队(绝不阻塞), 另起线程发送 —— socket 的 3 秒发送超时
 *  不会把系统键盘挂住。
 *  控制端自己的快捷键改用 Ctrl+Alt+F11/F12/Esc, 把 F11/Esc 还给远端。
 *  (Ctrl+Alt+Del 是 Windows 安全序列, 任何程序都拦不住, 只能留在本机)
 * ============================================================ */
struct KbEvt { WORD vk, scan; bool up, ext; ULONGLONG connection; };

static HHOOK s_kb_hook = NULL;
static bool  s_hk_alt = false, s_hk_ctrl = false, s_hk_shift = false;
static std::atomic_bool s_captured[256]{}; /* 已被吞掉、等待抬起的键 */
static std::atomic_bool s_hk_local[256]{}; /* 被本地快捷键消费的键 */
static CRITICAL_SECTION s_kbq_lock;
static std::atomic_bool s_kbq_ready{false};
static std::deque<KbEvt> s_kbq;
static HANDLE s_kbq_evt = NULL;
static volatile LONG s_kb_drop = 0;

/* 焦点是否在远程画面本身(不是面板输入框/对话框/其他程序) */
static bool RemoteViewHasFocus()
{
	if (g_view == NULL) return false;
	HWND fg = GetForegroundWindow();
	if (fg == NULL) return false;
	DWORD pid = 0;
	GetWindowThreadProcessId(fg, &pid);
	if (pid != GetCurrentProcessId()) return false;
	GUITHREADINFO gti;
	memset(&gti, 0, sizeof(gti));
	gti.cbSize = sizeof(gti);
	if (!GetGUIThreadInfo(0, &gti) || gti.hwndFocus == NULL) return false;
	return gti.hwndFocus == g_view || IsChild(g_view, gti.hwndFocus);
}

/* 钩子回调里只入队; 队列满就丢(计数, 极端拥塞时才会发生) */
static bool KbPush(WORD vk, WORD scan, bool up, bool ext)
{
	if (!s_kbq_ready) return false;
	EnterCriticalSection(&s_kbq_lock);   /* 锁内只有 push, 没有 IO, 不会卡住钩子 */
	if (s_kbq.size() >= 512)
	{
		LeaveCriticalSection(&s_kbq_lock);
		InterlockedIncrement(&s_kb_drop);
		return false;
	}
	s_kbq.push_back({vk, scan, up, ext, ClientConnection()});
	LeaveCriticalSection(&s_kbq_lock);
	SetEvent(s_kbq_evt);
	return true;
}

static DWORD WINAPI KbSendThread(LPVOID)
{
	while (g_running)
	{
		WaitForSingleObject(s_kbq_evt, 50);
		std::deque<KbEvt> batch;
		EnterCriticalSection(&s_kbq_lock);
		batch.swap(s_kbq);
		LeaveCriticalSection(&s_kbq_lock);
		while (!batch.empty())
		{
			const KbEvt e = batch.front();
			batch.pop_front();
			if (!g_connected) continue;
			KeyBoard kb;
			memset(&kb, 0, sizeof(kb));
			kb.virtual_code = e.vk;
			kb.key_status = e.up ? RC_KEY_UP : RC_KEY_DOWN;
			kb.scan_code = e.scan;
			kb.flags = e.ext ? RC_KF_EXTENDED : 0;
			SendCmdPacket(CMD_KEYBOARD, (char*)&kb, sizeof(kb), e.connection);
		}
	}
	return 0;
}

/* 控制端本地快捷键(只在画面有焦点且按着 Ctrl+Alt 时生效) */
static bool IsLocalHotkey(DWORD vk)
{
	if (!s_hk_ctrl || !s_hk_alt) return false;
	if (vk != VK_F11 && vk != VK_F12 && vk != VK_ESCAPE) return false;
	HWND root = GetAncestor(g_view, GA_ROOT);
	if (root != NULL)
	{
		if (vk == VK_F11)
			ExtSetFullScreen(root, InterlockedCompareExchange(&g_fullscreen, 0, 0) == 0);
		else if (vk == VK_F12)
			ExtSetFitMode(root, 0, 0);
		else if (InterlockedCompareExchange(&g_fullscreen, 0, 0) != 0)
			ExtSetFullScreen(root, false);
	}
	return true;
}

static LRESULT CALLBACK ViewKbHookProc(int code, WPARAM wp, LPARAM lp)
{
	if (code != HC_ACTION) return CallNextHookEx(s_kb_hook, code, wp, lp);
	const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)lp;
	if (k == NULL) return CallNextHookEx(s_kb_hook, code, wp, lp);
	const bool down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
	const bool up = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
	if (!down && !up) return CallNextHookEx(s_kb_hook, code, wp, lp);

	const DWORD vk = k->vkCode & 0xFF;
	const bool injected = (k->flags & LLKHF_INJECTED) != 0;
	const bool ext = (k->flags & LLKHF_EXTENDED) != 0;

	if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU)
		s_hk_alt = down;
	else if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL)
		s_hk_ctrl = down;
	else if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT)
		s_hk_shift = down;

	if (injected) return CallNextHookEx(s_kb_hook, code, wp, lp);   /* 本机回放/单机自测的注入不接管 */

	if (up && s_hk_local[vk].exchange(false)) return 1; /* 本地快捷键的抬起 */
	if (up && s_captured[vk].exchange(false)) /* 已转发的按键即使失焦也需要抬起 */
	{
		ExtLocalRecKey((int)vk, false);   /* 录制里补上抬起, 不让录制留下"只按下" */
		KbPush((WORD)vk, (WORD)k->scanCode, true, ext);
		return 1;
	}
	/* 全屏时 Esc 退出全屏(用户习惯); 其他时候 Esc 照常发给远端 */
	if (down && vk == VK_ESCAPE && InterlockedCompareExchange(&g_fullscreen, 0, 0) != 0 &&
		!s_hk_ctrl && !s_hk_alt && !s_hk_shift)
	{
		HWND root = GetAncestor(g_view, GA_ROOT);
		if (root != NULL) ExtSetFullScreen(root, false);
		s_hk_local[vk] = true;   /* 抬起也吞掉 */
		return 1;
	}
	if (!g_connected || InterlockedCompareExchange(&g_input_block, 0, 0) != 0 || !RemoteViewHasFocus())
		return CallNextHookEx(s_kb_hook, code, wp, lp);

	/* Ctrl+Shift+Esc: 全量接管下系统热键收不到, 这里直接在本机拉起任务管理器(不再转发, 免得远端也弹) */
	if (down && vk == VK_ESCAPE && s_hk_ctrl && s_hk_shift)
	{
		static DWORD s_tm_tick = 0;
		if (GetTickCount() - s_tm_tick > 2000)
		{
			s_tm_tick = GetTickCount();
			ShellExecuteA(NULL, "open", "taskmgr.exe", NULL, NULL, SW_SHOWNORMAL);
		}
		s_hk_local[vk] = true;
		return 1;
	}
	if (down && IsLocalHotkey(vk))
	{
		s_hk_local[vk] = true;
		return 1;   /* 本地消费, 不发远端 */
	}
	if (down) s_captured[vk] = true;
	ExtLocalRecKey((int)vk, down);   /* 录制里也包含全量键盘 */
	KbPush((WORD)vk, (WORD)k->scanCode, !down, ext);
	return 1;
}

void ViewInstallKbHook()
{
	if (s_kb_hook != NULL) return;
	if (!s_kbq_ready)
	{
		s_kbq_evt = CreateEventA(NULL, FALSE, FALSE, NULL);
		if (!s_kbq_evt) return;
		InitializeCriticalSection(&s_kbq_lock);
		HANDLE th = CreateThread(NULL, 0, KbSendThread, NULL, 0, NULL);
		if (!th)
		{
			DeleteCriticalSection(&s_kbq_lock);
			CloseHandle(s_kbq_evt);
			s_kbq_evt = NULL;
			return;
		}
		CloseHandle(th);
		s_kbq_ready = true;
	}
	s_kb_hook = SetWindowsHookExA(WH_KEYBOARD_LL, ViewKbHookProc, GetModuleHandleA(NULL), 0);
}

/* 断线/退出: 清掉"按下未抬起"的记账和未发队列, 免得重连后把旧键当长按 */
void ViewReleaseKeys()
{
	for (int i = 0; i < 256; ++i) { s_captured[i] = false; s_hk_local[i] = false; }
	if (s_kbq_ready)
	{
		EnterCriticalSection(&s_kbq_lock);
		s_kbq.clear();
		LeaveCriticalSection(&s_kbq_lock);
	}
}
