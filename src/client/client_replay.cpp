#include "client_shared.h"
#include "client_recording_internal.h"
#include <utility>

struct ExtKeyMap { const char* name; int vk; };
static const ExtKeyMap kKeys[] =
{
	{ "back", VK_BACK }, { "backspace", VK_BACK }, { "tab", VK_TAB }, { "enter", VK_RETURN },
	{ "return", VK_RETURN }, { "shift", VK_SHIFT }, { "ctrl", VK_CONTROL }, { "control", VK_CONTROL },
	{ "alt", VK_MENU }, { "menu", VK_MENU }, { "pause", VK_PAUSE }, { "caps", VK_CAPITAL },
	{ "esc", VK_ESCAPE }, { "escape", VK_ESCAPE }, { "space", VK_SPACE }, { "pageup", VK_PRIOR },
	{ "pagedown", VK_NEXT }, { "end", VK_END }, { "home", VK_HOME }, { "left", VK_LEFT },
	{ "up", VK_UP }, { "right", VK_RIGHT }, { "down", VK_DOWN }, { "insert", VK_INSERT },
	{ "delete", VK_DELETE }, { "del", VK_DELETE }, { "win", VK_LWIN }, { "lwin", VK_LWIN },
	{ "num0", VK_NUMPAD0 }, { "num1", VK_NUMPAD1 }, { "num2", VK_NUMPAD2 }, { "num3", VK_NUMPAD3 },
	{ "num4", VK_NUMPAD4 }, { "num5", VK_NUMPAD5 }, { "num6", VK_NUMPAD6 }, { "num7", VK_NUMPAD7 },
	{ "num8", VK_NUMPAD8 }, { "num9", VK_NUMPAD9 }
};

struct ExtReplayCtx { std::string text; bool local; ULONGLONG connection; };

int ExtVkFromName(const std::string& raw)
{
	std::string n = ExtLower(raw);
	if (n.size() >= 2 && n[0] == 'f')
	{
		int idx = atoi(n.c_str() + 1);
		if (idx >= 1 && idx <= 12) return VK_F1 + idx - 1;
	}
	if (n.size() == 1)
	{
		char c = n[0];
		if (c >= 'a' && c <= 'z') return (int)(c - 'a' + 'A');
		if (c >= '0' && c <= '9') return (int)c;
	}
	for (size_t i = 0; i < sizeof(kKeys) / sizeof(kKeys[0]); ++i)
		if (n == kKeys[i].name) return kKeys[i].vk;
	if (n.compare(0, 2, "0x") == 0)
	{
		int v = (int)strtol(n.c_str() + 2, NULL, 16);
		if (v > 0 && v < 256) return v;
	}
	return 0;
}

void ExtSendKey(int vk, bool up, ULONGLONG connection)
{
	KeyBoard kb;
	memset(&kb, 0, sizeof(kb));
	kb.virtual_code = vk;
	kb.key_status = up ? RC_KEY_UP : RC_KEY_DOWN;
	SendCmdPacket(CMD_KEYBOARD, (char*)&kb, sizeof(kb), connection);
}

int ExtSendTextAscii(const std::string& text, bool& hasNonAscii)
{
	int sent = 0;
	hasNonAscii = false;
	for (size_t i = 0; i < text.size(); ++i)
	{
		unsigned char c = (unsigned char)text[i];
		if (c >= 0x80) { hasNonAscii = true; continue; }
		short vk = VkKeyScanA((char)c);
		if (vk == -1) continue;
		int code = vk & 0xFF;
		bool shift = (vk & 0x100) != 0;
		if (shift) ExtSendKey(VK_SHIFT, false);
		ExtSendKey(code, false);
		ExtSendKey(code, true);
		if (shift) ExtSendKey(VK_SHIFT, true);
		sent++;
	}
	return sent;
}

volatile LONG g_input_block = 0;

