# -*- coding: utf-8 -*-
"""Cut shared state/utils out of src/client/client.cpp into client_locals.cpp.

One-shot mechanical move; ranges are 1-based inclusive against the current file.
Run from repo root:  python work/step0_locals.py
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "client", "client.cpp")
DST = os.path.join(ROOT, "src", "client", "client_locals.cpp")
BACKUP = os.path.join(ROOT, "work", "backup_step0")

# (start, end, destination)  destination: "locals" | "drop"
BLOCKS = [
    (72, 93, "locals"),    # 进程共享状态: g_hwnd..g_server_proto
    (95, 97, "locals"),    # 远程画面 g_image / g_has_image
    (99, 114, "locals"),   # 缓存/统计状态
    (127, 127, "locals"),  # g_logs
    (332, 341, "locals"),  # 视图/全屏/面板状态 (335 行 #define 走头文件)
    (641, 645, "locals"),  # 摄像头状态(1)
    (646, 646, "drop"),    # g_cam_bmp -> 移入 client_camera.cpp(手工)
    (647, 655, "locals"),  # 摄像头状态(2)
    (1601, 1605, "locals"),# 录制/定位状态
    (1615, 1661, "locals"),# 通用小工具 ExtTrim..ExtExeDir
    (2304, 2313, "locals"),# ExtWriteFile
    (2315, 2342, "locals"),# ExtGbk2Utf8 / ExtUtf8ToGbk
    (2368, 2381, "locals"),# kIds* 控件 ID 数组
]

HEADER = (
    "// ============================================================\n"
    "//  client_locals.cpp — 跨模块共享状态 + 通用小工具 (由 client.cpp 拆出)\n"
    "//  声明见 client_shared.h。仅本文件允许定义这些符号。\n"
    "// ============================================================\n"
    "#include \"client_shared.h\"\n"
    "#include <atlimage.h>\n"
    "#include <gdiplus.h>\n"
    "\n"
)


def read_lines(path):
    with open(path, "r", encoding="utf-8-sig", newline="") as f:
        return f.readlines()


def write_lines(path, lines):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8-sig", newline="") as f:
        f.writelines(lines)


def strip_static(line):
    if line.startswith("static "):
        return line[len("static "):]
    return line


def main():
    lines = read_lines(SRC)
    total = len(lines)

    os.makedirs(BACKUP, exist_ok=True)
    write_lines(os.path.join(BACKUP, "client.cpp"), lines)

    locals_parts = []
    drop = set()
    for start, end, dest in BLOCKS:
        assert 1 <= start <= end <= total, (start, end, total)
        chunk = lines[start - 1:end]
        for line in chunk:
            assert "\x0c" not in line
        if dest == "locals":
            locals_parts.append([strip_static(l) for l in chunk])
            locals_parts.append(["\n"])
        else:
            drop.update(range(start, end + 1))
    # #define RC_FS_MAXWND 200 (line 335) is deleted from client.cpp and added to the header
    drop.add(335)
    assert lines[334].startswith("#define RC_FS_MAXWND"), lines[334]

    moved = sorted(set(i for s, e, d in BLOCKS for i in range(s, e + 1)) | drop)
    keep = [l for i, l in enumerate(lines, start=1) if i not in set(moved)]

    out = [HEADER]
    for part in locals_parts:
        out.extend(part)
    write_lines(DST, out)

    # 在 client.cpp 里留一行指路
    note = ("/* 进程共享状态 / 画面视图状态 / 录制定位状态 / kIds* 控件数组 / 通用小工具\n"
            "   已移到 client_locals.cpp, 声明见 client_shared.h */\n")
    keep.insert(next(i for i, l in enumerate(keep) if "全局状态" in l) + 1, note)
    write_lines(SRC, keep)

    print("client.cpp: %d -> %d lines" % (total, len(keep)))
    print("client_locals.cpp: %d lines" % len(out))
    for start, end, dest in BLOCKS:
        print("  %s %4d-%-4d (%d lines)" % (dest, start, end, end - start + 1))


if __name__ == "__main__":
    sys.exit(main())
