# -*- coding: utf-8 -*-
"""把设备列表状态定义插入 client_device.cpp (CRLF 文件, apply_patch 不便处理)。"""
import sys

P = r"src\client\client_device.cpp"


def main():
    lines = open(P, "r", encoding="utf-8-sig", newline="").readlines()
    assert lines[0].startswith('#include "client_shared.h"'), lines[0]
    assert lines[1].startswith("#include <ctime>"), lines[1]
    block = [
        "\r\n",
        "/* ---- 设备列表状态(由 client.cpp 移来; 声明见 client_shared.h) ---- */\r\n",
        "std::vector<DeviceInfo> g_devs;\r\n",
        "CRITICAL_SECTION g_dev_lock;\r\n",
        "volatile LONG g_dev_lock_ready = 0;\r\n",
        "volatile LONG g_dev_headless = 0;     /* --dev 无头模式 */\r\n",
        "volatile LONG g_sweep_next = 0;\r\n",
        "volatile LONG g_sweep_found = 0;\r\n",
        "std::string   g_sweep_prefix;\r\n",
        "int           g_sweep_port = 9999;\r\n",
        "int           g_sweep_to = 200;\r\n",
    ]
    out = lines[:2] + block + lines[2:]
    open(P, "w", encoding="utf-8-sig", newline="").writelines(out)
    print("client_device.cpp: +%d lines (total %d)" % (len(block), len(out)))


if __name__ == "__main__":
    sys.exit(main())
