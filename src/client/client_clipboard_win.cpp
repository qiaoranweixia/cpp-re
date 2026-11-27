// Native Win32 clipboard formats and ownership.
#include "client_clipboard_detail.h"
#include <atlimage.h>
#include <cwchar>
#include <gdiplus.h>
#include <shlobj.h>

namespace ClientClipboard
{
namespace
{
class Clipboard
{
public:
	explicit Clipboard(HWND owner) : opened(OpenClipboard(owner) != FALSE) {}
	~Clipboard() { if (opened) CloseClipboard(); }
	explicit operator bool() const { return opened; }
private:
	bool opened;
};

UINT PngFormat() { static const UINT id = RegisterClipboardFormatW(L"PNG"); return id; }
UINT HtmlFormat() { static const UINT id = RegisterClipboardFormatW(L"HTML Format"); return id; }
UINT RtfFormat() { static const UINT id = RegisterClipboardFormatW(L"Rich Text Format"); return id; }

HGLOBAL CopyGlobal(const void* data, size_t size)
{
	HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, size);
	if (!block) return nullptr;
	if (void* output = GlobalLock(block))
	{
		memcpy(output, data, size);
		GlobalUnlock(block);
		return block;
	}
	GlobalFree(block);
	return nullptr;
}

bool SetGlobal(UINT format, HGLOBAL block)
{
	if (block && format && SetClipboardData(format, block)) return true;
	if (block) GlobalFree(block);
	return false;
}

bool ReadBytes(UINT format, std::string& data)
{
	if (!format) return false;
	const HANDLE handle = GetClipboardData(format);
	if (!handle) return false;
	const auto size = GlobalSize(handle);
	if (!size || size > MaxMemory) return false;
	const auto* source = static_cast<const char*>(GlobalLock(handle));
	if (!source) return false;
	data.assign(source, size);
	GlobalUnlock(handle);
	return true;
}

bool ReadText(std::string& text)
{
	const HANDLE handle = GetClipboardData(CF_UNICODETEXT);
	if (!handle) return false;
	const auto capacity = GlobalSize(handle) / sizeof(wchar_t);
	if (!capacity || capacity > MaxMemory + 1) return false;
	const auto* source = static_cast<const wchar_t*>(GlobalLock(handle));
	if (!source) return false;
	const auto* end = wmemchr(source, L'\0', capacity);
	if (end) text = EncodeUtf8(std::wstring_view(source, end - source));
	const bool valid = end && (source == end || !text.empty()) && text.size() <= MaxMemory;
	GlobalUnlock(handle);
	return valid;
}

bool IsBoundedPng(std::string_view png)
{
	if (png.size() < 24 || png.compare(0, 8, "\x89PNG\r\n\x1a\n") != 0 ||
		png.compare(12, 4, "IHDR") != 0) return false;
	auto read32 = [&](size_t offset) {
		const auto* p = reinterpret_cast<const unsigned char*>(png.data() + offset);
		return (static_cast<unsigned int>(p[0]) << 24) | (static_cast<unsigned int>(p[1]) << 16) |
			(static_cast<unsigned int>(p[2]) << 8) | p[3];
	};
	const auto width = read32(16), height = read32(20);
	return width && height && width <= 8192 && height <= 8192;
}

bool ReadPng(std::string& png)
{
	if (ReadBytes(PngFormat(), png) && IsBoundedPng(png)) return true;
	const auto bitmap = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
	if (!bitmap) return false;
	const auto copy = static_cast<HBITMAP>(CopyImage(bitmap, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
	if (!copy) return false;
	CImage image;
	image.Attach(copy);
	IStream* stream = nullptr;
	if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;
	STATSTG info{};
	ULONG count = 0;
	if (SUCCEEDED(image.Save(stream, Gdiplus::ImageFormatPNG)) &&
		SUCCEEDED(stream->Stat(&info, STATFLAG_NONAME)) && info.cbSize.QuadPart <= MaxMemory &&
		SUCCEEDED(stream->Seek({}, STREAM_SEEK_SET, nullptr)))
	{
		png.resize(static_cast<size_t>(info.cbSize.QuadPart));
		stream->Read(png.data(), static_cast<ULONG>(png.size()), &count);
	}
	stream->Release();
	return count == png.size() && IsBoundedPng(png);
}

HBITMAP DecodePng(std::string_view png)
{
	HGLOBAL block = CopyGlobal(png.data(), png.size());
	if (!block) return nullptr;
	IStream* stream = nullptr;
	if (FAILED(CreateStreamOnHGlobal(block, TRUE, &stream)))
	{
		GlobalFree(block);
		return nullptr;
	}
	CImage image;
	const auto result = image.Load(stream);
	stream->Release();
	return SUCCEEDED(result) ? image.Detach() : nullptr;
}

bool CanReplace(HWND owner, DWORD expected)
{
	return GetClipboardOwner() == owner || GetClipboardSequenceNumber() == expected;
}
}

std::wstring DecodeUtf8(std::string_view value)
{
	if (value.empty()) return {};
	const auto size = static_cast<int>(value.size());
	const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), size, nullptr, 0);
	if (length <= 0) return {};
	std::wstring result(static_cast<size_t>(length), L'\0');
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), size, result.data(), length) != length)
		return {};
	return result;
}