namespace
{
enum ReplayState : LONG { ReplayIdle, ReplayRunning, ReplayCanceled };
volatile LONG replayState = ReplayIdle;
volatile LONG playTarget = 0;

struct ReplayCompletion
{
	~ReplayCompletion()
	{
		InterlockedExchange(&g_input_block, 0);
		InterlockedExchange(&replayState, ReplayIdle);
	}
};

bool IsReplayCanceled()
{
	return InterlockedCompareExchange(&replayState, ReplayIdle, ReplayIdle) == ReplayCanceled;
}

bool WaitForReplayDelay(DWORD milliseconds)
{
	const ULONGLONG deadline = GetTickCount64() + milliseconds;
	while (!IsReplayCanceled())
	{
		const ULONGLONG now = GetTickCount64();
		if (now >= deadline)
			return true;
		const ULONGLONG remaining = deadline - now;
		Sleep(static_cast<DWORD>(remaining < 25 ? remaining : 25));
	}
	return false;
}
}

void ExtRecSetPlayTarget(int dst)
{
	InterlockedExchange(&playTarget, dst ? 1 : 0);
}

bool ExtCancelReplay()
{
	return InterlockedCompareExchange(&replayState, ReplayCanceled, ReplayRunning) != ReplayIdle;
}

/* ---- 回放到控制端: 用 SendInput 在本机重演(坐标按录制时的被控端画面尺寸等比换算) ---- */
static void LocalInjectMove(int x, int y, int recW, int recH)
{
	const int sx = GetSystemMetrics(SM_CXVIRTUALSCREEN);
	const int sy = GetSystemMetrics(SM_CYVIRTUALSCREEN);
	long ax = x, ay = y;
	if (recW > 0 && recH > 0 && sx > 0 && sy > 0)
	{
		ax = (long)((long long)x * sx / recW);
		ay = (long)((long long)y * sy / recH);
	}
	if (ax < 0) ax = 0;
	if (ay < 0) ay = 0;
	if (ax > sx - 1) ax = sx - 1;
	if (ay > sy - 1) ay = sy - 1;
	INPUT in;
	memset(&in, 0, sizeof(in));
	in.type = INPUT_MOUSE;
	in.mi.dx = (LONG)((long long)ax * 65535 / (sx > 1 ? sx - 1 : 1));
	in.mi.dy = (LONG)((long long)ay * 65535 / (sy > 1 ? sy - 1 : 1));
	in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
	SendInput(1, &in, sizeof(in));
}

static void LocalInjectBtn(int btn, int down)
{
	INPUT in;
	memset(&in, 0, sizeof(in));
	in.type = INPUT_MOUSE;
	if (down)
		in.mi.dwFlags = (btn == 0) ? MOUSEEVENTF_LEFTDOWN : ((btn == 1) ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_MIDDLEDOWN);
	else
		in.mi.dwFlags = (btn == 0) ? MOUSEEVENTF_LEFTUP : ((btn == 1) ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_MIDDLEUP);
	SendInput(1, &in, sizeof(in));
}

static void LocalInjectWheel(int delta)
{
	INPUT in;
	memset(&in, 0, sizeof(in));
	in.type = INPUT_MOUSE;
	in.mi.dwFlags = MOUSEEVENTF_WHEEL;
	in.mi.mouseData = (DWORD)delta;
	SendInput(1, &in, sizeof(in));
}

static void LocalInjectKey(int vk, int down)
{
	INPUT in;
	memset(&in, 0, sizeof(in));
	in.type = INPUT_KEYBOARD;
	in.ki.wVk = (WORD)(vk & 0xFF);
	in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
	SendInput(1, &in, sizeof(in));
}

