#pragma once

#include "agent_common.h"
#include <string_view>

struct ClipboardSnapshot
{
	DWORD sequence = 0;
	int format = 0;
	std::string data, html, rtf;
	std::vector<ClipFileDesc> files;
};

std::wstring DecodeClipboardUtf8(std::string_view text);
bool ReadClipboardSnapshot(ClipboardSnapshot& snapshot);
bool ReadClipboardText(std::string& text);
DWORD WriteClipboardText(HWND owner, const std::string& text);
DWORD AppendClipboardFormat(HWND owner, DWORD expectedSequence, int format, const std::string& data);
DWORD WriteClipboardFiles(HWND owner, const std::vector<std::wstring>& paths);
DWORD AdvertiseClipboardFiles(HWND owner);
bool RenderClipboardFiles(const std::vector<std::wstring>& paths);
DWORD WriteClipboardPng(HWND owner, const std::string& data);
DWORD ClearClipboard(HWND owner);
