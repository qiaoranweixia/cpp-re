# -*- coding: utf-8 -*-
"""client: 粘贴用 SendInput、offer size、保护窗、接收序号边界、发送 socket 竞态、帧事件/让路。"""
import sys


def patch(path, pairs, crlf):
    text = open(path, "r", encoding="utf-8-sig", newline="").read()
    for old, new in pairs:
        if crlf:
            old, new = old.replace("\n", "\r\n"), new.replace("\n", "\r\n")
        assert old in text, (path, old[:70])
        text = text.replace(old, new, 1)
    open(path, "w", encoding="utf-8-sig", newline="").write(text)
    print("patched:", path)


CLIP = [
    (
        """	case RC_CM_PASTE:
	{
		/* 对端要求在本机执行粘贴(远程 Ctrl+V) */
		HWND fg = GetForegroundWindow();
		if (fg != NULL)
		{
			PostMessageA(fg, WM_KEYDOWN, VK_CONTROL, 0);
			PostMessageA(fg, WM_KEYDOWN, 'V', 0);
			PostMessageA(fg, WM_KEYUP, 'V', 0);
			PostMessageA(fg, WM_KEYUP, VK_CONTROL, 0);
		}
		break;
	}""",
        """	case RC_CM_PASTE:
	{
		/* 对端要求在本机执行粘贴: 必须是真实输入(PostMessage 的 WM_KEYDOWN 很多程序不响应) */
		INPUT in[4];
		memset(in, 0, sizeof(in));
		in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_CONTROL;
		in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = 'V';
		in[2].type = INPUT_KEYBOARD; in[2].ki.wVk = 'V'; in[2].ki.dwFlags = KEYEVENTF_KEYUP;
		in[3].type = INPUT_KEYBOARD; in[3].ki.wVk = VK_CONTROL; in[3].ki.dwFlags = KEYEVENTF_KEYUP;
		SendInput(4, in, sizeof(INPUT));
		break;
	}""",
    ),
    (
        """	if (InterlockedCompareExchange(&g_cclip_sync_file, 0, 0) != 0 && CClipLocalFiles(files, desc))
	{
		fmt = RC_CF_FILES;
		count = (int)desc.size();
	}""",
        """	if (InterlockedCompareExchange(&g_cclip_sync_file, 0, 0) != 0 && CClipLocalFiles(files, desc))
	{
		fmt = RC_CF_FILES;
		count = (int)desc.size();
		for (size_t i = 0; i < desc.size(); ++i) size += (unsigned int)desc[i].size;
	}""",
    ),
    (
        """		if (GetTickCount() - g_cclip_local_tick < 1500)""",
        """		if (GetTickCount() - g_cclip_local_tick < 800)""",
    ),
    (
        """		if ((int)m.seq != g_cclip_in_idx)
		{
			LogLine("clip: 数据序号不符 (seq=%u, 期望 %d)", m.seq, g_cclip_in_idx);
			return;
		}""",
        """		if ((int)m.seq != g_cclip_in_idx || (int)m.seq >= g_cclip_in_count ||
			(size_t)m.seq >= g_cclip_in_desc.size())
		{
			LogLine("clip: 数据序号非法 (seq=%u, 期望 %d, 总数 %d)", m.seq, g_cclip_in_idx, g_cclip_in_count);
			CClipInReset();
			InterlockedExchange(&g_cclip_hold, 0);
			return;
		}""",
    ),
]

SEND = [
    (
        """bool SendCmdPacket(int cmd, const char* body, int len)
{
	if (g_sock == INVALID_SOCKET)
		return false;
	Packet* p = PackPacket(cmd, body, len);
	EnterCriticalSection(&g_send_lock);
	bool ok = SendAll(g_sock, (char*)&p->header.magic, GetPacketLen(p));
	LeaveCriticalSection(&g_send_lock);
	free(p);
	return ok;
}""",
        """bool SendCmdPacket(int cmd, const char* body, int len)
{
	Packet* p = PackPacket(cmd, body, len);
	EnterCriticalSection(&g_send_lock);
	const SOCKET s = g_sock;   /* 锁内读一次: 避免"检查后被重连线程换掉"的竞态 */
	const bool ok = (s != INVALID_SOCKET) && SendAll(s, (char*)&p->header.magic, GetPacketLen(p));
	LeaveCriticalSection(&g_send_lock);
	free(p);
	return ok;
}""",
    ),
]

SESSION = [
    (
        """		if (InterlockedCompareExchange(&g_frame_pending, 1, 0) != 0)
		{
			WaitForSingleObject(g_frame_evt, 100);   /* g_frame_evt 可能为 NULL → 退化为 100ms 等待 */
			continue;
		}""",
        """		if (InterlockedCompareExchange(&g_frame_pending, 1, 0) != 0)
		{
			if (g_frame_evt != NULL) WaitForSingleObject(g_frame_evt, 100);
			else Sleep(100);                          /* 事件对象没建好: 别退化成忙轮询 */
			continue;
		}""",
    ),
    (
        """		if ((InterlockedCompareExchange(&g_down_active, 0, 0) != 0 ||
		     InterlockedCompareExchange(&g_up_active, 0, 0) != 0) && fps > 5)
			fps = 5;""",
        """		if ((InterlockedCompareExchange(&g_down_active, 0, 0) != 0 ||
		     InterlockedCompareExchange(&g_up_active, 0, 0) != 0 ||
		     g_cclip_in_active) && fps > 5)
			fps = 5;   /* 剪贴板文件接收也让出带宽, 否则画面会抢传输 */""",
    ),
]


def main():
    patch(r"src\client\client_clip.cpp", CLIP, crlf=True)
    patch(r"src\client\client.cpp", SEND, crlf=False)
    patch(r"src\client\client_session.cpp", SESSION, crlf=False)


if __name__ == "__main__":
    sys.exit(main())
