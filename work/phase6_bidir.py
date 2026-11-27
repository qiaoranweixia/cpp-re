# -*- coding: utf-8 -*-
"""双向剪贴板可靠性: 写入期间 hold 抑制回环 + 两个方向都打日志。"""
import sys


def patch(path, pairs):
    text = open(path, "r", encoding="utf-8-sig", newline="").read()
    for old, new, cnt in pairs:
        old = old.replace("\n", "\r\n")
        new = new.replace("\n", "\r\n")
        found = text.count(old)
        assert found >= (1 if cnt == 0 else cnt), (path, old[:60], found)
        text = text.replace(old, new) if cnt == 0 else text.replace(old, new, cnt)
    open(path, "w", encoding="utf-8-sig", newline="").write(text)
    print("patched:", path)


def main():
    # ---------------- agent ----------------
    patch(r"src\agent\agent_clip.cpp", [
        (
            "if (!ClipOpenForRead()) { GlobalFree(hg); return; }",
            "InterlockedExchange(&Clip().hold, 1);\n"
            "\tif (!ClipOpenForRead()) { GlobalFree(hg); InterlockedExchange(&Clip().hold, 0); return; }",
            0,
        ),
        (
            "\tCloseClipboard();\n\tClipTouchSeq();",
            "\tCloseClipboard();\n\tClipTouchSeq();\n"
            "\tInterlockedExchange(&Clip().hold, 0);   /* 写完再放开: 自己的写入不算用户复制 */",
            0,
        ),
        (
            "\tif (SetClipboardData(cf, hg) == NULL) GlobalFree(hg);\n\tCloseClipboard();\n\tClipTouchSeq();",
            "\tif (SetClipboardData(cf, hg) == NULL) GlobalFree(hg);\n\tCloseClipboard();\n\tClipTouchSeq();\n"
            "\tLog(\"clip: local clipboard <- %s (%d bytes)\", name, (int)data.size());",
            1,
        ),
        (
            "if (fmt == 0) { Log(\"clip: local clipboard has no supported format\"); return; }",
            "if (fmt == 0) { Log(\"clip: local clipboard has no supported format\"); return; }\n"
            "\tLog(\"clip: local change -> offer sent (fmt=0x%x, size=%llu, files=%d)\", fmt, size, count);",
            1,
        ),
    ])

    # ---------------- client ----------------
    patch(r"src\client\client_clip.cpp", [
        (
            "if (!ClipOpenForRead()) { GlobalFree(hg); return; }",
            "InterlockedExchange(&g_cclip_hold, 1);\n"
            "\tif (!ClipOpenForRead()) { GlobalFree(hg); InterlockedExchange(&g_cclip_hold, 0); return; }",
            0,
        ),
        (
            "\tCloseClipboard();\n\tCClipTouchSeq();",
            "\tCloseClipboard();\n\tCClipTouchSeq();\n"
            "\tInterlockedExchange(&g_cclip_hold, 0);   /* 写完再放开: 自己的写入不算用户复制 */",
            0,
        ),
        (
            "\tif (SetClipboardData(cf, hg) == NULL) GlobalFree(hg);\n\tCloseClipboard();\n\tCClipTouchSeq();",
            "\tif (SetClipboardData(cf, hg) == NULL) GlobalFree(hg);\n\tCloseClipboard();\n\tCClipTouchSeq();\n"
            "\tLogLine(\"clip: 本机剪贴板 <- %s (%d 字节)\", name, (int)data.size());",
            1,
        ),
        (
            "\t\tEnterCriticalSection(&g_cclip_lock);\n\t\tg_cclip_peer_offer = m;",
            "\t\tLogLine(\"clip: 收到对端 OFFER (fmt=0x%x, files=%d)\", m.fmt, m.count);\n"
            "\t\tEnterCriticalSection(&g_cclip_lock);\n\t\tg_cclip_peer_offer = m;",
            1,
        ),
    ])


if __name__ == "__main__":
    sys.exit(main())
