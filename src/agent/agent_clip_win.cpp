#include "agent_clip_win.h"
#include "agent_paths.h"
#include <atlimage.h>
#include <gdiplus.h>
#include <objidl.h>
#include <shellapi.h>
#include <cwchar>

namespace
{
constexpr size_t ClipboardMemoryLimit = RC_MAX_BODY - sizeof(ClipMsg);
constexpr size_t ClipboardFileLimit = ClipboardMemoryLimit / sizeof(ClipFileDesc);

class OpenClipboardScope
{
public:
	explicit OpenClipboardScope(HWND owner)
	{
		for (int retry = 0; retry < 6; ++retry)
		{
			if (OpenClipboard(owner))
			{
				open_ = true;
				break;
			}
			Sleep(15);
		}
	}
	~OpenClipboardScope() { if (open_) CloseClipboard(); }
	explicit operator bool() const { return open_; }
	OpenClipboardScope(const OpenClipboardScope&) = delete;
	OpenClipboardScope& operator=(const OpenClipboardScope&) = delete;

private:
	bool open_ = false;
};

std::string ReadBytes(UINT format, size_t minimum)
{
	if (!format)
		return {};
	const HGLOBAL memory = GetClipboardData(format);
	if (!memory)
		return {};
	const SIZE_T size = GlobalSize(memory);
	if (size < minimum || size > ClipboardMemoryLimit)
		return {};
	const auto* data = static_cast<const char*>(GlobalLock(memory));
	if (!data)
		return {};
	std::string value(data, size);
	GlobalUnlock(memory);
	return value;
}

bool ReadText(std::string& text, int& format)
{
	const HGLOBAL wide = GetClipboardData(CF_UNICODETEXT);
	if (wide)
	{
		const auto* data = static_cast<const wchar_t*>(GlobalLock(wide));
		if (!data)
			return false;
		const SIZE_T count = GlobalSize(wide) / sizeof(wchar_t);
		const wchar_t* end = wmemchr(data, L'\0', count);
		const bool valid = end && static_cast<size_t>(end - data) <= ClipboardMemoryLimit;
		if (valid)
			text = WideToUtf8(std::wstring(data, end));
		GlobalUnlock(wide);
		if (!valid || text.size() > ClipboardMemoryLimit)
			return false;
		format = RC_CF_UNICODE;
		return true;
	}

	const HGLOBAL ansi = GetClipboardData(CF_TEXT);
	if (!ansi)
		return false;
	const auto* data = static_cast<const char*>(GlobalLock(ansi));
	if (!data)
		return false;
	const SIZE_T size = GlobalSize(ansi);
	const auto* end = static_cast<const char*>(memchr(data, '\0', size));
	const bool valid = end && static_cast<size_t>(end - data) <= ClipboardMemoryLimit;
	if (valid)
		text = AnsiToUtf8(std::string(data, end));
	GlobalUnlock(ansi);
	if (!valid || text.size() > ClipboardMemoryLimit)
		return false;
	format = RC_CF_TEXT;
	return true;
}

std::string ReadPng()
{
	std::string result = ReadBytes(RegisterClipboardFormatA("PNG"), 8);
	if (!result.empty())
		return result;

	const HGLOBAL memory = GetClipboardData(CF_DIB);
	if (!memory)
		return {};
	const SIZE_T size = GlobalSize(memory);
	if (size < sizeof(BITMAPINFOHEADER))
		return {};
	const auto* dib = static_cast<const BITMAPINFO*>(GlobalLock(memory));
	if (!dib)
		return {};
	const auto& header = dib->bmiHeader;
	const unsigned int depth = header.biBitCount;
	const bool supportedDepth = depth == 1 || depth == 4 || depth == 8 ||
		depth == 16 || depth == 24 || depth == 32;
	if (header.biSize >= sizeof(BITMAPINFOHEADER) && header.biSize <= size &&
		header.biWidth > 0 && header.biHeight != 0 && header.biPlanes == 1 &&
		header.biCompression == BI_RGB && supportedDepth)
	{
		const auto height = static_cast<unsigned long long>(
			header.biHeight < 0 ? -static_cast<long long>(header.biHeight) : header.biHeight);
		const unsigned long long stride = ((static_cast<unsigned long long>(header.biWidth) * depth + 31) / 32) * 4;
		const auto palette = static_cast<unsigned long long>(header.biClrUsed ?
			header.biClrUsed : (depth <= 8 ? (1u << depth) : 0)) * sizeof(RGBQUAD);
		const auto start = header.biSize + palette;
		if (start <= size && stride <= ClipboardMemoryLimit / height &&
			stride * height <= size - start)
		{
			void* bits = nullptr;
			HBITMAP bitmap = CreateDIBSection(nullptr, dib, DIB_RGB_COLORS, &bits, nullptr, 0);
			if (bitmap && bits)
			{
				memcpy(bits, reinterpret_cast<const char*>(dib) + start,
					static_cast<size_t>(stride * height));
				CImage image;
				image.Attach(bitmap);
				IStream* stream = nullptr;
				if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)))
				{
					STATSTG stat{};
					HGLOBAL png = nullptr;
					if (SUCCEEDED(image.Save(stream, Gdiplus::ImageFormatPNG)) &&
						SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) &&
						stat.cbSize.QuadPart > 0 && stat.cbSize.QuadPart <= ClipboardMemoryLimit &&
						SUCCEEDED(GetHGlobalFromStream(stream, &png)))
					{
						const auto* bytes = static_cast<const char*>(GlobalLock(png));
						if (bytes)
						{
							result.assign(bytes, static_cast<size_t>(stat.cbSize.QuadPart));
							GlobalUnlock(png);
						}
					}
					stream->Release();
				}
				image.Detach();
			}
			if (bitmap)
				DeleteObject(bitmap);
		}
	}
	GlobalUnlock(memory);
	return result;
}

