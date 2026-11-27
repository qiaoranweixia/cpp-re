# -*- coding: utf-8 -*-
"""剪贴板镜像补充 HTML/RTF: 文本包之后追加富文本包, 接收端追加写入不清空。"""
import sys


def patch(path, pairs, crlf, count=1):
    text = open(path, "r", encoding="utf-8-sig", newline="").read()
    for old, new in pairs:
        if crlf:
            old, new = old.replace("\n", "\r\n"), new.replace("\n", "\r\n")
        assert old in text, (path, old[:70])
        text = text.replace(old, new) if count == 0 else text.replace(old, new, count)
    open(path, "w", encoding="utf-8-sig", newline="").write(text)
    print("patched:", path)


AGENT_HELPERS = (
    "bool ClipLocalText(std::string& out, int& fmtOut)"
)
AGENT_HELPERS_NEW = (
    "/* 读取注册格式(HTML/RTF 等)的原始字节 */\n"
    "static bool ClipReadRegFmt(const char* name, std::string& out)\n"
    "{\n"
    "\tout.clear();\n"
    "\tUINT cf = RegisterClipboardFormatA(name);\n"
    "\tif (cf == 0 || !IsClipboardFormatAvailable(cf)) return false;\n"
    "\tif (!ClipOpenForRead()) return false;\n"
    "\tHANDLE h = GetClipboardData(cf);\n"
    "\tif (h != NULL)\n"
    "\t{\n"
    "\t\tconst char* p = (const char*)GlobalLock(h);\n"
    "\t\tSIZE_T n = (p != NULL) ? GlobalSize(h) : 0;\n"
    "\t\tif (p != NULL && n > 0 && n <= RC_CLIP_MAXMEM) out.assign(p, (size_t)n);\n"
    "\t\tif (p != NULL) GlobalUnlock(h);\n"
    "\t}\n"
    "\tCloseClipboard();\n"
    "\treturn !out.empty();\n"
    "}\n"
    "\n"
    "bool ClipLocalText(std::string& out, int& fmtOut)"
)

AGENT_APPLY = (
    "void ClipApplyPng(const std::string& png)"
)
AGENT_APPLY_NEW = (
    "/* 把注册格式的原始字节写进本机剪贴板(不清空: 文本包已经先写入, 这里只追加) */\n"
    "static void ClipApplyRegFmt(const char* name, const std::string& data)\n"
    "{\n"
    "\tif (data.empty()) return;\n"
    "\tUINT cf = RegisterClipboardFormatA(name);\n"
    "\tif (cf == 0) return;\n"
    "\tHGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, data.size());\n"
    "\tif (hg == NULL) return;\n"
    "\tvoid* p = GlobalLock(hg);\n"
    "\tif (p == NULL) { GlobalFree(hg); return; }\n"
    "\tmemcpy(p, data.data(), data.size());\n"
    "\tGlobalUnlock(hg);\n"
    "\tif (!ClipOpenForRead()) { GlobalFree(hg); return; }\n"
    "\tif (SetClipboardData(cf, hg) == NULL) GlobalFree(hg);\n"
    "\tCloseClipboard();\n"
    "\tClipTouchSeq();\n"
    "}\n"
    "\n"
    "void ClipApplyPng(const std::string& png)"
)

AGENT_OFFER = (
    "\tif (fmt == 0) { Log(\"clip: local clipboard has no supported format\"); return; }\n"
)
AGENT_OFFER_NEW = (
    "\tif (fmt & (RC_CF_UNICODE | RC_CF_TEXT))\n"
    "\t{\n"
    "\t\t/* 文本之外再宣称 HTML/RTF, 对端粘贴到 Word/浏览器时保留格式 */\n"
    "\t\tstd::string rich;\n"
    "\t\tif (ClipReadRegFmt(\"HTML Format\", rich)) fmt |= RC_CF_HTML;\n"
    "\t\tif (ClipReadRegFmt(\"Rich Text Format\", rich)) fmt |= RC_CF_RTF;\n"
    "\t}\n"
    "\tif (fmt == 0) { Log(\"clip: local clipboard has no supported format\"); return; }\n"
)

