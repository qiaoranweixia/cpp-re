# -*- coding: utf-8 -*-
"""client_replay.cpp: 把"被控端录制"改成"控制端本地录制 + 控制端回放"。

录制格式(与既有解析器兼容, 新增滚轮):
  t=<ms>\tmouse\tmove\t<x>\t<y>
  t=<ms>\tmouse\t<left|right|middle>\t<down|up>\t<x>\t<y>
  t=<ms>\tmouse\twheel\t<delta>\t<x>\t<y>
  t=<ms>\tkey\t<VK hex>\t<down|up>
CRLF 文件, 用字符串替换改写尾部三个函数并追加录制器。
"""
import sys

P = r"src\client\client_replay.cpp"

NEW_TAIL = """\
/* ============================================================
 *  键鼠录制/回放 —— 全部在控制端完成:
 *    录制: 记录本机在远程画面上的鼠标/键盘(即实际发给被控端的那一份),
 *    回放: 解析录制文本, 按原时序由控制端逐条发往被控端("停止"可取消)。
 *  文本格式(每行一个事件, \\t 分隔):
 *    t=<毫秒>\\tmouse\\tmove\\t<x>\\t<y>
 *    t=<毫秒>\\tmouse\\t<left|right|middle>\\t<down|up>\\t<x>\\t<y>
 *    t=<毫秒>\\tmouse\\twheel\\t<delta>\\t<x>\\t<y>
 *    t=<毫秒>\\tkey\\t<VK十六进制>\\t<down|up>
 * ============================================================ */
static volatile LONG g_lrec_on = 0;       /* 正在本地录制 */
static volatile LONG g_replay_on = 0;     /* 正在回放 */
static volatile LONG g_replay_stop = 0;   /* 取消回放 */
static ULONGLONG g_lrec_t0 = 0;
static int  g_lrec_ms = 0;                /* 录制时长(到时自动停) */
static int  g_lrec_flags = 0;

static void LRecSetStatus(const char* text)
{
	HWND st = (g_hwnd != NULL) ? GetDlgItem(g_hwnd, IDC_REC_STATUS) : NULL;
	if (st != NULL) SetWindowTextA(st, text);
}

static void LRecShowText()
{
	HWND ed = (g_hwnd != NULL) ? GetDlgItem(g_hwnd, IDC_EDIT_RECOUT) : NULL;
	if (ed != NULL)
	{
		SetWindowTextA(ed, g_rec_text.c_str());
		SendMessageA(ed, EM_SETSEL, (WPARAM)-1, -1);
		SendMessageA(ed, EM_SCROLLCARET, 0, 0);
	}
}

/* 画面窗口每发一个鼠标事件就往录制缓冲里记一行(x,y 已是被控端坐标) */
void ExtLocalRecMouse(int action, int x, int y, int delta)
{
	if (InterlockedCompareExchange(&g_lrec_on, 0, 0) == 0 || !(g_lrec_flags & RC_REC_MOUSE))
		return;
	char line[96];
	const unsigned int t = (unsigned int)(GetTickCount64() - g_lrec_t0);
	switch (action)
	{
	case MOUSE_MOVE:
		_snprintf_s(line, _TRUNCATE, "t=%u\\tmouse\\tmove\\t%d\\t%d\\n", t, x, y);
		break;
	case MOUSE_LDOWN: case MOUSE_LUP:
	case MOUSE_RDOWN: case MOUSE_RUP:
	case MOUSE_MDOWN: case MOUSE_MUP:
	{
		const char* btn = (action == MOUSE_LDOWN || action == MOUSE_LUP) ? "left"
		                : ((action == MOUSE_RDOWN || action == MOUSE_RUP) ? "right" : "middle");
		const char* dn = (action == MOUSE_LDOWN || action == MOUSE_RDOWN || action == MOUSE_MDOWN) ? "down" : "up";
		_snprintf_s(line, _TRUNCATE, "t=%u\\tmouse\\t%s\\t%s\\t%d\\t%d\\n", t, btn, dn, x, y);
		break;
	}
	case MOUSE_WHEEL: case MOUSE_HWHEEL:
		_snprintf_s(line, _TRUNCATE, "t=%u\\tmouse\\twheel\\t%d\\t%d\\t%d\\n", t, delta, x, y);
		break;
	default:
		return;   /* 双击/侧键不单独记: 回放时按 down/up 依次还原 */
	}
	g_rec_text += line;
}

void ExtLocalRecKey(int vk, bool down)
{
	if (InterlockedCompareExchange(&g_lrec_on, 0, 0) == 0 || !(g_lrec_flags & RC_REC_KEY))
		return;
	if (vk <= 0 || vk > 0xFF)
		return;
	char line[64];
	const unsigned int t = (unsigned int)(GetTickCount64() - g_lrec_t0);
	_snprintf_s(line, _TRUNCATE, "t=%u\\tkey\\t%02X\\t%s\\n", t, (unsigned)vk, down ? "down" : "up");
	g_rec_text += line;
}

/* 到时自动停(主窗口 WM_TIMER 每 0.5s 调用一次) */
void ExtLocalRecTick()
{
	if (InterlockedCompareExchange(&g_lrec_on, 0, 0) == 0 || g_lrec_ms <= 0)
		return;
	if (GetTickCount64() - g_lrec_t0 < (ULONGLONG)g_lrec_ms)
		return;
	InterlockedExchange(&g_lrec_on, 0);
	char st[128];
	_snprintf_s(st, _TRUNCATE, "状态: 已完成 (%d 字节, 到时自动停止)", (int)g_rec_text.size());
	LRecSetStatus(st);
	LRecShowText();
	ConPrint("  录制完成: %d 字节(可用「回放」重演或「保存文件」)", (int)g_rec_text.size());
}

void ExtStartRecord(int seconds, int flags)
{
	if (seconds < 1) seconds = 1;
	if (seconds > 3600) seconds = 3600;
	if (flags == 0) flags = RC_REC_MOUSE | RC_REC_KEY;
	g_lrec_flags = flags;
	g_lrec_ms = seconds * 1000;
	g_lrec_t0 = GetTickCount64();
	g_rec_text.clear();
	g_rec_expect = false;
	InterlockedExchange(&g_replay_stop, 0);
	InterlockedExchange(&g_lrec_on, 1);
	LRecSetStatus("状态: 录制中 ...");
	LRecShowText();
	ConPrint("  开始录制 %d 秒 (鼠标%s 键盘%s): 请在本机的远程画面上操作", seconds,
		(flags & RC_REC_MOUSE) ? "√" : "×", (flags & RC_REC_KEY) ? "√" : "×");
	if (!g_connected)
		ConPrint("  提示: 当前未连接被控端, 录制仍在进行, 但要连接后才能回放");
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
	if (InterlockedCompareExchange(&g_replay_on, 0, 0) != 0)
	{
		InterlockedExchange(&g_replay_stop, 1);
		ConPrint("  已请求取消回放 ...");
		return;
	}
	ConPrint("  当前没有进行中的录制或回放");
}

DWORD WINAPI ExtReplayThread(LPVOID param)
{
	ExtReplayCtx* ctx = (ExtReplayCtx*)param;
	std::string text = ctx->text;
	delete ctx;
	if (!g_connected) { ConPrint("  回放失败: 未连接"); return 0; }

	struct Ev { unsigned int t; int kind; int x; int y; int btn; int vk; int down; int delta; };
	std::vector<Ev> evs;
	size_t pos = 0;
	while (pos < text.size())
	{
		size_t nl = text.find('\\n', pos);
		std::string ln = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
		pos = (nl == std::string::npos) ? text.size() : nl + 1;
		ln = ExtTrim(ln);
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
	LRecSetStatus("状态: 回放中 ...");
	ConPrint("  回放开始: %d 个事件(点「停止」可取消)", (int)evs.size());
	unsigned int prev = 0;
	int done = 0;
	bool canceled = false;
	for (size_t i = 0; i < evs.size(); ++i)
	{
		if (!g_connected) break;
		if (InterlockedCompareExchange(&g_replay_stop, 0, 0) != 0) { canceled = true; break; }
		unsigned int dt = (evs[i].t > prev) ? (evs[i].t - prev) : 0;
		prev = evs[i].t;
		if (dt > 0) Sleep(dt > 3000 ? 3000 : dt);
		if (evs[i].kind == 0)
		{
			Mouse m; memset(&m, 0, sizeof(m));
			m.action = MOUSE_MOVE; m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y;
			SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
		}
		else if (evs[i].kind == 1)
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
		else if (evs[i].kind == 3)
		{
			Mouse m; memset(&m, 0, sizeof(m));
			m.action = MOUSE_MOVE; m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y;
			SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
			memset(&m, 0, sizeof(m));
			m.action = MOUSE_WHEEL; m.ptXY.x = evs[i].x; m.ptXY.y = evs[i].y; m.delta = evs[i].delta;
			SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
		}
		else
		{
			ExtSendKey(evs[i].vk, evs[i].down == 0);
		}
		done++;
	}
	InterlockedExchange(&g_replay_on, 0);
	char st[160];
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
    marker = "DWORD WINAPI ExtReplayThread(LPVOID param)"
    idx = text.find(marker)
    assert idx > 0, "ExtReplayThread not found"
    tail = NEW_TAIL.replace("\n", "\r\n")
    out = text[:idx] + tail
    open(P, "w", encoding="utf-8-sig", newline="").write(out)
    print("client_replay.cpp rewritten: %d -> %d chars" % (len(text), len(out)))


if __name__ == "__main__":
    sys.exit(main())
