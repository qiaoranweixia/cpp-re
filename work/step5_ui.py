# -*- coding: utf-8 -*-
"""Cut the extension-panel UI out of client.cpp into client_ui.cpp.

Also: 剪贴板状态定义搬到 client_clip.cpp, 重复的 IDC 宏删除(头文件已有同值副本)。
Run from repo root:  python work/step5_ui.py
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLIENT = os.path.join(ROOT, "src", "client")
SRC = os.path.join(CLIENT, "client.cpp")
DST = os.path.join(CLIENT, "client_ui.cpp")
CLIP = os.path.join(CLIENT, "client_clip.cpp")
HDR = os.path.join(CLIENT, "client_shared.h")
BACKUP = os.path.join(ROOT, "work", "backup_step5")

UI_START, UI_END = 248, 1499

# 从 UI 块里剔除的片段 (start, end, 去处)
CUT = [
    (280, 335, "dup-defines"),    # 重复的 IDC 宏(头文件已有)
    (339, 344, "dup-decls"),      # 过期前置声明(头文件已有正确原型)
    (513, 519, "dup-defines"),    # 工具页 ID 宏(头文件已有)
    (524, 532, "clip-state"),     # 剪贴板状态 -> client_clip.cpp
    (534, 534, "dup-decls"),      # CClipOfferSelf 原型(头文件已有)
    (1346, 1369, "dead-comments"),# 剪贴板通道残留注释
    (1370, 1377, "clip-state"),   # 剪贴板接收状态 -> client_clip.cpp
    (1378, 1379, "dead-code"),    # g_cclip_send_text/png: 无人使用
]

KEEP_EXTERNAL = (
    "ExtCreateControls", "ExtSetPage", "ExtLayout", "ExtOnNotify",
    "ExtOnCommand", "ExtOnConnected", "Layout", "UpdateStatusBar",
    "ExtAudioUpdateUI",
)

HEADER = (
    "// ============================================================\n"
    "//  client_ui.cpp — 主窗口/扩展面板 UI: 控件创建 / 排版 / 命令与通知\n"
    "//  (由 client.cpp 拆出; 共享声明见 client_shared.h)\n"
    "// ============================================================\n"
    "#include \"client_shared.h\"\n"
    "#include <commctrl.h>\n"
    "#include <commdlg.h>\n"
    "#include <gdiplus.h>\n"
    "#pragma comment(lib, \"comctl32.lib\")\n"
    "#pragma comment(lib, \"comdlg32.lib\")\n"
    "#pragma comment(lib, \"gdiplus.lib\")\n"
    "\n"
)


def read_lines(path):
    with open(path, "r", encoding="utf-8-sig", newline="") as f:
        return f.readlines()


def write_lines(path, lines):
    with open(path, "w", encoding="utf-8-sig", newline="") as f:
        f.writelines(lines)


def idc_defines(lines):
    out = {}
    for line in lines:
        m = re.match(r"#define (IDC_[A-Z0-9_]+)\s+(\d+)", line)
        if m:
            out[m.group(1)] = m.group(2)
    return out


def main():
    lines = read_lines(SRC)
    total = len(lines)

    # 1) 校验：准备删掉的 IDC 宏，头文件里必须存在同值副本
    hdr_ids = idc_defines(read_lines(HDR))
    for start, end, kind in CUT:
        if kind != "dup-defines":
            continue
        for i in range(start, end + 1):
            m = re.match(r"#define (IDC_[A-Z0-9_]+)\s+(\d+)", lines[i - 1])
            if m:
                assert hdr_ids.get(m.group(1)) == m.group(2), \
                    (m.group(1), m.group(2), hdr_ids.get(m.group(1)))

    os.makedirs(BACKUP, exist_ok=True)
    write_lines(os.path.join(BACKUP, "client.cpp"), lines)

    cut = {}
    for start, end, kind in CUT:
        for i in range(start, end + 1):
            cut[i] = kind

    ui_body = []
    clip_state = []
    for i in range(UI_START, UI_END + 1):
        kind = cut.get(i)
        if kind == "clip-state":
            clip_state.append(lines[i - 1])
            continue
        if kind:
            continue
        line = lines[i - 1]
        m = re.match(r"static [^;]*\b([A-Za-z_][A-Za-z0-9_]*)\s*\(", line)
        if m and m.group(1) in KEEP_EXTERNAL:
            line = line[len("static "):]
        ui_body.append(line)

    keep = [l for i, l in enumerate(lines, start=1)
            if not (UI_START <= i <= UI_END)]
    pre = [l for i, l in enumerate(lines, start=1) if i < UI_START]
    post = [l for i, l in enumerate(lines, start=1)
            if i > UI_END]
    write_lines(SRC, pre + post)
    write_lines(DST, [HEADER] + ui_body + ["\n"])

    clip_lines = read_lines(CLIP)
    write_lines(CLIP, clip_lines + [
        "\n"
        "/* ---- 剪贴板同步虚拟通道: 全局状态(由 client.cpp 移来) ---- */\n",
    ] + clip_state + ["\n"])
    print("client.cpp: %d -> %d lines" % (total, len(pre) + len(post)))
    print("client_ui.cpp: %d lines" % (len(ui_body) + 12))
    print("client_clip.cpp: +%d lines (clip state)" % (len(clip_state) + 2))


if __name__ == "__main__":
    sys.exit(main())
