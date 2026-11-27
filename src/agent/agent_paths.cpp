#include "agent_paths.h"
#include <windows.h>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
std::string fileRoot;
std::wstring resolvedRoot;

std::wstring ToWide(const std::string& text, UINT codePage, DWORD flags = 0)
{
	const int size = MultiByteToWideChar(codePage, flags, text.data(),
		static_cast<int>(text.size()), nullptr, 0);
	if (size <= 0)
		return {};

	std::wstring result(size, L'\0');
	if (!MultiByteToWideChar(codePage, flags, text.data(),
		static_cast<int>(text.size()), result.data(), size))
		return {};
	return result;
}

std::string FromWide(const std::wstring& text, UINT codePage)
{
	const int size = WideCharToMultiByte(codePage, 0, text.data(),
		static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
	if (size <= 0)
		return {};

	std::string result(size, '\0');
	if (!WideCharToMultiByte(codePage, 0, text.data(), static_cast<int>(text.size()),
		result.data(), size, nullptr, nullptr))
		return {};
	return result;
}

std::wstring ParentOf(const std::wstring& path)
{
	const size_t slash = path.find_last_of(L"\\/");
	if (slash == std::wstring::npos)
		return {};
	if (slash == 0 || (slash == 2 && path[1] == L':'))
		return path.substr(0, slash + 1);
	return path.substr(0, slash);
}

bool DirectoryExists(const std::wstring& path)
{
	const DWORD attributes = GetFileAttributesW(path.c_str());
	return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring DecodePath(const std::string& path)
{
	// The file page uses the system code page. Some upload callers send UTF-8.
	const std::wstring utf8 = ToWide(path, CP_UTF8, MB_ERR_INVALID_CHARS);
	const std::wstring ansi = ToWide(path, CP_ACP);
	if (utf8.empty())
		return ansi;
	if (ParentOf(utf8) != ParentOf(ansi) && !DirectoryExists(ParentOf(utf8))
		&& DirectoryExists(ParentOf(ansi)))
		return ansi;
	return utf8;
}

bool IsDeviceComponent(std::wstring_view part)
{
	part = part.substr(0, part.find(L'.'));
	const size_t last = part.find_last_not_of(L' ');
	if (last == std::wstring_view::npos)
		return false;
	part = part.substr(0, last + 1);
	for (const std::wstring_view name : { L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$" })
	{
		if (part.size() == name.size() &&
			CompareStringOrdinal(part.data(), static_cast<int>(part.size()),
				name.data(), static_cast<int>(name.size()), TRUE) == CSTR_EQUAL)
			return true;
	}
	if (part.size() != 4 || std::wstring_view(L"123456789¹²³").find(part.back()) == std::wstring_view::npos)
		return false;
	return CompareStringOrdinal(part.data(), 3, L"COM", 3, TRUE) == CSTR_EQUAL ||
		CompareStringOrdinal(part.data(), 3, L"LPT", 3, TRUE) == CSTR_EQUAL;
}

bool HasUnsafeComponents(const std::wstring& path, bool sandboxed)
{
	size_t begin = 0;
	while (begin < path.size())
	{
		const size_t end = path.find_first_of(L"\\/", begin);
		const auto part = std::wstring_view(path).substr(begin,
			end == std::wstring::npos ? end : end - begin);
		const size_t last = part.find_last_not_of(L' ');
		if (last != std::wstring::npos && part.compare(0, last + 1, L"..") == 0)
			return true;
		// Win32 strips trailing spaces and dots. Keep one unambiguous sandbox path.
		if (sandboxed && !part.empty() && part != L"." &&
			(part.back() == L'.' || part.back() == L' ' || IsDeviceComponent(part)))
			return true;
		if (end == std::wstring::npos)
			break;
		begin = end + 1;
	}
	return false;
}

std::wstring FullPath(std::wstring path)
{
	for (auto& ch : path)
	{
		if (ch == L'/')
			ch = L'\\';
	}
	// File-list clients historically sent bare drive names for drive roots.
	if (path.size() == 2 && path[1] == L':')
		path += L'\\';
	if (path.empty() || path.rfind(L"\\\\?\\", 0) == 0 || path.rfind(L"\\\\.\\", 0) == 0 ||
		path.find_first_of(L"*?") != std::wstring::npos ||
		path.find(L':', 2) != std::wstring::npos || path.front() == L':')
		return {};

	const DWORD length = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
	if (length == 0)
		return {};
	std::vector<wchar_t> buffer(length);
	const DWORD count = GetFullPathNameW(path.c_str(), length, buffer.data(), nullptr);
	if (count == 0 || count >= length)
		return {};
	std::wstring result(buffer.data(), count);
	while (result.size() > 3 && result.back() == L'\\')
		result.pop_back();
	return result;
}

bool ContainsPath(const std::wstring& root, const std::wstring& path)
{
	return path.size() >= root.size()
		&& CompareStringOrdinal(root.data(), static_cast<int>(root.size()), path.data(),
			static_cast<int>(root.size()), TRUE) == CSTR_EQUAL
		&& (path.size() == root.size() || root.back() == L'\\' || path[root.size()] == L'\\');
}

bool IsUncShareRoot(const std::wstring& path)
{
	if (path.rfind(L"\\\\", 0) != 0)
		return false;
	const size_t serverEnd = path.find(L'\\', 2);
	return serverEnd != std::wstring::npos && path.find(L'\\', serverEnd + 1) == std::wstring::npos;
}

bool UsesReparsePoint(const std::wstring& path, const std::wstring& root)
{
	std::wstring current = path;
	for (;;)
	{
		const DWORD attributes = GetFileAttributesW(current.c_str());
		if (attributes == INVALID_FILE_ATTRIBUTES)
		{
			const DWORD error = GetLastError();
			if (error == ERROR_BAD_NETPATH && current.size() == root.size() && IsUncShareRoot(root))
				return false; // GetFileAttributesW cannot query the share root itself.
			if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
				return true;
		}
		else if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
			return true;

		if (current.size() <= root.size())
			return false;
		current = ParentOf(current);
	}
}
}

void SetFileRoot(const std::string& root)
{
	fileRoot = root;
	resolvedRoot = root.empty() ? std::wstring() : FullPath(ToWide(root, CP_ACP));
}

const std::string& FileRoot()
{
	return fileRoot;
}

bool ResolveFilePath(const std::string& path, std::wstring& resolved)
{
	resolved.clear();
	if (path.empty() || path.find('\0') != std::string::npos)
		return false;
	std::wstring decoded = DecodePath(path);
	if (decoded.empty() || HasUnsafeComponents(decoded, !fileRoot.empty()))
		return false;
	if (fileRoot.empty())
	{
		resolved = std::move(decoded);
		return true;
	}

	decoded = FullPath(std::move(decoded));
	if (resolvedRoot.empty() || !ContainsPath(resolvedRoot, decoded) ||
		UsesReparsePoint(decoded, resolvedRoot))
		return false;
	resolved = std::move(decoded);
	return true;
}

void EnsureParentDirectories(const std::wstring& path)
{
	const std::wstring parent = ParentOf(path);
	for (size_t i = 0; i < parent.size(); ++i)
	{
		if (parent[i] != L'\\' && parent[i] != L'/')
			continue;
		// Skip empty components and the drive prefix.
		if (i <= 1 || (i == 2 && parent[1] == L':'))
			continue;
		CreateDirectoryW(parent.substr(0, i).c_str(), nullptr);
	}
	if (!parent.empty())
		CreateDirectoryW(parent.c_str(), nullptr);
}

std::string WideToUtf8(const std::wstring& text)
{
	return FromWide(text, CP_UTF8);
}

std::string WideToAnsi(const std::wstring& text)
{
	return FromWide(text, CP_ACP);
}

std::string AnsiToUtf8(const std::string& text)
{
	return WideToUtf8(ToWide(text, CP_ACP));
}