AGENT_SEND = (
    "void ClipSendLocalContent(int fmt)\n"
    "{\n"
    "\tstd::string data;\n"
    "\tif (fmt == RC_CF_PNG)\n"
    "\t{\n"
    "\t\tif (!ClipLocalPng(data)) { ClipSendAbort(RC_CF_PNG, 0, \"no image in local clipboard\"); return; }\n"
    "\t}\n"
    "\telse\n"
    "\t{\n"
    "\t\tint f = 0;\n"
    "\t\tif (!ClipLocalText(data, f)) { ClipSendAbort(RC_CF_TEXT, 0, \"no text in local clipboard\"); return; }\n"
    "\t}\n"
    "\tif (data.size() > RC_CLIP_MAXMEM) { ClipSendAbort(fmt, 0, \"content too large\"); return; }\n"
    "\tClipChSend(RC_CM_DATA, fmt, 0, 0, data.size(), 1, 0, data.data(), (int)data.size());\n"
    "}"
)
AGENT_SEND_NEW = (
    "void ClipSendLocalContent(int fmt)\n"
    "{\n"
    "\tstd::string data;\n"
    "\tif (fmt == RC_CF_PNG)\n"
    "\t{\n"
    "\t\tif (!ClipLocalPng(data)) { ClipSendAbort(RC_CF_PNG, 0, \"no image in local clipboard\"); return; }\n"
    "\t\tif (data.size() > RC_CLIP_MAXMEM) { ClipSendAbort(fmt, 0, \"content too large\"); return; }\n"
    "\t\tClipChSend(RC_CM_DATA, fmt, 0, 0, data.size(), 1, 0, data.data(), (int)data.size());\n"
    "\t\treturn;\n"
    "\t}\n"
    "\tint f = 0;\n"
    "\tif (!ClipLocalText(data, f)) { ClipSendAbort(RC_CF_TEXT, 0, \"no text in local clipboard\"); return; }\n"
    "\tif (data.size() > RC_CLIP_MAXMEM) { ClipSendAbort(fmt, 0, \"content too large\"); return; }\n"
    "\tClipChSend(RC_CM_DATA, fmt, 0, 0, data.size(), 1, 0, data.data(), (int)data.size());\n"
    "\t/* 富文本: 紧跟文本再补 HTML/RTF 两包, 接收端追加到同一份剪贴板(不清空) */\n"
    "\tstd::string rich;\n"
    "\tif (ClipReadRegFmt(\"HTML Format\", rich) && rich.size() <= RC_CLIP_MAXMEM)\n"
    "\t\tClipChSend(RC_CM_DATA, RC_CF_HTML, 0, 0, rich.size(), 1, 0, rich.data(), (int)rich.size());\n"
    "\tif (ClipReadRegFmt(\"Rich Text Format\", rich) && rich.size() <= RC_CLIP_MAXMEM)\n"
    "\t\tClipChSend(RC_CM_DATA, RC_CF_RTF, 0, 0, rich.size(), 1, 0, rich.data(), (int)rich.size());\n"
    "}"
)

AGENT_DISPATCH = (
    "\tif (m.fmt == RC_CF_PNG) ClipApplyPng(data);\n"
    "\telse ClipApplyText(data);"
)
AGENT_DISPATCH_NEW = (
    "\tif (m.fmt == RC_CF_PNG) ClipApplyPng(data);\n"
    "\telse if (m.fmt == RC_CF_HTML) ClipApplyRegFmt(\"HTML Format\", data);\n"
    "\telse if (m.fmt == RC_CF_RTF) ClipApplyRegFmt(\"Rich Text Format\", data);\n"
    "\telse ClipApplyText(data);"
)

CLIENT_HELPERS_NEW = (
    "/* 读取注册格式(HTML/RTF 等)的原始字节 */\n"
    "static bool CClipReadRegFmt(const char* name, std::string& out)\n"
    "{\n"
    "\tout.clear();\n"
    "\tUINT cf = RegisterClipboardFormatA(name);\n"
    "\tif (cf == 0 || !IsClipboardFormatAvailable(cf)) return false;\n"
    "\tif (!ClipOpenForRead()) return false;\n"
    "\tHANDLE h = GetClipboardData(cf);\n"
    "\tif (h != NULL)\n"
    "\t{\n"
    "\t\tconst char* p = (const char*)GlobalLock(h);\n"
    "\t\tSIZE_T n = (p != NULL) ? GlobalSize(h) : 0;\n"
    "\t\tif (p != NULL && n > 0 && n <= RC_CLIP_MAXMEM) out.assign(p, (size_t)n);\n"
    "\t\tif (p != NULL) GlobalUnlock(h);\n"
    "\t}\n"
    "\tCloseClipboard();\n"
    "\treturn !out.empty();\n"
    "}\n"
    "\n"
    "bool CClipLocalFiles(std::vector<std::string>& paths, std::vector<ClipFileDesc>& desc)"
)

CLIENT_APPLY_NEW = (
    "/* 把注册格式的原始字节写进本机剪贴板(不清空: 文本包已经先写入, 这里只追加) */\n"
    "static void CClipApplyRegFmt(const char* name, const std::string& data)\n"
    "{\n"
    "\tif (data.empty()) return;\n"
    "\tUINT cf = RegisterClipboardFormatA(name);\n"
    "\tif (cf == 0) return;\n"
    "\tHGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, data.size());\n"
    "\tif (hg == NULL) return;\n"
    "\tvoid* p = GlobalLock(hg);\n"
    "\tif (p == NULL) { GlobalFree(hg); return; }\n"
    "\tmemcpy(p, data.data(), data.size());\n"
    "\tGlobalUnlock(hg);\n"
    "\tif (!ClipOpenForRead()) { GlobalFree(hg); return; }\n"
    "\tif (SetClipboardData(cf, hg) == NULL) GlobalFree(hg);\n"
    "\tCloseClipboard();\n"
    "\tCClipTouchSeq();\n"
    "}\n"
    "\n"
    "void CClipApplyFiles(const std::vector<std::string>& paths)"
)