void ReadFiles(std::vector<ClipFileDesc>& files)
{
	const auto drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
	if (!drop)
		return;
	const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
	for (UINT index = 0; index < count && files.size() < ClipboardFileLimit; ++index)
	{
		const UINT length = DragQueryFileW(drop, index, nullptr, 0);
		if (!length || length > 32767)
			continue;
		std::wstring path(length + 1, L'\0');
		if (DragQueryFileW(drop, index, path.data(), length + 1) != length)
			continue;
		path.resize(length);
		const std::string utf8 = WideToUtf8(path);
		ClipFileDesc desc{};
		if (utf8.empty() || utf8.size() >= sizeof(desc.name))
			continue;
		if (!FileRoot().empty())
		{
			std::wstring allowed;
			if (!ResolveFilePath(utf8, allowed))
				continue;
			path = std::move(allowed);
		}
		WIN32_FILE_ATTRIBUTE_DATA attributes;
		if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes) ||
			(attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
			continue;
		desc.size = (static_cast<unsigned long long>(attributes.nFileSizeHigh) << 32) |
			attributes.nFileSizeLow;
		memcpy(desc.name, utf8.data(), utf8.size());
		files.push_back(desc);
	}
}

HGLOBAL CopyGlobal(const void* bytes, size_t size)
{
	if (size == 0)
		return nullptr;
	const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
	if (!memory)
		return nullptr;
	void* target = GlobalLock(memory);
	if (!target)
	{
		GlobalFree(memory);
		return nullptr;
	}
	memcpy(target, bytes, size);
	GlobalUnlock(memory);
	return memory;
}

DWORD PublishGlobal(HWND owner, UINT format, HGLOBAL memory, DWORD appendSequence = 0)
{
	if (!memory)
		return 0;
	if (owner && format)
	{
		OpenClipboardScope clipboard(owner);
		if (clipboard && ((appendSequence && GetClipboardSequenceNumber() == appendSequence &&
			GetClipboardOwner() == owner) || (!appendSequence && EmptyClipboard())) &&
			SetClipboardData(format, memory))
			return GetClipboardSequenceNumber();
	}
	GlobalFree(memory);
	return 0;
}
}

std::wstring DecodeClipboardUtf8(std::string_view text)
{
	if (text.empty())
		return {};
	const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
		static_cast<int>(text.size()), nullptr, 0);
	if (!length)
		return {};
	std::wstring wide(length, L'\0');
	if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
		static_cast<int>(text.size()), wide.data(), length))
		return {};
	return wide;
}

bool ReadClipboardSnapshot(ClipboardSnapshot& snapshot)
{
	OpenClipboardScope clipboard(nullptr);
	if (!clipboard)
		return false;
	snapshot = {};
	snapshot.sequence = GetClipboardSequenceNumber();
	ReadFiles(snapshot.files);
	if (!snapshot.files.empty())
		snapshot.format = RC_CF_FILES;
	else if (ReadText(snapshot.data, snapshot.format))
	{
		snapshot.html = ReadBytes(RegisterClipboardFormatA("HTML Format"), 1);
		snapshot.rtf = ReadBytes(RegisterClipboardFormatA("Rich Text Format"), 1);
		if (!snapshot.html.empty())
			snapshot.format |= RC_CF_HTML;
		if (!snapshot.rtf.empty())
			snapshot.format |= RC_CF_RTF;
	}
	else
	{
		snapshot.data = ReadPng();
		if (!snapshot.data.empty())
			snapshot.format = RC_CF_PNG;
	}
	return true;
}

