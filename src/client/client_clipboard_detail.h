#pragma once

#include "client_core.h"
#include "../common/protocol.h"
#include <cstdio>
#include <functional>
#include <string_view>
#include <vector>

namespace ClientClipboard
{
constexpr size_t MaxMemory = 4 * 1024 * 1024;
constexpr size_t ChunkSize = 64 * 1024;
constexpr size_t MaxFiles = 256;
constexpr int TextFormats = RC_CF_TEXT | RC_CF_UNICODE;
constexpr int RichFormats = RC_CF_HTML | RC_CF_RTF;
constexpr int Formats = TextFormats | RichFormats | RC_CF_FILES | RC_CF_PNG | RC_CF_DIB;

struct LocalFile
{
	std::wstring path;
	ClipFileDesc descriptor;
};

struct Memory
{
	int formats = 0;
	std::string text, html, rtf, png;
};

struct Snapshot
{
	DWORD sequence = 0;
	Memory memory;
	std::vector<LocalFile> files;
};

enum class PublishResult { Published, Busy, Superseded, Failed };
bool ReadSnapshot(HWND owner, Snapshot& snapshot);
PublishResult PublishMemory(HWND owner, DWORD expected, const Memory& memory);
PublishResult PublishDelayedFiles(HWND owner, DWORD expected);
bool RenderFileList(const std::vector<std::wstring>& files);
void ClearDelayedFiles(HWND owner);
std::wstring DecodeUtf8(std::string_view value);
std::string EncodeUtf8(std::wstring_view value);

std::vector<LocalFile> ReadFiles();
struct OfferedFile
{
	unsigned int wireIndex;
	unsigned long long size;
	std::wstring name;
};
bool DecodeFileOffer(const ClipMsg& message, std::string_view data, std::vector<OfferedFile>& files);
bool StreamFile(const LocalFile& file, unsigned long long offset,
	const std::function<bool(unsigned long long, std::string_view, bool)>& send);

class FileReceiver
{
public:
	enum class Result { More, Next, Complete, Failed };
	explicit FileReceiver(std::vector<OfferedFile> offer);
	~FileReceiver();

	Result Append(const ClipMsg& message, std::string_view data);
	unsigned int Index() const { return files[index].wireIndex; }
	unsigned long long Offset() const { return offset; }
	const std::vector<std::wstring>& Paths() const { return paths; }
	void Preserve() { preserve = true; }

private:
	std::vector<OfferedFile> files;
	std::vector<std::wstring> paths;
	std::wstring root;
	FILE* output = nullptr;
	size_t index = 0;
	unsigned long long offset = 0;
	bool preserve = false;
};
}
