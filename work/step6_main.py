# -*- coding: utf-8 -*-
"""Move MainProc + WinMain out of client.cpp into client_main.cpp.

client.cpp 从此只保留公共核心(日志/发送/连接设置)。
Run from repo root:  python work/step6_main.py
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLIENT = os.path.join(ROOT, "src", "client")
SRC = os.path.join(CLIENT, "client.cpp")
DST = os.path.join(CLIENT, "client_main.cpp")
BACKUP = os.path.join(ROOT, "work", "backup_step6")

HEADER = (
    "// ============================================================\n"
    "//  client_main.cpp — 主窗口过程 + WinMain (程序入口)\n"
    "//  (由 client.cpp 拆出; 共享声明见 client_shared.h)\n"
    "// ============================================================\n"
    "#include \"client_shared.h\"\n"
    "#include <commctrl.h>\n"
    "#include <imm.h>\n"
    "#pragma comment(lib, \"comctl32.lib\")\n"
    "#pragma comment(lib, \"imm32.lib\")\n"
    "\n"
)


def read_lines(path):
    with open(path, "r", encoding="utf-8-sig", newline="") as f:
        return f.readlines()


def write_lines(path, lines):
    with open(path, "w", encoding="utf-8-sig", newline="") as f:
        f.writelines(lines)


def main():
    lines = read_lines(SRC)
    total = len(lines)
    start = None
    for i, line in enumerate(lines, start=1):
        if line.startswith("LRESULT CALLBACK MainProc("):
            start = i
            break
    assert start, "MainProc not found"
    os.makedirs(BACKUP, exist_ok=True)
    write_lines(os.path.join(BACKUP, "client.cpp"), lines)

    moved = lines[start - 1:]
    keep = lines[:start - 1]
    write_lines(DST, [HEADER] + moved)
    write_lines(SRC, keep)
    print("client.cpp: %d -> %d lines (只留公共核心)" % (total, len(keep)))
    print("client_main.cpp: %d lines" % (len(moved) + 8))


if __name__ == "__main__":
    sys.exit(main())
