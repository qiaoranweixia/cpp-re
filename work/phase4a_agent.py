# -*- coding: utf-8 -*-
"""agent: 剪贴板事件通知 + 自启 --backup 修复 + 独立服务改名。"""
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


OLD_WATCH = (
    "DWORD WINAPI ClipWatchThread(LPVOID)\n"
    "{\n"
    "\tLog(\"clip: watch thread start\");\n"
    "\twhile (InterlockedCompareExchange(&Clip().stopping, 0, 0) == 0)\n"
    "\t{\n"
    "\t\tSleep(200);\n"
    "\t\tif (Sess().clientSock == INVALID_SOCKET) continue;\n"
    "\t\tif (InterlockedCompareExchange(&Clip().ready, 0, 0) == 0) continue;\n"
    "\t\tDWORD s = GetClipboardSequenceNumber();\n"
    "\t\tif (s == 0 || s == Clip().lastSeq) continue;\n"
    "\t\t/* hold = 本端正在写剪贴板(接收对端内容): 这次变化不推进 lastSeq,\n"
    "\t\t   万一用户恰好这时复制了别的东西, 传输结束后仍会正常上报 */\n"
    "\t\tif (InterlockedCompareExchange(&Clip().hold, 0, 0) != 0) continue;\n"
    "\t\t/* 不是我们支持的格式就别记账, 免得把这次剪贴板变化当成\"已处理\"丢掉 */\n"
    "\t\tif (!IsClipboardFormatAvailable(CF_UNICODETEXT) && !IsClipboardFormatAvailable(CF_HDROP) &&\n"
    "\t\t\t!IsClipboardFormatAvailable(CF_DIB) && !IsClipboardFormatAvailable(CF_TEXT)) continue;\n"
    "\t\tClip().lastSeq = s;\n"
    "\t\tClip().localTick = GetTickCount();\n"
    "\t\tif (InterlockedCompareExchange(&Clip().autoSync, 0, 0) == 0) continue;\n"
    "\t\tClipOfferSelf();\n"
    "\t}\n"
    "\tLog(\"clip: watch thread exit\");\n"
    "\treturn 0;\n"
    "}"
)

NEW_WATCH = (
    "static void ClipPollOnce()\n"
    "{\n"
    "\tif (Sess().clientSock == INVALID_SOCKET) return;\n"
    "\tif (InterlockedCompareExchange(&Clip().ready, 0, 0) == 0) return;\n"
    "\tDWORD s = GetClipboardSequenceNumber();\n"
    "\tif (s == 0 || s == Clip().lastSeq) return;\n"
    "\t/* hold = 本端正在写剪贴板(接收对端内容): 这次变化不推进 lastSeq,\n"
    "\t   万一用户恰好这时复制了别的东西, 传输结束后仍会正常上报 */\n"
    "\tif (InterlockedCompareExchange(&Clip().hold, 0, 0) != 0) return;\n"
    "\t/* 不是我们支持的格式就别记账, 免得把这次剪贴板变化当成\"已处理\"丢掉 */\n"
    "\tif (!IsClipboardFormatAvailable(CF_UNICODETEXT) && !IsClipboardFormatAvailable(CF_HDROP) &&\n"
    "\t\t!IsClipboardFormatAvailable(CF_DIB) && !IsClipboardFormatAvailable(CF_TEXT)) return;\n"
    "\tClip().lastSeq = s;\n"
    "\tClip().localTick = GetTickCount();\n"
    "\tif (InterlockedCompareExchange(&Clip().autoSync, 0, 0) == 0) return;\n"
    "\tClipOfferSelf();\n"
    "}\n"
    "\n"
    "static LRESULT CALLBACK ClipWatchProc(HWND h, UINT m, WPARAM wp, LPARAM lp)\n"
    "{\n"
    "\tif (m == WM_CLIPBOARDUPDATE) { ClipPollOnce(); return 0; }\n"
    "\treturn DefWindowProcA(h, m, wp, lp);\n"
    "}\n"
    "\n"
    "DWORD WINAPI ClipWatchThread(LPVOID)\n"
    "{\n"
    "\tLog(\"clip: watch thread start\");\n"
    "\t/* 消息窗口 + AddClipboardFormatListener: 复制后 <10ms 就能触发, 比 200ms 轮询快得多 */\n"
    "\tWNDCLASSEXA wc;\n"
    "\tmemset(&wc, 0, sizeof(wc));\n"
    "\twc.cbSize = sizeof(wc);\n"
    "\twc.lpfnWndProc = ClipWatchProc;\n"
    "\twc.hInstance = GetModuleHandleA(NULL);\n"
    "\twc.lpszClassName = \"RCClipWatch\";\n"
    "\tRegisterClassExA(&wc);\n"
    "\tHWND w = CreateWindowExA(0, \"RCClipWatch\", \"\", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);\n"
    "\tif (w != NULL) AddClipboardFormatListener(w);\n"
    "\tDWORD lastPoll = GetTickCount();\n"
    "\twhile (InterlockedCompareExchange(&Clip().stopping, 0, 0) == 0)\n"
    "\t{\n"
    "\t\tMSG msg;\n"
    "\t\twhile (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))\n"
    "\t\t{\n"
    "\t\t\tTranslateMessage(&msg);\n"
    "\t\t\tDispatchMessageA(&msg);\n"
    "\t\t}\n"
    "\t\tif (GetTickCount() - lastPoll >= 1000)   /* 兜底轮询: 个别场景不触发 WM_CLIPBOARDUPDATE */\n"
    "\t\t{\n"
    "\t\t\tlastPoll = GetTickCount();\n"
    "\t\t\tClipPollOnce();\n"
    "\t\t}\n"
    "\t\tMsgWaitForMultipleObjectsEx(0, NULL, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);\n"
    "\t}\n"
    "\tif (w != NULL)\n"
    "\t{\n"
    "\t\tRemoveClipboardFormatListener(w);\n"
    "\t\tDestroyWindow(w);\n"
    "\t}\n"
    "\tLog(\"clip: watch thread exit\");\n"
    "\treturn 0;\n"
    "}"
)


def main():
    patch(r"src\agent\agent_clip.cpp", [(OLD_WATCH, NEW_WATCH)], crlf=True)
    patch(r"src\agent\agent_deploy.cpp", [
        ("\tsprintf_s(want, \"\\\"%s\\\" --port %d\", exe, port);",
         "\t/* 必须和 InstallAutostart() 写的内容一致(带 --backup), 否则这里会把 --backup 抹掉 */\n"
         "\tsprintf_s(want, \"\\\"%s\\\" --port %d --backup\", exe, port);"),
    ], crlf=True)
    patch(r"src\service\RCSvc.cpp", [
        ('#define SVC_NAME    "RemoteControlService"',
         '#define SVC_NAME    "RemoteControlWatchdog"   /* 与内置服务(RemoteControlService)区分, 避免同名冲突 */'),
    ], crlf=True)


if __name__ == "__main__":
    sys.exit(main())
