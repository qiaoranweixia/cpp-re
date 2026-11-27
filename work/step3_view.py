# -*- coding: utf-8 -*-
"""Cut the view window / rendering / input injection out of client.cpp into client_view.cpp.

Run from repo root:  python work/step3_view.py
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "client", "client.cpp")
DST = os.path.join(ROOT, "src", "client", "client_view.cpp")
BACKUP = os.path.join(ROOT, "work", "backup_step3")

MOVE = [
    (246, 473),    # 画面子窗口 banner + CalcDstRect + Cache* + ViewSendMouse/FlushMove/SendMove
    (664, 753),    # HandleScreenPacket
    (2485, 2525),  # ExtDrawMarker 定位十字
]

DROP = [
    (56, 56, "static void ExtDrawMarker(HWND hwnd, HDC hdc);"),   # 改为 client_view.cpp 内部 static
    (486, 489, "void ApplyScreenCtrl(bool forceFull);"),          # 前置声明已进头文件
    (1084, 1084, "static void ExtDrawMarker(HDC hdc);"),          # 过期原型
]

HEADER = (
    "// ============================================================\n"
    "//  client_view.cpp — 远程画面子窗口: 缓存式绘制 + 鼠标/键盘回传\n"
    "//  (由 client.cpp 拆出; 共享声明见 client_shared.h)\n"
    "// ============================================================\n"
    "#include \"client_shared.h\"\n"
    "#include <windowsx.h>\n"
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

    for start, end, anchor in DROP:
        assert lines[start - 1].startswith(anchor), (start, lines[start - 1][:60])

    body = []
    moved = set()
    for start, end in MOVE:
        assert 1 <= start <= end <= total
        for i in range(start, end + 1):
            moved.add(i)
            body.append(lines[i - 1])
        body.append("\n")
    dropset = set()
    for start, end, _ in DROP:
        dropset.update(range(start, end + 1))

    keep = [l for i, l in enumerate(lines, start=1)
            if i not in moved and i not in dropset]
    write_lines(DST, [HEADER] + body)
    write_lines(SRC, keep)
    print("client.cpp: %d -> %d lines" % (total, len(keep)))
    print("client_view.cpp: %d lines" % (len(body) + 7))


if __name__ == "__main__":
    sys.exit(main())
