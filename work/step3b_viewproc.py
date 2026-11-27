# -*- coding: utf-8 -*-
"""Step 3 补充: ViewProc 之前漏切, 一并并入 client_view.cpp。

Run from repo root:  python work/step3b_viewproc.py
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "client", "client.cpp")
DST = os.path.join(ROOT, "src", "client", "client_view.cpp")

MOVE = [(247, 423, "view")]   # 摄像头残留注释 + ViewProc
DROP = [(428, 428, "static void TryReconnect();")]  # 保留(放回); 占位不用


def read_lines(path):
    with open(path, "r", encoding="utf-8-sig", newline="") as f:
        return f.readlines()


def write_lines(path, lines):
    with open(path, "w", encoding="utf-8-sig", newline="") as f:
        f.writelines(lines)


def main():
    lines = read_lines(SRC)
    total = len(lines)
    assert lines[257].startswith("LRESULT CALLBACK ViewProc"), lines[257]
    assert lines[422].startswith("}") and "DefWindowProcA" in lines[421], lines[421:423]
    chunk = lines[246:423]          # 247..423
    keep = lines[:246] + lines[423:]
    write_lines(SRC, keep)
    view = read_lines(DST)
    write_lines(DST, view + ["\n"] + chunk)
    print("client.cpp: %d -> %d lines" % (total, len(keep)))
    print("client_view.cpp: %d lines" % (len(view) + len(chunk) + 1))


if __name__ == "__main__":
    sys.exit(main())
