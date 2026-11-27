# -*- coding: utf-8 -*-
"""client_replay.cpp: 回放开始时打印事件构成(鼠标/键盘各自数量)。"""
import sys

P = r"src\client\client_replay.cpp"

OLD_LOCAL = (
    '\t\tLRecSetStatus("状态: 回放中(控制端本机) ...");\r\n'
    '\t\tConPrint("  回放开始(控制端本机): %d 个事件, 0.5 秒后执行(点「停止」可取消)", (int)evs.size());'
)
NEW_LOCAL = (
    '\t\tLRecSetStatus("状态: 回放中(控制端本机) ...");\r\n'
    '\t\tConPrint("  回放开始(控制端本机): %d 个事件(鼠标 %d / 键盘 %d), 0.5 秒后执行(点「停止」可取消)",\r\n'
    '\t\t\t(int)evs.size(), nMouse, nKey);'
)

OLD_REMOTE = (
    '\t\tLRecSetStatus("状态: 回放中(被控端) ...");\r\n'
    '\t\tConPrint("  回放开始(被控端): %d 个事件(点「停止」可取消)", (int)evs.size());'
)
NEW_REMOTE = (
    '\t\tLRecSetStatus("状态: 回放中(被控端) ...");\r\n'
    '\t\tConPrint("  回放开始(被控端): %d 个事件(鼠标 %d / 键盘 %d)(点「停止」可取消)",\r\n'
    '\t\t\t(int)evs.size(), nMouse, nKey);\r\n'
    '\t\tif (nKey == 0)\r\n'
    '\t\t\tConPrint("  提示: 这段录制里没有键盘事件 —— 录制时请先点一下远程画面(让键盘焦点在画面上), 并勾选「键盘」");'
)

OLD_DECL = (
    '\tstruct Ev { unsigned int t; int kind; int x; int y; int btn; int vk; int down; int delta; };\r\n'
    '\tint recW = 0, recH = 0;    /* 录制时的被控端画面尺寸(本机回放时换算坐标用) */'
)
NEW_DECL = (
    '\tstruct Ev { unsigned int t; int kind; int x; int y; int btn; int vk; int down; int delta; };\r\n'
    '\tint recW = 0, recH = 0;    /* 录制时的被控端画面尺寸(本机回放时换算坐标用) */\r\n'
    '\tint nMouse = 0, nKey = 0;  /* 事件构成: 便于回答"为什么键盘没反应" */'
)

COUNTERS = [
    (
        'e.kind = 0; e.x = atoi(f[3].c_str()); e.y = atoi(f[4].c_str());\r\n\t\t\tevs.push_back(e);',
        'e.kind = 0; e.x = atoi(f[3].c_str()); e.y = atoi(f[4].c_str());\r\n\t\t\tevs.push_back(e);\r\n\t\t\tnMouse++;',
    ),
    (
        'e.kind = 3; e.delta = atoi(f[3].c_str()); e.x = atoi(f[4].c_str()); e.y = atoi(f[5].c_str());\r\n\t\t\tevs.push_back(e);',
        'e.kind = 3; e.delta = atoi(f[3].c_str()); e.x = atoi(f[4].c_str()); e.y = atoi(f[5].c_str());\r\n\t\t\tevs.push_back(e);\r\n\t\t\tnMouse++;',
    ),
    (
        'e.x = atoi(f[4].c_str()); e.y = atoi(f[5].c_str());\r\n\t\t\tevs.push_back(e);\r\n\t\t}\r\n\t\telse if (f[1] == "key"',
        'e.x = atoi(f[4].c_str()); e.y = atoi(f[5].c_str());\r\n\t\t\tevs.push_back(e);\r\n\t\t\tnMouse++;\r\n\t\t}\r\n\t\telse if (f[1] == "key"',
    ),
    (
        'e.down = (f[3] == "down") ? 1 : 0;\r\n\t\t\tevs.push_back(e);\r\n\t\t}',
        'e.down = (f[3] == "down") ? 1 : 0;\r\n\t\t\tevs.push_back(e);\r\n\t\t\tnKey++;\r\n\t\t}',
    ),
]


def main():
    text = open(P, "r", encoding="utf-8-sig", newline="").read()
    for old, new in ((OLD_DECL, NEW_DECL), (OLD_LOCAL, NEW_LOCAL), (OLD_REMOTE, NEW_REMOTE)) + tuple(COUNTERS):
        assert old in text, "not found: " + old[:70]
        text = text.replace(old, new, 1)
    open(P, "w", encoding="utf-8-sig", newline="").write(text)
    print("client_replay.cpp: nMouse/nKey counters + 回放提示 ok")


if __name__ == "__main__":
    sys.exit(main())