std::string EncodeUtf8(std::wstring_view value)
{
	if (value.empty()) return {};
	const auto size = static_cast<int>(value.size());
	const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), size, nullptr, 0, nullptr, nullptr);
	if (length <= 0) return {};
	std::string result(static_cast<size_t>(length), '\0');
	if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), size, result.data(), length, nullptr, nullptr) != length)
		return {};
	return result;
}

bool ReadSnapshot(HWND owner, Snapshot& snapshot)
{
	Clipboard clipboard(owner);
	if (!clipboard) return false;
	if (GetClipboardOwner() != owner)
	{
		if (IsClipboardFormatAvailable(CF_HDROP))
			snapshot.files = ReadFiles();
		if (snapshot.files.empty())
		{
			Memory& memory = snapshot.memory;
			if (ReadPng(memory.png))
				memory.formats = RC_CF_PNG;
			else if (ReadText(memory.text))
			{
				memory.formats = TextFormats;
				if (ReadBytes(HtmlFormat(), memory.html)) memory.formats |= RC_CF_HTML;
				if (ReadBytes(RtfFormat(), memory.rtf)) memory.formats |= RC_CF_RTF;
			}
		}
	}
	// Reading delayed data can itself increment the clipboard sequence.
	snapshot.sequence = GetClipboardSequenceNumber();
	return true;
}

PublishResult PublishMemory(HWND owner, DWORD expected, const Memory& memory)
{
	const bool png = (memory.formats & RC_CF_PNG) != 0;
	const auto wide = png ? std::wstring{} : DecodeUtf8(memory.text);
	if ((png && !IsBoundedPng(memory.png)) ||
		(!png && ((!memory.text.empty() && wide.empty()) || wide.find(L'\0') != std::wstring::npos)))
		return PublishResult::Failed;

	Clipboard clipboard(owner);
	if (!clipboard) return PublishResult::Busy;
	if (!CanReplace(owner, expected)) return PublishResult::Superseded;

	const auto size = png ? memory.png.size() : (wide.size() + 1) * sizeof(wchar_t);
	const void* data = png ? static_cast<const void*>(memory.png.data()) : static_cast<const void*>(wide.c_str());
	HGLOBAL primary = CopyGlobal(data, size);
	if (!primary) return PublishResult::Failed;
	if (!EmptyClipboard())
	{
		GlobalFree(primary);
		return PublishResult::Failed;
	}
	if (!SetGlobal(png ? PngFormat() : CF_UNICODETEXT, primary))
		return PublishResult::Failed;

	if (png)
	{
		if (HBITMAP bitmap = DecodePng(memory.png))
			if (!SetClipboardData(CF_BITMAP, bitmap)) DeleteObject(bitmap);
	}
	else
	{
		if ((memory.formats & RC_CF_HTML) && !memory.html.empty())
			SetGlobal(HtmlFormat(), CopyGlobal(memory.html.data(), memory.html.size()));
		if ((memory.formats & RC_CF_RTF) && !memory.rtf.empty())
			SetGlobal(RtfFormat(), CopyGlobal(memory.rtf.data(), memory.rtf.size()));
	}
	return PublishResult::Published;
}

PublishResult PublishDelayedFiles(HWND owner, DWORD expected)
{
	Clipboard clipboard(owner);
	if (!clipboard) return PublishResult::Busy;
	if (!CanReplace(owner, expected)) return PublishResult::Superseded;
	if (!EmptyClipboard()) return PublishResult::Failed;
	SetClipboardData(CF_HDROP, nullptr);
	return IsClipboardFormatAvailable(CF_HDROP) ? PublishResult::Published : PublishResult::Failed;
}

bool RenderFileList(const std::vector<std::wstring>& files)
{
	if (files.empty()) return false;
	std::wstring list;
	for (const auto& file : files)
	{
		list += file;
		list += L'\0';
	}
	DROPFILES header{};
	header.pFiles = sizeof(header);
	header.fWide = TRUE;
	std::vector<char> data(sizeof(header) + (list.size() + 1) * sizeof(wchar_t));
	memcpy(data.data(), &header, sizeof(header));
	memcpy(data.data() + sizeof(header), list.c_str(), (list.size() + 1) * sizeof(wchar_t));
	// WM_RENDERFORMAT runs while the requesting app has the clipboard open.
	return SetGlobal(CF_HDROP, CopyGlobal(data.data(), data.size()));
}

void ClearDelayedFiles(HWND owner)
{
	Clipboard clipboard(owner);
	if (clipboard && GetClipboardOwner() == owner)
		EmptyClipboard();
}
}
