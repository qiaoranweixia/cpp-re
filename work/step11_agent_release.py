# -*- coding: utf-8 -*-
"""被控端: 记录注入过的按键, 会话结束时补发抬起(防止控制端半路断开把 Win/Alt 等卡住)。"""
import sys

INP = r"src\agent\agent_input.cpp"
HDR = r"src\agent\agent_input.h"
SES = r"src\agent\agent_session.cpp"


def patch(path, pairs, crlf):
    text = open(path, "r", encoding="utf-8-sig", newline="").read()
    for old, new in pairs:
        if crlf:
            old2 = old.replace("\n", "\r\n")
            new2 = new.replace("\n", "\r\n")
        else:
            old2, new2 = old, new
        assert old2 in text, (path, old2[:60])
        text = text.replace(old2, new2, 1)
    open(path, "w", encoding="utf-8-sig", newline="").write(text)
    print("patched:", path)


def main():
    # 1) 注入记录 + 会话结束补抬起
    patch(INP, [
        (
            "void SendKeyInput(WORD vk, WORD scan, bool up, bool extended)\n{\n",
            "/* 我们注入过、还没抬起的键: 控制端半路断开时补发抬起, 免得对方的 Win/Alt 卡住 */\n"
            "static bool s_inj_down[256];\n\n"
            "void ReleaseInjectedKeys()\n"
            "{\n"
            "\tstd::vector<INPUT> ups;\n"
            "\tfor (int vk = 0; vk < 256; ++vk)\n"
            "\t{\n"
            "\t\tif (!s_inj_down[vk]) continue;\n"
            "\t\ts_inj_down[vk] = false;\n"
            "\t\tINPUT in = { 0 };\n"
            "\t\tin.type = INPUT_KEYBOARD;\n"
            "\t\tin.ki.wVk = (WORD)vk;\n"
            "\t\tin.ki.dwFlags = KEYEVENTF_KEYUP;\n"
            "\t\tups.push_back(in);\n"
            "\t}\n"
            "\tif (!ups.empty())\n"
            "\t{\n"
            "\t\tSendInput((UINT)ups.size(), ups.data(), sizeof(INPUT));\n"
            "\t\tLog(\"session end: released %d injected key(s)\", (int)ups.size());\n"
            "\t}\n"
            "}\n\n"
            "void SendKeyInput(WORD vk, WORD scan, bool up, bool extended)\n{\n",
        ),
        (
            "\tin.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);\n"
            "\tSendInput(1, &in, sizeof(in));\n"
            "}\n",
            "\tin.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);\n"
            "\tSendInput(1, &in, sizeof(in));\n"
            "\tif (vk < 256) s_inj_down[vk] = !up;\n"
            "}\n",
        ),
    ], crlf=True)

    # 2) 头文件声明
    patch(HDR, [
        ("void HandleKeyBoard(Packet* packet);\n",
         "void HandleKeyBoard(Packet* packet);\nvoid ReleaseInjectedKeys();\n"),
    ], crlf=True)

    # 3) 会话结束时调用
    patch(SES, [
        ("\t/* 会话结束: 停止声音/摄像头/麦克风采集线程 */\n",
         "\t/* 会话结束: 把注入过的按键补抬起(控制端可能没来得及发抬起就断了) */\n"
         "\tReleaseInjectedKeys();\n\n"
         "\t/* 会话结束: 停止声音/摄像头/麦克风采集线程 */\n"),
    ], crlf=True)


if __name__ == "__main__":
    sys.exit(main())
