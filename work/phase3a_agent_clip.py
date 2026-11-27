# -*- coding: utf-8 -*-
"""agent_clip: 文件发送缓存/句柄、PNG 边界、Unicode 写入、保护窗、hold 顺序。"""
import sys


def patch(path, pairs):
    text = open(path, "r", encoding="utf-8-sig", newline="").read()
    for old, new in pairs:
        old = old.replace("\n", "\r\n")
        new = new.replace("\n", "\r\n")
        assert old in text, (path, old[:70])
        text = text.replace(old, new, 1)
    open(path, "w", encoding="utf-8-sig", newline="").write(text)
    print("patched:", path)


PATCHES_H = [
    (
        "    std::vector<ClipFileDesc> peerFiles; ClipMsg peerOffer = { 0 };\n",
        "    std::vector<ClipFileDesc> peerFiles; ClipMsg peerOffer = { 0 };\n"
        "    std::vector<ClipFileDesc> localFiles;   /* OFFER 时缓存, 发送分块时不再枚举剪贴板 */\n"
        "    FILE* outFp = NULL; unsigned int outIdx = 0; unsigned long long outPos = 0;   /* 发送中的文件句柄 */\n",
    ),
]

PATCHES_CPP = [
    (
        """	std::string body((const char*)&m, sizeof(m));
	if (extra != NULL && extraLen > 0)
		body.append((const char*)extra, (size_t)extraLen);
	SendText(Sess().clientSock, CMD_CLIP_CHANNEL, body);""",
        """	std::string body((const char*)&m, sizeof(m));
	if (extra != NULL && extraLen > 0)
		body.append((const char*)extra, (size_t)extraLen);
	if (body.size() > (size_t)RC_MAX_BODY)
	{
		Log("clip: send dropped, body too large (%d > %d)", (int)body.size(), RC_MAX_BODY);
		return;
	}
	SendText(Sess().clientSock, CMD_CLIP_CHANNEL, body);""",
    ),
    (
        """	EnterCriticalSection(&Clip().lock);
	Clip().peerFiles.clear();
	LeaveCriticalSection(&Clip().lock);""",
        """	EnterCriticalSection(&Clip().lock);
	Clip().peerFiles.clear();
	Clip().localFiles = files;   /* 缓存: 发送分块时不再重复枚举剪贴板 */
	LeaveCriticalSection(&Clip().lock);""",
    ),
    (
        """void ClipSendFileChunk(unsigned int idx, unsigned long long offset)
{
	std::vector<ClipFileDesc> files;
	if (!ClipLocalFiles(files)) { ClipSendAbort(RC_CF_FILES, idx, "local clipboard is not file list"); return; }
	if (idx >= files.size()) { ClipSendAbort(RC_CF_FILES, idx, "file index out of range"); return; }
	if (files[idx].is_dir != 0) { ClipSendAbort(RC_CF_FILES, idx, "directory not supported"); return; }
	std::wstring wp = Utf8ToWideS(files[idx].name);
	FILE* fp = NULL;
	if (_wfopen_s(&fp, wp.c_str(), L"rb") != 0 || fp == NULL) { ClipSendAbort(RC_CF_FILES, idx, "open file failed"); return; }
	_fseeki64(fp, (long long)offset, SEEK_SET);
	std::vector<char> buf(RC_CLIP_CHUNK);
	size_t n = fread(&buf[0], 1, RC_CLIP_CHUNK, fp);
	fclose(fp);
	int last = ((offset + n) >= files[idx].size) ? 1 : 0;
	ClipChSend(RC_CM_DATA, RC_CF_FILES, idx, offset, files[idx].size, last, (int)files.size(),
		(n > 0) ? &buf[0] : NULL, (int)n);
}""",
        """void ClipSendFileChunk(unsigned int idx, unsigned long long offset)
{
	std::vector<ClipFileDesc> files;
	EnterCriticalSection(&Clip().lock);
	files = Clip().localFiles;
	LeaveCriticalSection(&Clip().lock);
	if (files.empty() && !ClipLocalFiles(files)) { ClipSendAbort(RC_CF_FILES, idx, "local clipboard is not file list"); return; }
	if (idx >= files.size()) { ClipSendAbort(RC_CF_FILES, idx, "file index out of range"); return; }
	if (files[idx].is_dir != 0) { ClipSendAbort(RC_CF_FILES, idx, "directory not supported"); return; }

	/* 整个文件传输期间保持同一个句柄: 原来每 64KB 重开文件+重枚举剪贴板, 大文件极慢 */
	if (Clip().outFp == NULL || Clip().outIdx != idx)
	{
		if (Clip().outFp != NULL) { fclose(Clip().outFp); Clip().outFp = NULL; }
		std::wstring wp = Utf8ToWideS(files[idx].name);
		if (_wfopen_s(&Clip().outFp, wp.c_str(), L"rb") != 0 || Clip().outFp == NULL)
		{
			Clip().outFp = NULL;
			ClipSendAbort(RC_CF_FILES, idx, "open file failed");
			return;
		}
		Clip().outIdx = idx;
		Clip().outPos = 0;
	}
	if (offset != Clip().outPos)
	{
		_fseeki64(Clip().outFp, (long long)offset, SEEK_SET);
		Clip().outPos = offset;
	}
	std::vector<char> buf(RC_CLIP_CHUNK);
	size_t n = fread(&buf[0], 1, RC_CLIP_CHUNK, Clip().outFp);
	Clip().outPos += n;
	const int last = ((offset + n) >= files[idx].size) ? 1 : 0;
	ClipChSend(RC_CM_DATA, RC_CF_FILES, idx, offset, files[idx].size, last, (int)files.size(),
		(n > 0) ? &buf[0] : NULL, (int)n);
	if (last)
	{
		fclose(Clip().outFp);
		Clip().outFp = NULL;
		Clip().outIdx = 0;
		Clip().outPos = 0;
	}
}""",
    ),
    (
        """void ClipInReset()
{
	if (Clip().inFp != NULL) { fclose(Clip().inFp); Clip().inFp = NULL; }""",
        """void ClipInReset()
{
	if (Clip().outFp != NULL) { fclose(Clip().outFp); Clip().outFp = NULL; Clip().outIdx = 0; Clip().outPos = 0; }
	if (Clip().inFp != NULL) { fclose(Clip().inFp); Clip().inFp = NULL; }""",
    ),
    (
        """					size_t pal = 0;
					if (bi->bmiHeader.biBitCount <= 8)
						pal = (size_t)(bi->bmiHeader.biClrUsed ? bi->bmiHeader.biClrUsed : (1u << bi->bmiHeader.biBitCount)) * sizeof(RGBQUAD);
					memcpy(bits, (const char*)bi + bi->bmiHeader.biSize + pal, bi->bmiHeader.biSizeImage);""",
        """					size_t pal = 0;
					if (bi->bmiHeader.biBitCount <= 8)
						pal = (size_t)(bi->bmiHeader.biClrUsed ? bi->bmiHeader.biClrUsed : (1u << bi->bmiHeader.biBitCount)) * sizeof(RGBQUAD);
					/* 剪贴板数据可能来自不可信程序: 先确认头部+调色板+像素数据都在 GlobalSize 内 */
					const SIZE_T needSz = (SIZE_T)bi->bmiHeader.biSize + pal + (SIZE_T)bi->bmiHeader.biSizeImage;
					if (needSz > GlobalSize(h))
					{
						GlobalUnlock(h);
						DeleteObject(hb);
						CloseClipboard();
						return false;
					}
					memcpy(bits, (const char*)bi + bi->bmiHeader.biSize + pal, bi->bmiHeader.biSizeImage);""",
    ),
    (
        """		if (m.seq != Clip().inIdx)
		{
			Log("clip: data seq mismatch got=%u expect=%u", m.seq, Clip().inIdx);
			return;
		}""",
        """		if (m.seq != Clip().inIdx || (int)m.seq >= Clip().inCount || (size_t)m.seq >= Clip().inDesc.size())
		{
			Log("clip: data seq invalid got=%u expect=%u count=%d", m.seq, Clip().inIdx, Clip().inCount);
			ClipInReset();
			InterlockedExchange(&Clip().hold, 0);
			return;
		}""",
    ),
    (
        """		std::string s(extra, (size_t)extraLen);
		std::string a = Utf8ToAnsi(s);
		std::string res = "err:无法打开剪贴板";
		if (OpenClipboard(NULL))
		{
			EmptyClipboard();
			size_t bytes = a.size() + 1;
			HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
			if (h != NULL)
			{
				void* dst = GlobalLock(h);
				if (dst != NULL)
				{
					memcpy(dst, a.c_str(), bytes);
					GlobalUnlock(h);
					if (SetClipboardData(CF_TEXT, h) != NULL)
						res = "ok:已写入被控端剪贴板 " + std::to_string((long long)a.size()) + " 字节";
					else { GlobalFree(h); res = "err:SetClipboardData 失败"; }
				}
				else { GlobalFree(h); res = "err:GlobalLock 失败"; }
			}
			else res = "err:GlobalAlloc 失败";
			CloseClipboard();
		}
		SendClipRes(RC_CLIP_SET, res);
		Log("clipboard set: %d bytes", (int)a.size());
		return;""",
        """		std::string s(extra, (size_t)extraLen);
		std::wstring w = Utf8ToWideS(s);
		std::string res = "err:无法打开剪贴板";
		if (OpenClipboard(NULL))
		{
			EmptyClipboard();
			size_t bytes = (w.size() + 1) * sizeof(wchar_t);
			HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
			if (h != NULL)
			{
				void* dst = GlobalLock(h);
				if (dst != NULL)
				{
					memcpy(dst, w.c_str(), bytes);
					GlobalUnlock(h);
					if (SetClipboardData(CF_UNICODETEXT, h) != NULL)
						res = "ok:已写入被控端剪贴板 " + std::to_string((long long)w.size()) + " 字符";
					else { GlobalFree(h); res = "err:SetClipboardData 失败"; }
				}
				else { GlobalFree(h); res = "err:GlobalLock 失败"; }
			}
			else res = "err:GlobalAlloc 失败";
			CloseClipboard();
		}
		SendClipRes(RC_CLIP_SET, res);
		Log("clipboard set: %d chars", (int)w.size());
		return;""",
    ),
    (
        """		/* 被控端用户刚自己按过 Ctrl+C: 1.5 秒内不接管, 别把人家刚复制的冲掉 */
		if (GetTickCount() - Clip().localTick < 1500)""",
        """		/* 被控端用户刚自己按过 Ctrl+C: 800ms 内不接管(太长会让"远端复制→本端粘贴"丢内容) */
		if (GetTickCount() - Clip().localTick < 800)""",
    ),
    (
        """		DWORD s = GetClipboardSequenceNumber();
		if (s == 0 || s == Clip().lastSeq) continue;
		/* 不是我们支持的格式就别记账, 免得把这次剪贴板变化当成"已处理"丢掉 */
		if (!IsClipboardFormatAvailable(CF_UNICODETEXT) && !IsClipboardFormatAvailable(CF_HDROP) &&
			!IsClipboardFormatAvailable(CF_DIB) && !IsClipboardFormatAvailable(CF_TEXT)) continue;
		Clip().lastSeq = s;
		Clip().localTick = GetTickCount();
		if (InterlockedCompareExchange(&Clip().hold, 0, 0) != 0) continue;
		if (InterlockedCompareExchange(&Clip().autoSync, 0, 0) == 0) continue;
		ClipOfferSelf();""",
        """		DWORD s = GetClipboardSequenceNumber();
		if (s == 0 || s == Clip().lastSeq) continue;
		/* hold = 本端正在写剪贴板(接收对端内容): 这次变化不推进 lastSeq,
		   万一用户恰好这时复制了别的东西, 传输结束后仍会正常上报 */
		if (InterlockedCompareExchange(&Clip().hold, 0, 0) != 0) continue;
		/* 不是我们支持的格式就别记账, 免得把这次剪贴板变化当成"已处理"丢掉 */
		if (!IsClipboardFormatAvailable(CF_UNICODETEXT) && !IsClipboardFormatAvailable(CF_HDROP) &&
			!IsClipboardFormatAvailable(CF_DIB) && !IsClipboardFormatAvailable(CF_TEXT)) continue;
		Clip().lastSeq = s;
		Clip().localTick = GetTickCount();
		if (InterlockedCompareExchange(&Clip().autoSync, 0, 0) == 0) continue;
		ClipOfferSelf();""",
    ),
]


def main():
    patch(r"src\agent\agent_clip.h", PATCHES_H)
    patch(r"src\agent\agent_clip.cpp", PATCHES_CPP)


if __name__ == "__main__":
    sys.exit(main())