DWORD WINAPI ExtReplayThread(LPVOID param)
{
	const ReplayCompletion completion;
	auto* context = static_cast<ExtReplayCtx*>(param);
	const std::string text = std::move(context->text);
	const bool local = context->local;
	const ULONGLONG connection = context->connection;
	delete context;

	if (!local && (!g_connected || ClientConnection() != connection))
	{ ConPrint("  回放失败: 原连接已关闭"); return 0; }

	struct Ev { unsigned int t; int kind; int x; int y; int btn; int vk; int down; int delta; };
	int recW = 0, recH = 0;    /* 录制时的被控端画面尺寸(本机回放时换算坐标用) */
	int nMouse = 0, nKey = 0;  /* 事件构成: 便于回答"为什么键盘没反应" */
	std::vector<Ev> evs;
	size_t pos = 0;
	while (pos < text.size() && !IsReplayCanceled())
	{
		size_t nl = text.find('\n', pos);
		std::string ln = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
		pos = (nl == std::string::npos) ? text.size() : nl + 1;
		ln = ExtTrim(ln);
		if (ln.empty()) continue;
		if (ln[0] == '#')      /* 头信息: #screen\t<宽>\t<高> */
		{
			if (ln.compare(0, 7, "#screen") == 0)
			{
				std::vector<std::string> hf;
				size_t p3 = 0;
				while (p3 <= ln.size())
				{
					size_t tb = ln.find('\t', p3);
					hf.push_back((tb == std::string::npos) ? ln.substr(p3) : ln.substr(p3, tb - p3));
					if (tb == std::string::npos) break;
					p3 = tb + 1;
				}
				if (hf.size() >= 3) { recW = atoi(hf[1].c_str()); recH = atoi(hf[2].c_str()); }
			}
			continue;
		}
		if (ln.size() < 2 || ln[0] != 't' || ln[1] != '=') continue;
		std::vector<std::string> f;
		size_t p2 = 0;
		while (p2 <= ln.size())
		{
			size_t tb = ln.find('\t', p2);
			f.push_back(ExtTrim((tb == std::string::npos) ? ln.substr(p2) : ln.substr(p2, tb - p2)));
			if (tb == std::string::npos) break;
			p2 = tb + 1;
		}
		if (f.size() < 3) continue;
		Ev e;
		memset(&e, 0, sizeof(e));
		e.t = (unsigned int)strtoul(f[0].c_str() + 2, NULL, 10);
		if (f[1] == "mouse" && f.size() >= 5 && f[2] == "move")
		{
			e.kind = 0; e.x = atoi(f[3].c_str()); e.y = atoi(f[4].c_str());
			evs.push_back(e);
			nMouse++;
		}
		else if (f[1] == "mouse" && f.size() >= 6 && f[2] == "wheel")
		{
			e.kind = 3; e.delta = atoi(f[3].c_str()); e.x = atoi(f[4].c_str()); e.y = atoi(f[5].c_str());
			evs.push_back(e);
			nMouse++;
		}
		else if (f[1] == "mouse" && f.size() >= 6 &&
		         (f[2] == "left" || f[2] == "right" || f[2] == "middle"))
		{
			e.kind = 1;
			e.btn = (f[2] == "left") ? 0 : ((f[2] == "right") ? 1 : 2);
			e.down = (f[3] == "down") ? 1 : 0;
			e.x = atoi(f[4].c_str()); e.y = atoi(f[5].c_str());
			evs.push_back(e);
			nMouse++;
		}
		else if (f[1] == "key" && f.size() >= 4)
		{
			e.kind = 2;
			e.vk = (int)strtol(f[2].c_str(), NULL, 16);
			e.down = (f[3] == "down") ? 1 : 0;
			evs.push_back(e);
			nKey++;
		}
	}
	if (IsReplayCanceled())
	{
		SetRecordingStatus("状态: 回放已取消");
		ConPrint("  回放已取消");
		return 0;
	}
	if (evs.empty()) { ConPrint("  回放失败: 没有可解析的事件"); return 0; }

	bool canceled = false;
	if (local)
	{
		InterlockedExchange(&g_input_block, 1);   /* 本机回放: 注入的输入不再转发/录制到远端 */
		SetRecordingStatus("状态: 回放中(控制端本机) ...");
		ConPrint("  回放开始(控制端本机): %d 个事件(鼠标 %d / 键盘 %d), 0.5 秒后执行(点「停止」可取消)",
			(int)evs.size(), nMouse, nKey);
		ConPrint("  提示: 会真实操作本机鼠标键盘, 请先把目标窗口切到前台");
		canceled = !WaitForReplayDelay(500);
	}
	else
	{
		SetRecordingStatus("状态: 回放中(被控端) ...");
		ConPrint("  回放开始(被控端): %d 个事件(鼠标 %d / 键盘 %d)(点「停止」可取消)",
			(int)evs.size(), nMouse, nKey);
		if (nKey == 0)
			ConPrint("  提示: 这段录制里没有键盘事件 —— 录制时请先点一下远程画面(让键盘焦点在画面上), 并勾选「键盘」");
	}

	unsigned int prev = 0;
	int done = 0;
	for (size_t i = 0; i < evs.size() && !canceled; ++i)
	{
		if (!local && (!g_connected || ClientConnection() != connection)) { canceled = true; break; }
		unsigned int dt = (evs[i].t > prev) ? (evs[i].t - prev) : 0;
		prev = evs[i].t;
		if (!WaitForReplayDelay(dt > 3000 ? 3000 : dt)) { canceled = true; break; }
		if (!local && (!g_connected || ClientConnection() != connection)) { canceled = true; break; }
		if (evs[i].kind == 0)
		{
			if (local)
				LocalInjectMove(evs[i].x, evs[i].y, recW, recH);
			else
			{
				Mouse m; memset(&m, 0, sizeof(m));
				m.action = MOUSE_MOVE; m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y;
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m), connection);
			}
		}
		else if (evs[i].kind == 1)
		{
			if (local)
			{
				LocalInjectMove(evs[i].x, evs[i].y, recW, recH);
				LocalInjectBtn(evs[i].btn, evs[i].down);
			}
			else
			{
				Mouse m; memset(&m, 0, sizeof(m));
				m.action = MOUSE_MOVE; m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y;
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m), connection);
				memset(&m, 0, sizeof(m));
				if (evs[i].btn == 0) m.action = evs[i].down ? MOUSE_LDOWN : MOUSE_LUP;
				else if (evs[i].btn == 1) m.action = evs[i].down ? MOUSE_RDOWN : MOUSE_RUP;
				else m.action = evs[i].down ? MOUSE_MDOWN : MOUSE_MUP;
				m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y;
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m), connection);
			}
		}
		else if (evs[i].kind == 3)
		{
			if (local)
			{
				LocalInjectMove(evs[i].x, evs[i].y, recW, recH);
				LocalInjectWheel(evs[i].delta);
			}
			else
			{
				Mouse m; memset(&m, 0, sizeof(m));
				m.action = MOUSE_MOVE; m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y;
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m), connection);
				memset(&m, 0, sizeof(m));
				m.action = MOUSE_WHEEL; m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y; m.delta = evs[i].delta;
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m), connection);
			}
		}
		else
		{
			if (local)
				LocalInjectKey(evs[i].vk, evs[i].down);
			else
				ExtSendKey(evs[i].vk, evs[i].down == 0, connection);
		}
		done++;
	}
	char st[200];
	_snprintf_s(st, _TRUNCATE, canceled ? "状态: 回放已取消(%d/%d)" : "状态: 回放结束(%d 个事件)",
		done, (int)evs.size());
	SetRecordingStatus(st);
	ConPrint(canceled ? "  回放已取消: 已发送 %d/%d 个事件" : "  回放结束: 已发送 %d 个事件",
		done, (int)evs.size());
	return 0;
}

void ExtReplayStart()
{
	if (g_rec_text.empty())
	{
		ConPrint("  还没有录制数据(先点「开始录制」或输入 rec 10)");
		return;
	}
	auto* context = new ExtReplayCtx{ g_rec_text, InterlockedCompareExchange(&playTarget, 0, 0) != 0, ClientConnection() };
	if (InterlockedCompareExchange(&replayState, ReplayRunning, ReplayIdle) != ReplayIdle)
	{
		delete context;
		ConPrint("  正在回放中");
		return;
	}

	HANDLE worker = CreateThread(nullptr, 0, ExtReplayThread, context, 0, nullptr);
	if (worker)
		CloseHandle(worker);
	else
	{
		delete context;
		InterlockedExchange(&replayState, ReplayIdle);
		ConPrint("  创建回放线程失败");
	}
}
