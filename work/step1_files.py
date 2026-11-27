# -*- coding: utf-8 -*-
"""Cut the file-page / transfer logic out of client.cpp into client_files.cpp.

Run from repo root:  python work/step1_files.py
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "client", "client.cpp")
DST = os.path.join(ROOT, "src", "client", "client_files.cpp")
BACKUP = os.path.join(ROOT, "work", "backup_step1")

MOVE = [
    (77, 86),      # FileEntry / g_entries / 下载状态
    (514, 583),    # 拖放 / 粘贴上传
    (773, 774),    # g_down_bytes
    (867, 916),    # HandleFileListPacket
    (1204, 1424),  # 文件浏览 / 传输
    (1710, 1773),  # ExtReqListPath / ExtStartDownload / ExtStartUpload
]

DROP = [
    (40, 40, "static void ExtStartUpload(const std::string& localPath"),
    (42, 61, "/* ---------------- 控件 ID ---------------- */"),   # 头文件已有同样的 IDC 宏
    (63, 69, "#define WM_APP_LOG"),                                # 头文件提供 WM_APP_*/CLASS
    (94, 94, "static void ExtStartUpload(const std::string& local"),
]

# 这些函数拆出去以后仍被其它模块调用 → 去掉 static, 声明进 client_shared.h
KEEP_EXTERNAL = (
    "PasteLocalFilesFromClipboard", "JoinPath", "GetPathEdit", "GetNameEdit",
    "GetSelectedEntry", "FillFileList", "DoDownload", "StartUpload",
    "ExtReqListPath", "ExtStartDownload", "ExtStartUpload", "OnFilesDropped",
)

HEADER = (
    "// ============================================================\n"
    "//  client_files.cpp — 文件页: 目录浏览 / 上传 / 下载 / 拖放上传\n"
    "//  (由 client.cpp 拆出; 共享声明见 client_shared.h)\n"
    "// ============================================================\n"
    "#include \"client_shared.h\"\n"
    "#include <shellapi.h>\n"
    "#include <commdlg.h>\n"
    "#pragma comment(lib, \"comdlg32.lib\")\n"
    "#pragma comment(lib, \"shell32.lib\")\n"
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

    moved_lines = set()
    body = []
    for start, end in MOVE:
        assert 1 <= start <= end <= total
        for i in range(start, end + 1):
            moved_lines.add(i)
            line = lines[i - 1]
            m = re.match(r"static [^;]*\b([A-Za-z_][A-Za-z0-9_]*)\s*\(", line)
            if m and m.group(1) in KEEP_EXTERNAL:
                line = line[len("static "):]
            body.append(line)
        body.append("\n")

    drop_lines = set()
    for start, end, _ in DROP:
        drop_lines.update(range(start, end + 1))

    keep = [l for i, l in enumerate(lines, start=1)
            if i not in moved_lines and i not in drop_lines]
    write_lines(DST, [HEADER] + body)
    write_lines(SRC, keep)
    print("client.cpp: %d -> %d lines" % (total, len(keep)))
    print("client_files.cpp: %d lines" % (len(body) + 8))


if __name__ == "__main__":
    sys.exit(main())
