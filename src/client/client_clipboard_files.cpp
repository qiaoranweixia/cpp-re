// Clipboard file descriptors, source streaming and destination staging.
#include "client_clipboard_detail.h"
#include <atomic>
#include <filesystem>
#include <memory>
#include <shellapi.h>
#include <utility>

namespace ClientClipboard
{
namespace
{
std::wstring SafeBasename(std::string_view value)
{
	const auto separator = value.find_last_of("\\/");
	if (separator != std::string_view::npos)
		value.remove_prefix(separator + 1);
	auto name = DecodeUtf8(value);
	if (name.empty() || name == L"." || name == L".." || name.back() == L'.' || name.back() == L' ' ||
		name.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos)
		return {};
	for (wchar_t c : name)
		if (c < 32) return {};
	// The DOS device aliases are special even when an extension is present.
	const std::wstring device = name.substr(0, name.find(L'.'));
	const wchar_t* const reserved[] = {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$",
		L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7", L"COM8", L"COM9",
		L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9"};
	for (const auto* candidate : reserved)
		if (CompareStringOrdinal(device.c_str(), -1, candidate, -1, TRUE) == CSTR_EQUAL) return {};
	return name;
}

std::wstring MakeStageDirectory()
{
	namespace fs = std::filesystem;
	std::error_code error;
	const auto base = fs::temp_directory_path(error) / L"RemoteControlClipboard";
	if (error) return {};
	fs::create_directory(base, error);
	if (error) return {};
	static std::atomic<unsigned long> next{0};
	const auto path = base / (std::to_wstring(GetCurrentProcessId()) + L"-" +
		std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++next));
	return fs::create_directory(path, error) ? path.wstring() : std::wstring{};
}
}

std::vector<LocalFile> ReadFiles()
{
	std::vector<LocalFile> files;
	const auto drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
	if (!drop) return files;
	const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
	for (UINT i = 0; i < count && i < MaxFiles; ++i)
	{
		const UINT length = DragQueryFileW(drop, i, nullptr, 0);
		if (!length || length > 32767) continue;
		std::wstring path(length + 1, L'\0');
		if (DragQueryFileW(drop, i, path.data(), length + 1) != length) continue;
		path.resize(length);
		const auto name = EncodeUtf8(std::filesystem::path(path).filename().wstring());
		WIN32_FILE_ATTRIBUTE_DATA attributes{};
		if (name.empty() || name.size() >= sizeof(ClipFileDesc::name) ||
			!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes) ||
			(attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
			continue;
		ClipFileDesc descriptor{};
		descriptor.size = (static_cast<unsigned long long>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
		const auto ticks = (static_cast<unsigned long long>(attributes.ftLastWriteTime.dwHighDateTime) << 32) |
			attributes.ftLastWriteTime.dwLowDateTime;
		if (ticks >= 116444736000000000ULL)
			descriptor.mtime = static_cast<unsigned int>((ticks - 116444736000000000ULL) / 10000000ULL);
		memcpy(descriptor.name, name.data(), name.size());
		files.push_back({std::move(path), descriptor});
	}
	return files;
}

bool DecodeFileOffer(const ClipMsg& message, std::string_view data, std::vector<OfferedFile>& files)
{
	if (message.count <= 0 || static_cast<size_t>(message.count) > MaxFiles ||
		data.size() != static_cast<size_t>(message.count) * sizeof(ClipFileDesc))
		return false;
	std::vector<OfferedFile> result;
	for (int i = 0; i < message.count; ++i)
	{
		ClipFileDesc descriptor;
		memcpy(&descriptor, data.data() + i * sizeof(descriptor), sizeof(descriptor));
		const auto end = static_cast<const char*>(memchr(descriptor.name, '\0', sizeof(descriptor.name)));
		if (!end) return false;
		if (descriptor.is_dir) continue;
		auto name = SafeBasename(std::string_view(descriptor.name, end - descriptor.name));
		if (name.empty()) return false;
		result.push_back({static_cast<unsigned int>(i), descriptor.size, std::move(name)});
	}
	files = std::move(result);
	return !files.empty();
}

bool StreamFile(const LocalFile& file, unsigned long long offset,
	const std::function<bool(unsigned long long, std::string_view, bool)>& send)
{
	if (offset > file.descriptor.size || offset > 0x7fffffffffffffffULL) return false;
	FILE* source = nullptr;
	if (_wfopen_s(&source, file.path.c_str(), L"rb") != 0 || !source)
		return false;
	const std::unique_ptr<FILE, decltype(&fclose)> input(source, fclose);
	if (_fseeki64(source, 0, SEEK_END) != 0 ||
		_ftelli64(source) != static_cast<long long>(file.descriptor.size) ||
		_fseeki64(source, static_cast<long long>(offset), SEEK_SET) != 0)
		return false;

	std::vector<char> buffer(ChunkSize);
	do
	{
		const auto remaining = file.descriptor.size - offset;
		const size_t count = remaining < buffer.size() ? static_cast<size_t>(remaining) : buffer.size();
		if (count && fread(buffer.data(), 1, count, source) != count)
			return false;
		const bool last = count == remaining;
		if (!send(offset, std::string_view(buffer.data(), count), last))
			return false;
		offset += count;
	} while (offset < file.descriptor.size);
	return true;
}

FileReceiver::FileReceiver(std::vector<OfferedFile> offer) : files(std::move(offer)) {}
FileReceiver::~FileReceiver()
{
	if (output) fclose(output);
	if (!preserve && !root.empty())
	{
		std::error_code error;
		for (const auto& path : paths)
		{
			std::filesystem::remove(path, error);
			std::filesystem::remove(std::filesystem::path(path).parent_path(), error);
		}
		std::filesystem::remove(root, error);
	}
}

FileReceiver::Result FileReceiver::Append(const ClipMsg& message, std::string_view data)
{
	if (index >= files.size()) return Result::Failed;
	const auto& file = files[index];
	if (message.seq != file.wireIndex || message.offset != offset || message.size != file.size ||
		data.size() > ChunkSize || offset > file.size || data.size() > file.size - offset ||
		(message.last != 0) != (data.size() == file.size - offset) ||
		(data.empty() && !message.last))
		return Result::Failed;

	if (!output)
	{
		if (root.empty()) root = MakeStageDirectory();
		if (root.empty()) return Result::Failed;
		const auto directory = std::filesystem::path(root) / std::to_wstring(index);
		if (!CreateDirectoryW(directory.c_str(), nullptr)) return Result::Failed;
		auto path = (directory / file.name).wstring();
		paths.push_back(std::move(path));
		if (_wfopen_s(&output, paths.back().c_str(), L"wb") != 0 || !output) return Result::Failed;
	}
	if (!data.empty() && fwrite(data.data(), 1, data.size(), output) != data.size())
		return Result::Failed;
	offset += data.size();
	if (!message.last) return Result::More;
	const int closed = fclose(output);
	output = nullptr;
	if (closed != 0) return Result::Failed;
	offset = 0;
	return ++index == files.size() ? Result::Complete : Result::Next;
}
}
