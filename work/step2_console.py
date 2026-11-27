# -*- coding: utf-8 -*-
"""Cut the console + command interpreter out of client.cpp into client_console.cpp.

Run from repo root:  python work/step2_console.py
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "client", "client.cpp")
DST = os.path.join(ROOT, "src", "client", "client_console.cpp")
BACKUP = os.path.join(ROOT, "work", "backup_step2")

MOVE = [
    (1101, 1104),  # g_con_lines / g_cmd_hist / g_hist_pos / g_cmd_in_old
    (1149, 1180),  # ConPush / ConPrint / ConAllToString / ConClear
    (1243, 1277),  # 命令行帮助 kHelp
    (1331, 1689),  # ExtRunCommand 命令解释器
    (2534, 2556),  # ExtConsoleRefresh
    (3016, 3055),  # ExtCmdInProc 命令输入框子类化
]

KEEP_EXTERNAL = ("ConClear", "ExtRunCommand", "ExtConsoleRefresh", "ExtCmdInProc")

HEADER = (
    "// ============================================================\n"
    "//  client_console.cpp — 控制台缓冲 + 命令行解释器\n"
    "//  (由 client.cpp 拆出; 共享声明见 client_shared.h)\n"
    "// ============================================================\n"
    "#include \"client_shared.h\"\n"
    "#include <commctrl.h>\n"
    "#pragma comment(lib, \"comctl32.lib\")\n"
    "\n"
)


def read_lines(path):
    with open(path, "r", encoding="utf-8-sig", newline="") as f:
        return f.readlines()


def write_lines(path, lines):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8-sig", newline="") as f:
        f.writelines(lines)


def main():
    lines = read_lines(SRC)
    total = len(lines)
    os.makedirs(BACKUP, exist_ok=True)
    write_lines(os.path.join(BACKUP, "client.cpp"), lines)

    body = []
    moved = set()
    for start, end in MOVE:
        assert 1 <= start <= end <= total
        for i in range(start, end + 1):
            moved.add(i)
            line = lines[i - 1]
            m = re.match(r"static [^;]*\b([A-Za-z_][A-Za-z0-9_]*)\s*\(", line)
            if m and m.group(1) in KEEP_EXTERNAL:
                line = line[len("static "):]
            body.append(line)
        body.append("\n")

    keep = [l for i, l in enumerate(lines, start=1) if i not in moved]
    write_lines(DST, [HEADER] + body)
    write_lines(SRC, keep)
    print("client.cpp: %d -> %d lines" % (total, len(keep)))
    print("client_console.cpp: %d lines" % (len(body) + 8))


if __name__ == "__main__":
    sys.exit(main())
