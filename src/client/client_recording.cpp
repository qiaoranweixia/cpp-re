#include "client_shared.h"
#include "client_recording_internal.h"

void ExtRecAppend(const std::string& block, bool last)
{
	g_rec_text += block;
	if (last)
	{
		ConPrint("  录制数据接收完毕(%d 字节)", (int)g_rec_text.size());
		HWND ed = (g_hwnd != NULL) ? GetDlgItem(g_hwnd, IDC_EDIT_RECOUT) : NULL;
		if (ed != NULL)
		{
			SetWindowTextA(ed, g_rec_text.c_str());
			SendMessageA(ed, EM_SETSEL, (WPARAM)-1, -1);
			SendMessageA(ed, EM_SCROLLCARET, 0, 0);
		}
		HWND st = (g_hwnd != NULL) ? GetDlgItem(g_hwnd, IDC_REC_STATUS) : NULL;
		if (st != NULL)
		{
			char buf[128];
			_snprintf_s(buf, _TRUNCATE, "状态: 已完成 (%d 字节)", (int)g_rec_text.size());
			SetWindowTextA(st, buf);
		}
		LogLine("键鼠录制完成: %d 字节", (int)g_rec_text.size());
		g_rec_expect = false;
	}
}

void ExtRecSaveToFile(const std::string& pathIn)
{
	std::string path = ExtTrim(pathIn);
	if (g_rec_text.empty()) { ConPrint("  还没有录制数据可保存"); return; }
	if (path.empty())
	{
		SYSTEMTIME st;
		GetLocalTime(&st);
		char name[160];
		_snprintf_s(name, _TRUNCATE, "\\rc_rec_%04d%02d%02d_%02d%02d%02d.txt",
			st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		path = ExtExeDir() + name;
	}
	FILE* fp = NULL;
	if (fopen_s(&fp, path.c_str(), "wb") != 0 || fp == NULL) { ConPrint("  保存失败: %s", path.c_str()); return; }
	fwrite(g_rec_text.data(), 1, g_rec_text.size(), fp);
	fclose(fp);
	ConPrint("  录制已保存: %s (%d 字节)", path.c_str(), (int)g_rec_text.size());
}

/* ============================================================
 *  键鼠录制/回放 —— 全部在控制端完成:
 *    录制: 记录本机在远程画面上的鼠标/键盘(即实际发给被控端的那一份),
 *    回放: 解析录制文本, 按原时序由控制端逐条发往被控端("停止"可取消)。
 *  文本格式(每行一个事件, \t 分隔):
 *    t=<毫秒>\tmouse\tmove\t<x>\t<y>
 *    t=<毫秒>\tmouse\t<left|right|middle>\t<down|up>\t<x>\t<y>
 *    t=<毫秒>\tmouse\twheel\t<delta>\t<x>\t<y>
 *    t=<毫秒>\tkey\t<VK十六进制>\t<down|up>
 * ============================================================ */
static volatile LONG g_lrec_on = 0;       /* 正在本地录制 */
static ULONGLONG g_lrec_t0 = 0;
static int  g_lrec_ms = 0;                /* 录制时长(到时自动停) */
static int  g_lrec_flags = 0;
static volatile LONG g_rec_src = 0;       /* 0=控制端录制(本机操作) 1=被控端录制(远端采样) */
static int g_rec_mode = 0;                /* 本次录制实际用的端(0=控制端 1=被控端) */

void ExtRecSetSource(int src)
{
	InterlockedExchange(&g_rec_src, src ? 1 : 0);
}

void SetRecordingStatus(const char* text)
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
		_snprintf_s(line, _TRUNCATE, "t=%u\tmouse\tmove\t%d\t%d\n", t, x, y);
		break;
	case MOUSE_LDOWN: case MOUSE_LUP:
	case MOUSE_RDOWN: case MOUSE_RUP:
	case MOUSE_MDOWN: case MOUSE_MUP:
	{
		const char* btn = (action == MOUSE_LDOWN || action == MOUSE_LUP) ? "left"
		                : ((action == MOUSE_RDOWN || action == MOUSE_RUP) ? "right" : "middle");
		const char* dn = (action == MOUSE_LDOWN || action == MOUSE_RDOWN || action == MOUSE_MDOWN) ? "down" : "up";
		_snprintf_s(line, _TRUNCATE, "t=%u\tmouse\t%s\t%s\t%d\t%d\n", t, btn, dn, x, y);
		break;
	}
	case MOUSE_WHEEL: case MOUSE_HWHEEL:
		_snprintf_s(line, _TRUNCATE, "t=%u\tmouse\twheel\t%d\t%d\t%d\n", t, delta, x, y);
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
	_snprintf_s(line, _TRUNCATE, "t=%u\tkey\t%02X\t%s\n", t, (unsigned)vk, down ? "down" : "up");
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
	SetRecordingStatus(st);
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
	g_rec_text.clear();
	g_rec_expect = false;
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
		SetRecordingStatus("状态: 录制中(被控端采样) ...");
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
			_snprintf_s(hd, _TRUNCATE, "#screen\t%d\t%d\n", rw, rh);
			g_rec_text += hd;
		}
	}
	g_lrec_t0 = GetTickCount64();
	InterlockedExchange(&g_lrec_on, 1);
	SetRecordingStatus("状态: 录制中(控制端操作) ...");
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
		SetRecordingStatus(st);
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
	if (ExtCancelReplay())
	{
		ConPrint("  已请求取消回放 ...");
		return;
	}
	ConPrint("  当前没有进行中的录制或回放");
}
