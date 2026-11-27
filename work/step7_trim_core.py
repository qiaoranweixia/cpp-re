# -*- coding: utf-8 -*-
"""client.cpp 头部瘦身: 只留 client_shared.h + 链接库列表。"""
import sys

P = r"src\client\client.cpp"

NEW_HEAD = (
    "// ============================================================\n"
    "//  RemoteControl 控制端 (Client) — 公共核心\n"
    "//  只保留: 日志 / 网络发送 / 连接状态 / client.ini 记忆\n"
    "//  其余模块: client_main.cpp(入口+主窗口) client_ui.cpp(面板) client_view.cpp(画面)\n"
    "//            client_session.cpp(连接/线程/回包) client_files.cpp(文件页)\n"
    "//            client_console.cpp(命令行) client_locals.cpp(共享状态) +\n"
    "//            client_clip/device/replay/camera/audio.cpp\n"
    "// ============================================================\n"
    "#define _WINSOCK_DEPRECATED_NO_WARNINGS\n"
    "#define WIN32_LEAN_AND_MEAN\n"
    "#include \"client_shared.h\"   /* 跨模块共享声明(含 winsock/windows/协议/各模块原型) */\n"
    "\n"
    "/* 链接库统一在这里声明(各 obj 的 #pragma comment(lib) 会合并) */\n"
    "#pragma comment(lib, \"ws2_32.lib\")\n"
    "#pragma comment(lib, \"winmm.lib\")\n"
    "#pragma comment(lib, \"gdiplus.lib\")\n"
    "#pragma comment(lib, \"ole32.lib\")\n"
    "#pragma comment(lib, \"comdlg32.lib\")\n"
    "#pragma comment(lib, \"imm32.lib\")\n"
    "#pragma comment(lib, \"comctl32.lib\")\n"
    "#pragma comment(lib, \"shell32.lib\")\n"
)


def main():
    lines = open(P, "r", encoding="utf-8-sig", newline="").readlines()
    assert lines[0].startswith("// ===="), lines[0]
    anchor = "LRESULT CALLBACK ExtCmdInProc(HWND, UINT, WPARAM, LPARAM);"
    assert lines[55].startswith(anchor), lines[55]
    tail = [l if l.endswith("\n") else l + "\n" for l in lines[56:]]
    open(P, "w", encoding="utf-8-sig", newline="").writelines(list(NEW_HEAD) + tail)
    print("client.cpp head trimmed: 56 header lines -> %d" % len(NEW_HEAD))


if __name__ == "__main__":
    sys.exit(main())