bool ReadClipboardText(std::string& text)
{
	OpenClipboardScope clipboard(nullptr);
	int format = 0;
	return clipboard && ReadText(text, format);
}

DWORD WriteClipboardText(HWND owner, const std::string& text)
{
	const std::wstring wide = DecodeClipboardUtf8(text);
	if ((wide.empty() && !text.empty()) || wide.find(L'\0') != std::wstring::npos)
		return 0;
	return PublishGlobal(owner, CF_UNICODETEXT,
		CopyGlobal(wide.c_str(), (wide.size() + 1) * sizeof(wchar_t)));
}

DWORD AppendClipboardFormat(HWND owner, DWORD expectedSequence, int format, const std::string& data)
{
	if (!expectedSequence || data.empty())
		return 0;
	const UINT id = RegisterClipboardFormatA(format == RC_CF_HTML ? "HTML Format" : "Rich Text Format");
	return PublishGlobal(owner, id, CopyGlobal(data.data(), data.size()), expectedSequence);
}

static HGLOBAL MakeClipboardFileList(const std::vector<std::wstring>& paths)
{
	if (paths.empty())
		return nullptr;
	std::wstring list;
	for (const auto& path : paths)
	{
		list += path;
		list.push_back(L'\0');
	}
	const RcDropFiles drop{ sizeof(RcDropFiles), {}, FALSE, TRUE };
	std::string data(reinterpret_cast<const char*>(&drop), sizeof(drop));
	data.append(reinterpret_cast<const char*>(list.c_str()), (list.size() + 1) * sizeof(wchar_t));
	return CopyGlobal(data.data(), data.size());
}

DWORD WriteClipboardFiles(HWND owner, const std::vector<std::wstring>& paths)
{
	return PublishGlobal(owner, CF_HDROP, MakeClipboardFileList(paths));
}

DWORD AdvertiseClipboardFiles(HWND owner)
{
	if (!owner)
		return 0;
	OpenClipboardScope clipboard(owner);
	if (!clipboard || !EmptyClipboard())
		return 0;
	SetClipboardData(CF_HDROP, nullptr);
	return IsClipboardFormatAvailable(CF_HDROP) ? GetClipboardSequenceNumber() : 0;
}

bool RenderClipboardFiles(const std::vector<std::wstring>& paths)
{
	const HGLOBAL data = MakeClipboardFileList(paths);
	if (!data)
		return false;
	if (SetClipboardData(CF_HDROP, data))
		return true;
	GlobalFree(data);
	return false;
}

DWORD ClearClipboard(HWND owner)
{
	if (!owner)
		return 0;
	OpenClipboardScope clipboard(owner);
	return clipboard && EmptyClipboard() ? GetClipboardSequenceNumber() : 0;
}

DWORD WriteClipboardPng(HWND owner, const std::string& png)
{
	if (!owner || png.size() < 24 || png.compare(0, 8, "\x89PNG\r\n\x1A\n") != 0)
		return 0;
	auto readDimension = [&png](size_t offset)
	{
		unsigned int value = 0;
		for (size_t i = 0; i < 4; ++i)
			value = (value << 8) | static_cast<unsigned char>(png[offset + i]);
		return value;
	};
	const auto width = readDimension(16), height = readDimension(20);
	if (png.compare(12, 4, "IHDR") != 0 || !width || !height ||
		static_cast<unsigned long long>(width) * height > 16 * 1024 * 1024)
		return 0;

	const UINT format = RegisterClipboardFormatA("PNG");
	const HGLOBAL raw = format ? CopyGlobal(png.data(), png.size()) : nullptr;
	if (!raw)
		return 0;
	HBITMAP bitmap = nullptr;
	IStream* stream = nullptr;
	if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)))
	{
		ULONG written = 0;
		LARGE_INTEGER start{};
		CImage image;
		if (SUCCEEDED(stream->Write(png.data(), static_cast<ULONG>(png.size()), &written)) &&
			written == png.size() && SUCCEEDED(stream->Seek(start, STREAM_SEEK_SET, nullptr)) &&
			SUCCEEDED(image.Load(stream)))
			bitmap = image.Detach();
		stream->Release();
	}

	OpenClipboardScope clipboard(owner);
	if (!clipboard || !EmptyClipboard() || !SetClipboardData(format, raw))
	{
		GlobalFree(raw);
		if (bitmap)
			DeleteObject(bitmap);
		return 0;
	}
	if (bitmap && !SetClipboardData(CF_BITMAP, bitmap))
		DeleteObject(bitmap);
	return GetClipboardSequenceNumber();
}
