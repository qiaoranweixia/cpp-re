// ============================================================
//  client_console.cpp — 控制台缓冲、控件与历史记录
//  (由 client.cpp 拆出; 共享声明见 client_shared.h)
// ============================================================
#include "client_shared.h"
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")

static std::deque<std::string> g_con_lines;      /* 控制台输出(环形) */
static std::deque<std::string> g_cmd_hist;       /* 命令历史 */
static int  g_hist_pos = 0;
static WNDPROC g_cmd_in_old = NULL;

/* ---------------- 控制台缓冲 ---------------- */
void ConPush(const std::string& s)
{
	EnterCriticalSection(&g_state_lock);
	g_con_lines.push_back(s);
	while (g_con_lines.size() > 1000) g_con_lines.pop_front();
	LeaveCriticalSection(&g_state_lock);
	if (g_hwnd != NULL)
		PostMessageA(g_hwnd, WM_APP_CONSOLE, 0, 0);
}
void ConPrint(const char* fmt, ...)
{
	char msg[4000];
	va_list ap;
	va_start(ap, fmt);
	_vsnprintf_s(msg, _TRUNCATE, fmt, ap);
	va_end(ap);
	ConPush(msg);
}
static void ConAllToString(std::string& all)
{
	EnterCriticalSection(&g_state_lock);
	for (size_t i = 0; i < g_con_lines.size(); ++i) { all += g_con_lines[i]; all += "\r\n"; }
	LeaveCriticalSection(&g_state_lock);
}
void ConClear()
{
	EnterCriticalSection(&g_state_lock);
	g_con_lines.clear();
	LeaveCriticalSection(&g_state_lock);
	if (g_hwnd != NULL) PostMessageA(g_hwnd, WM_APP_CONSOLE, 0, 0);
}

void ConRememberCommand(const std::string& line)
{
	if (g_cmd_hist.empty() || g_cmd_hist.back() != line) g_cmd_hist.push_back(line);
	while (g_cmd_hist.size() > 200) g_cmd_hist.pop_front();
	g_hist_pos = (int)g_cmd_hist.size();
}

/* ---------------- 控制台文本刷新到控件 ---------------- */
void ExtConsoleRefresh(HWND hwnd)
{
	std::string all;
	ConAllToString(all);
	HWND ed = GetDlgItem(hwnd, IDC_CMD_OUT);
	if (ed != NULL)
	{
		SetWindowTextA(ed, all.c_str());
		SendMessageA(ed, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
		SendMessageA(ed, EM_SCROLLCARET, 0, 0);
	}
	HWND ed2 = GetDlgItem(hwnd, IDC_TOOL_OUT);
	if (ed2 != NULL)
	{
		std::string tail = all;
		if (tail.size() > 2000)
			tail = tail.substr(tail.size() - 2000);
		SetWindowTextA(ed2, tail.c_str());
		SendMessageA(ed2, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
		SendMessageA(ed2, EM_SCROLLCARET, 0, 0);
	}
}

/* ---------------- 命令输入框: 上/下键翻历史 ---------------- */
LRESULT CALLBACK ExtCmdInProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_KEYDOWN)
	{
		if (wp == VK_UP || wp == VK_DOWN)
		{
			int n = (int)g_cmd_hist.size();
			if (n > 0)
			{
				if (wp == VK_UP)
				{
					if (g_hist_pos > 0)
						g_hist_pos--;
				}
				else if (g_hist_pos < n)
				{
					g_hist_pos++;
				}
				const char* t = (g_hist_pos >= 0 && g_hist_pos < n) ? g_cmd_hist[(size_t)g_hist_pos].c_str() : "";
				SetWindowTextA(hwnd, t);
				SendMessageA(hwnd, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
			}
			return 0;
		}
		if (wp == VK_RETURN)
		{
			char buf[2048] = { 0 };
			GetWindowTextA(hwnd, buf, sizeof(buf) - 1);
			SetWindowTextA(hwnd, "");
			std::string line = ExtTrim(std::string(buf));
			if (!line.empty())
				ExtRunCommand(line);
			return 0;
		}
	}
	if (g_cmd_in_old != NULL)
		return CallWindowProcA(g_cmd_in_old, hwnd, msg, wp, lp);
	return DefWindowProcA(hwnd, msg, wp, lp);
}

/* 命令输入框子类化(上/下键翻历史): 由 UI 创建控件后调用一次 */
void ExtConsoleHook(HWND hwnd)
{
	g_cmd_in_old = (WNDPROC)SetWindowLongPtrA(GetDlgItem(hwnd, IDC_CMD_IN), GWLP_WNDPROC, (LONG_PTR)ExtCmdInProc);
}

