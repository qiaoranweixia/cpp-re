# -*- coding: utf-8 -*-
"""Cut connection/threads/packet dispatch out of client.cpp into client_session.cpp.

Run from repo root:  python work/step4_session.py
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "client", "client.cpp")
DST = os.path.join(ROOT, "src", "client", "client_session.cpp")
BACKUP = os.path.join(ROOT, "work", "backup_step4")

MOVE = [
    (248, 491),    # 接收线程/心跳/屏幕请求 + 重连/连接
    (1591, 1638),  # ExtTextAfterHead + ExtOnInputLog
    (1694, 1982),  # ExtOnPacket 统一回包处理
]

DROP = [
    (56, 56, "static bool ExtOnPacket(Packet* p);"),
    (584, 584, "static bool ExtOnPacket(Packet* p);"),
    (1652, 1663, "/* ---- 读本机剪贴板"),   # 死代码: ClipOpenForRead 重复实现(实现在 client_clip.cpp)
]

HEADER = (
    "// ============================================================\n"
    "//  client_session.cpp — 连接 / 收包线程 / 回包分发\n"
    "//  (由 client.cpp 拆出; 共享声明见 client_shared.h)\n"
    "// ============================================================\n"
    "#include \"client_shared.h\"\n"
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
        assert lines[start - 1].startswith(anchor), (start, lines[start - 1][:70])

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
    print("client_session.cpp: %d lines" % (len(body) + 6))


if __name__ == "__main__":
    sys.exit(main())