CLIENT_OFFER = (
    "\tif (fmt == 0) return;\n"
    "\tEnterCriticalSection(&g_cclip_lock);"
)
CLIENT_OFFER_NEW = (
    "\tif (fmt & (RC_CF_TEXT | RC_CF_UNICODE))\n"
    "\t{\n"
    "\t\t/* 文本之外再宣称 HTML/RTF, 对端粘贴到 Word/浏览器时保留格式 */\n"
    "\t\tstd::string rich;\n"
    "\t\tif (CClipReadRegFmt(\"HTML Format\", rich)) fmt |= RC_CF_HTML;\n"
    "\t\tif (CClipReadRegFmt(\"Rich Text Format\", rich)) fmt |= RC_CF_RTF;\n"
    "\t}\n"
    "\tif (fmt == 0) return;\n"
    "\tEnterCriticalSection(&g_cclip_lock);"
)

CLIENT_SEND = (
    "\tstd::string text;\n"
    "\tif (CClipLocalText(text) && !text.empty())\n"
    "\t\tCClipSendBuf(RC_CF_TEXT, 0, text.data(), text.size());\n"
    "\telse\n"
    "\t\tCClipSendRaw(RC_CM_ABORT, RC_CF_TEXT, 0, 0, 0, 0, 0, NULL, 0);"
)
CLIENT_SEND_NEW = (
    "\tstd::string text;\n"
    "\tif (CClipLocalText(text) && !text.empty())\n"
    "\t{\n"
    "\t\tCClipSendBuf(RC_CF_TEXT, 0, text.data(), text.size());\n"
    "\t\t/* 富文本: 紧跟文本再补 HTML/RTF 两包, 被控端追加到同一份剪贴板(不清空) */\n"
    "\t\tstd::string rich;\n"
    "\t\tif (CClipReadRegFmt(\"HTML Format\", rich) && rich.size() <= RC_CLIP_MAXMEM)\n"
    "\t\t\tCClipSendBuf(RC_CF_HTML, 0, rich.data(), rich.size());\n"
    "\t\tif (CClipReadRegFmt(\"Rich Text Format\", rich) && rich.size() <= RC_CLIP_MAXMEM)\n"
    "\t\t\tCClipSendBuf(RC_CF_RTF, 0, rich.data(), rich.size());\n"
    "\t}\n"
    "\telse\n"
    "\t\tCClipSendRaw(RC_CM_ABORT, RC_CF_TEXT, 0, 0, 0, 0, 0, NULL, 0);"
)

CLIENT_DISPATCH = (
    "\tif (m.fmt == RC_CF_PNG) CClipApplyPng(data);\n"
    "\telse CClipApplyText(data);"
)
CLIENT_DISPATCH_NEW = (
    "\tif (m.fmt == RC_CF_PNG) CClipApplyPng(data);\n"
    "\telse if (m.fmt == RC_CF_HTML) CClipApplyRegFmt(\"HTML Format\", data);\n"
    "\telse if (m.fmt == RC_CF_RTF) CClipApplyRegFmt(\"Rich Text Format\", data);\n"
    "\telse CClipApplyText(data);"
)


def main():
    patch(r"src\agent\agent_clip.cpp", [
        (AGENT_HELPERS, AGENT_HELPERS_NEW),
        (AGENT_APPLY, AGENT_APPLY_NEW),
        (AGENT_OFFER, AGENT_OFFER_NEW),
        (AGENT_SEND, AGENT_SEND_NEW),
        (AGENT_DISPATCH, AGENT_DISPATCH_NEW),
        ("ClipChSend(RC_CM_HELLO, RC_CF_TEXT | RC_CF_UNICODE | RC_CF_PNG | RC_CF_FILES | RC_CF_DIB,",
         "ClipChSend(RC_CM_HELLO, RC_CF_TEXT | RC_CF_UNICODE | RC_CF_PNG | RC_CF_FILES | RC_CF_DIB | RC_CF_RTF | RC_CF_HTML,"),
    ], crlf=True)
    patch(r"src\client\client_clip.cpp", [
        ("bool CClipLocalFiles(std::vector<std::string>& paths, std::vector<ClipFileDesc>& desc)",
         CLIENT_HELPERS_NEW),
        ("void CClipApplyFiles(const std::vector<std::string>& paths)", CLIENT_APPLY_NEW),
        (CLIENT_OFFER, CLIENT_OFFER_NEW),
        (CLIENT_SEND, CLIENT_SEND_NEW),
        (CLIENT_DISPATCH, CLIENT_DISPATCH_NEW),
    ], crlf=True)
    patch(r"src\client\client_ui.cpp", [
        ("hm.fmt = RC_CF_TEXT | RC_CF_UNICODE | RC_CF_PNG | RC_CF_FILES | RC_CF_DIB;",
         "hm.fmt = RC_CF_TEXT | RC_CF_UNICODE | RC_CF_PNG | RC_CF_FILES | RC_CF_DIB | RC_CF_RTF | RC_CF_HTML;"),
    ], crlf=False, count=0)


if __name__ == "__main__":
    sys.exit(main())
