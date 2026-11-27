# -*- coding: utf-8 -*-
"""client_audio.cpp: 增加 SndInitAll(), 修 "按钮/连上自动开声音" 发 cmd 0 的老 bug。"""
import sys

P = r"src\client\client_audio.cpp"

ANCHOR = "void SndStart(SndOut* P, int bufms)"
ADD = (
    "void SndInitAll()\n"
    "{\n"
    "\t/* UI 按钮 / \"连上自动开声音\" 都会在没调过 SndInit 时直接 SndStart, 此时 P->cmd 还是 0,\n"
    "\t   发出去就是 cmd 0 的野包(被控端忽略)。启动时统一初始化两个播放器的元数据。 */\n"
    "\tSndInit(&g_sndSys, \"audio\", \"系统声音\", CMD_AUDIO, CMD_AUDIO_RES);\n"
    "\tSndInit(&g_sndMic, \"mic\", \"麦克风(环境声)\", CMD_MIC, CMD_MIC_RES);\n"
    "}\n"
    "\n"
    "void SndStart(SndOut* P, int bufms)"
)


def main():
    text = open(P, "r", encoding="utf-8-sig", newline="").read()
    assert ANCHOR in text
    assert "SndInitAll" not in text
    text = text.replace(ANCHOR, ADD.replace("\n", "\r\n"), 1)
    open(P, "w", encoding="utf-8-sig", newline="").write(text)
    print("client_audio.cpp: SndInitAll() added")


if __name__ == "__main__":
    sys.exit(main())
