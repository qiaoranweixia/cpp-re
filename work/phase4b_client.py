# -*- coding: utf-8 -*-
"""client: 剪贴板事件通知(WM_CLIPBOARDUPDATE) + 轮询兜底统一入口。"""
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


POLL_FN = (
    "/* 本机剪贴板变化检查(事件通知和轮询兜底都走这里) */\n"
    "void CClipPollLocal()\n"
    "{\n"
    "\tif (!g_connected || InterlockedCompareExchange(&g_cclip_auto, 0, 0) == 0 ||\n"
    "\t\tInterlockedCompareExchange(&g_cclip_ready, 0, 0) == 0 ||\n"
    "\t\tInterlockedCompareExchange(&g_cclip_hold, 0, 0) != 0)\n"
    "\t\treturn;\n"
    "\tconst DWORD sq = GetClipboardSequenceNumber();\n"
    "\t/* 只处理有内容的格式; 不是支持的格式就不记账, 免得把这次变化当\"已处理\"丢掉 */\n"
    "\tif (sq == 0 || sq == g_cclip_last_seq) return;\n"
    "\tif (!IsClipboardFormatAvailable(CF_UNICODETEXT) && !IsClipboardFormatAvailable(CF_HDROP) &&\n"
    "\t\t!IsClipboardFormatAvailable(CF_DIB) && !IsClipboardFormatAvailable(CF_TEXT)) return;\n"
    "\tg_cclip_last_seq = sq;\n"
    "\tg_cclip_local_tick = GetTickCount();\n"
    "\tCClipOfferSelf();\n"
    "}\n"
    "\n"
    "bool SendClipboard(int op, const std::string& text)"
)

OLD_TIMER = (
    "\t\tExtLocalRecTick();                     /* 键鼠录制到时自动停 */\n"
    "\t\tif (wParam == 2)                       /* v9: 剪贴板同步轮询(300ms) */\n"
    "\t\t{\n"
    "\t\t\tif (g_connected && InterlockedCompareExchange(&g_cclip_auto, 0, 0) != 0 &&\n"
    "\t\t\t\tInterlockedCompareExchange(&g_cclip_ready, 0, 0) != 0 &&\n"
    "\t\t\t\tInterlockedCompareExchange(&g_cclip_hold, 0, 0) == 0)\n"
    "\t\t\t{\n"
    "\t\t\t\tconst DWORD sq = GetClipboardSequenceNumber();\n"
    "\t\t\t\t/* 只处理有内容的格式; 不是支持的格式就不记账, 免得把这次变化当\"已处理\"丢掉 */\n"
    "\t\t\t\tif (sq != 0 && sq != g_cclip_last_seq &&\n"
    "\t\t\t\t\t(IsClipboardFormatAvailable(CF_UNICODETEXT) || IsClipboardFormatAvailable(CF_HDROP) ||\n"
    "\t\t\t\t\t IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_TEXT)))\n"
    "\t\t\t\t{\n"
    "\t\t\t\t\tg_cclip_last_seq = sq;\n"
    "\t\t\t\t\tg_cclip_local_tick = GetTickCount();\n"
    "\t\t\t\t\tCClipOfferSelf();\n"
    "\t\t\t\t}\n"
    "\t\t\t}\n"
    "\t\t\treturn 0;\n"
    "\t\t}"
)

NEW_TIMER = (
    "\t\tExtLocalRecTick();                     /* 键鼠录制到时自动停 */\n"
    "\t\tif (wParam == 2)                       /* 剪贴板轮询兜底(事件通知见 WM_CLIPBOARDUPDATE) */\n"
    "\t\t{\n"
    "\t\t\tCClipPollLocal();\n"
    "\t\t\treturn 0;\n"
    "\t\t}"
)


def main():
    patch(r"src\client\client_clip.cpp", [
        ("bool SendClipboard(int op, const std::string& text)", POLL_FN),
    ], crlf=True)
    patch(r"src\client\client_shared.h", [
        ("void CClipOfferSelf();",
         "void CClipOfferSelf();\nvoid CClipPollLocal();                      /* 本机剪贴板变化的统一检查 */"),
    ], crlf=False)
    patch(r"src\client\client_main.cpp", [
        ("\t\tSetTimer(hwnd, 1, 500, NULL);                          /* 状态栏每 0.5s 刷新 */\n"
         "\t\tSetTimer(hwnd, 2, 300, NULL);                          /* v9: 剪贴板同步轮询 */",
         "\t\tSetTimer(hwnd, 1, 500, NULL);                          /* 状态栏每 0.5s 刷新 */\n"
         "\t\tSetTimer(hwnd, 2, 300, NULL);                          /* 剪贴板轮询兜底 */\n"
         "\t\tAddClipboardFormatListener(hwnd);                      /* 复制后立即同步, 不再等 300ms */"),
        (OLD_TIMER, NEW_TIMER),
        ("\tcase WM_TIMER:\n\t{",
         "\tcase WM_CLIPBOARDUPDATE:               /* 本机剪贴板变化: 立即同步 */\n"
         "\t\tCClipPollLocal();\n"
         "\t\treturn 0;\n"
         "\n"
         "\tcase WM_TIMER:\n\t{"),
        ("\tcase WM_DESTROY:\n\t\tKillTimer(hwnd, 1);",
         "\tcase WM_DESTROY:\n\t\tKillTimer(hwnd, 1);\n\t\tRemoveClipboardFormatListener(hwnd);"),
    ], crlf=False)


if __name__ == "__main__":
    sys.exit(main())
