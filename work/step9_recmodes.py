# -*- coding: utf-8 -*-
"""client_replay.cpp: 录制端(控制端/被控端) + 回放端(被控端/控制端本机 SendInput)。"""
import sys

P = r"src\client\client_replay.cpp"

STATE_ANCHOR = "static int  g_lrec_flags = 0;"
STATE_ADD = """static int  g_lrec_flags = 0;
static volatile LONG g_rec_src = 0;       /* 0=控制端录制(本机操作) 1=被控端录制(远端采样) */
static volatile LONG g_play_dst = 0;      /* 0=回放到被控端 1=回放到控制端(本机执行) */
volatile LONG g_input_block = 0;          /* 控制端本机回放期间: 屏蔽向被控端转发/录制 */
static int g_rec_mode = 0;                /* 本次录制实际用的端(0=控制端 1=被控端) */

void ExtRecSetSource(int src)
{
	InterlockedExchange(&g_rec_src, src ? 1 : 0);
}

void ExtRecSetPlayTarget(int dst)
{
	InterlockedExchange(&g_play_dst, dst ? 1 : 0);
}"""

NEW_TAIL = """\
void ExtStartRecord(int seconds, int flags)
{
	if (seconds < 1) seconds = 1;
	if (seconds > 3600) seconds = 3600;
	if (flags == 0) flags = RC_REC_MOUSE | RC_REC_KEY;
	g_lrec_flags = flags;
	g_lrec_ms = seconds * 1000;
	g_rec_text.clear();
	g_rec_expect = false;
	InterlockedExchange(&g_replay_stop, 0);
	g_rec_mode = InterlockedCompareExchange(&g_rec_src, 0, 0) ? 1 : 0;
	LRecShowText();

	if (g_rec_mode == 1)   /* 被控端采样: 录远端机器上的真实键鼠 */
	{
		if (!g_connected) { ConPrint("  录制失败: 连接被控端后才能在被控端录制"); return; }
		InputRecReq req;
		memset(&req, 0, sizeof(req));
		req.flags = flags;
		req.duration_ms = seconds * 1000;
		req.sample_ms = 15;
		req.stop = 0;
		g_rec_expect = true;
		SendCmdPacket(CMD_INPUT_REC, (char*)&req, sizeof(req));
		LRecSetStatus("状态: 录制中(被控端采样) ...");
		ConPrint("  开始录制 %d 秒(被控端鼠标%s 键盘%s): 期间请在被控端机器上操作", seconds,
			(flags & RC_REC_MOUSE) ? "√" : "×", (flags & RC_REC_KEY) ? "√" : "×");
		return;
	}

	/* 控制端录制: 记录本机在远程画面上的操作; 开头记一行画面尺寸, 供本机回放时换算坐标 */
	{
		int rw = 0, rh = 0;
		EnterCriticalSection(&g_state_lock);
		if (!g_image.IsNull()) { rw = g_image.GetWidth(); rh = g_image.GetHeight(); }
		LeaveCriticalSection(&g_state_lock);
		if (rw > 0 && rh > 0)
		{
			char hd[64];
			_snprintf_s(hd, _TRUNCATE, "#screen\\t%d\\t%d\\n", rw, rh);
			g_rec_text += hd;
		}
	}
	g_lrec_t0 = GetTickCount64();
	InterlockedExchange(&g_lrec_on, 1);
	LRecSetStatus("状态: 录制中(控制端操作) ...");
	ConPrint("  开始录制 %d 秒(控制端鼠标%s 键盘%s): 请在本机的远程画面上操作", seconds,
		(flags & RC_REC_MOUSE) ? "√" : "×", (flags & RC_REC_KEY) ? "√" : "×");
	if (!g_connected)
		ConPrint("  提示: 当前未连接被控端, 录制仍在进行, 但回放到被控端前需要先连接");
}

void ExtStopRecord()
{
	if (InterlockedExchange(&g_lrec_on, 0) != 0)
	{
		char st[128];
		_snprintf_s(st, _TRUNCATE, "状态: 已完成 (%d 字节)", (int)g_rec_text.size());
		LRecSetStatus(st);
		LRecShowText();
		ConPrint("  录制完成: %d 字节(可用「回放」重演或「保存文件」)", (int)g_rec_text.size());
		return;
	}
	if (g_rec_mode == 1 && g_rec_expect)
	{
		InputRecReq req;
		memset(&req, 0, sizeof(req));
		req.stop = 1;
		SendCmdPacket(CMD_INPUT_REC, (char*)&req, sizeof(req));
		ConPrint("  已请求停止录制(等被控端回传数据)");
		return;
	}
	if (InterlockedCompareExchange(&g_replay_on, 0, 0) != 0)
	{
		InterlockedExchange(&g_replay_stop, 1);
		ConPrint("  已请求取消回放 ...");
		return;
	}
	ConPrint("  当前没有进行中的录制或回放");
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
	ExtReplayCtx* ctx = (ExtReplayCtx*)param;
	std::string text = ctx->text;
	delete ctx;

	const bool local = (InterlockedCompareExchange(&g_play_dst, 0, 0) != 0);
	if (!local && !g_connected) { ConPrint("  回放失败: 未连接(回放到被控端需要连接)"); return 0; }

	struct Ev { unsigned int t; int kind; int x; int y; int btn; int vk; int down; int delta; };
	int recW = 0, recH = 0;    /* 录制时的被控端画面尺寸(本机回放时换算坐标用) */
	std::vector<Ev> evs;
	size_t pos = 0;
	while (pos < text.size())
	{
		size_t nl = text.find('\\n', pos);
		std::string ln = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
		pos = (nl == std::string::npos) ? text.size() : nl + 1;
		ln = ExtTrim(ln);
		if (ln.empty()) continue;
		if (ln[0] == '#')      /* 头信息: #screen\\t<宽>\\t<高> */
		{
			if (ln.compare(0, 7, "#screen") == 0)
			{
				std::vector<std::string> hf;
				size_t p3 = 0;
				while (p3 <= ln.size())
				{
					size_t tb = ln.find('\\t', p3);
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
			size_t tb = ln.find('\\t', p2);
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
		}
		else if (f[1] == "mouse" && f.size() >= 6 && f[2] == "wheel")
		{
			e.kind = 3; e.delta = atoi(f[3].c_str()); e.x = atoi(f[4].c_str()); e.y = atoi(f[5].c_str());
			evs.push_back(e);
		}
		else if (f[1] == "mouse" && f.size() >= 6 &&
		         (f[2] == "left" || f[2] == "right" || f[2] == "middle"))
		{
			e.kind = 1;
			e.btn = (f[2] == "left") ? 0 : ((f[2] == "right") ? 1 : 2);
			e.down = (f[3] == "down") ? 1 : 0;
			e.x = atoi(f[4].c_str()); e.y = atoi(f[5].c_str());
			evs.push_back(e);
		}
		else if (f[1] == "key" && f.size() >= 4)
		{
			e.kind = 2;
			e.vk = (int)strtol(f[2].c_str(), NULL, 16);
			e.down = (f[3] == "down") ? 1 : 0;
			evs.push_back(e);
		}
	}
	if (evs.empty()) { ConPrint("  回放失败: 没有可解析的事件"); return 0; }

	InterlockedExchange(&g_replay_stop, 0);
	InterlockedExchange(&g_replay_on, 1);
	if (local)
	{
		InterlockedExchange(&g_input_block, 1);   /* 本机回放: 注入的输入不再转发/录制到远端 */
		LRecSetStatus("状态: 回放中(控制端本机) ...");
		ConPrint("  回放开始(控制端本机): %d 个事件, 0.5 秒后执行(点「停止」可取消)", (int)evs.size());
		ConPrint("  提示: 会真实操作本机鼠标键盘, 请先把目标窗口切到前台");
		Sleep(500);
	}
	else
	{
		LRecSetStatus("状态: 回放中(被控端) ...");
		ConPrint("  回放开始(被控端): %d 个事件(点「停止」可取消)", (int)evs.size());
	}

	unsigned int prev = 0;
	int done = 0;
	bool canceled = false;
	for (size_t i = 0; i < evs.size(); ++i)
	{
		if (!local && !g_connected) break;
		if (InterlockedCompareExchange(&g_replay_stop, 0, 0) != 0) { canceled = true; break; }
		unsigned int dt = (evs[i].t > prev) ? (evs[i].t - prev) : 0;
		prev = evs[i].t;
		if (dt > 0) Sleep(dt > 3000 ? 3000 : dt);
		if (evs[i].kind == 0)
		{
			if (local)
				LocalInjectMove(evs[i].x, evs[i].y, recW, recH);
			else
			{
				Mouse m; memset(&m, 0, sizeof(m));
				m.action = MOUSE_MOVE; m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y;
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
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
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
				memset(&m, 0, sizeof(m));
				if (evs[i].btn == 0) m.action = evs[i].down ? MOUSE_LDOWN : MOUSE_LUP;
				else if (evs[i].btn == 1) m.action = evs[i].down ? MOUSE_RDOWN : MOUSE_RUP;
				else m.action = evs[i].down ? MOUSE_MDOWN : MOUSE_MUP;
				m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y;
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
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
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
				memset(&m, 0, sizeof(m));
				m.action = MOUSE_WHEEL; m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y; m.delta = evs[i].delta;
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
			}
		}
		else
		{
			if (local)
				LocalInjectKey(evs[i].vk, evs[i].down);
			else
				ExtSendKey(evs[i].vk, evs[i].down == 0);
		}
		done++;
	}
	InterlockedExchange(&g_input_block, 0);
	InterlockedExchange(&g_replay_on, 0);
	char st[200];
	_snprintf_s(st, _TRUNCATE, canceled ? "状态: 回放已取消(%d/%d)" : "状态: 回放结束(%d 个事件)",
		done, (int)evs.size());
	LRecSetStatus(st);
	ConPrint(canceled ? "  回放已取消: 已发送 %d/%d 个事件" : "  回放结束: 已发送 %d 个事件",
		done, (int)evs.size());
	return 0;
}

void ExtReplayStart()
{
	if (g_rec_text.empty()) { ConPrint("  还没有录制数据(先点「开始录制」或输入 rec 10)"); return; }
	if (InterlockedCompareExchange(&g_replay_on, 0, 0) != 0) { ConPrint("  正在回放中"); return; }
	ExtReplayCtx* ctx = new ExtReplayCtx();
	ctx->text = g_rec_text;
	DWORD tid = 0;
	HANDLE h = CreateThread(NULL, 0, ExtReplayThread, ctx, 0, &tid);
	if (h != NULL) CloseHandle(h);
	else { delete ctx; ConPrint("  创建回放线程失败"); }
}
"""


def main():
    text = open(P, "r", encoding="utf-8-sig", newline="").read()
    assert STATE_ANCHOR in text, "state anchor not found"
    text = text.replace(STATE_ANCHOR, STATE_ADD, 1)
    marker = "void ExtStartRecord(int seconds, int flags)"
    idx = text.find(marker)
    assert idx > 0, "ExtStartRecord not found"
    tail = NEW_TAIL.replace("\n", "\r\n")
    out = text[:idx] + tail
    open(P, "w", encoding="utf-8-sig", newline="").write(out)
    print("client_replay.cpp: %d -> %d chars" % (len(text), len(out)))


if __name__ == "__main__":
    sys.exit(main())
