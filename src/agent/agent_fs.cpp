#include "agent_session.h"
#include "agent_fs.h"
#include "agent_paths.h"
#include <cstdio>

namespace
{
std::string FormatFileTime(const FILETIME& time)
{
	FILETIME local;
	SYSTEMTIME value;
	if (!FileTimeToLocalFileTime(&time, &local) || !FileTimeToSystemTime(&local, &value))
		return {};
	char buffer[32];
	sprintf_s(buffer, "%04d-%02d-%02d %02d:%02d",
		value.wYear, value.wMonth, value.wDay, value.wHour, value.wMinute);
	return buffer;
}

std::string ListDirectory(const std::wstring& path)
{
	std::wstring pattern = path;
	if (pattern.back() != L'\\' && pattern.back() != L'/')
		pattern += L'\\';
	pattern += L'*';

	WIN32_FIND_DATAW entry;
	const HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
	if (search == INVALID_HANDLE_VALUE)
		return "err:无法打开目录 " + WideToAnsi(path);

	std::string result = "@path\t" + WideToAnsi(path) + "\n";
	do
	{
		if (wcscmp(entry.cFileName, L".") == 0)
			continue;
		const bool isDirectory = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
		const auto size = (static_cast<unsigned long long>(entry.nFileSizeHigh) << 32) | entry.nFileSizeLow;
		char line[1400];
		_snprintf_s(line, _TRUNCATE, "%c\t%s\t%llu\t%s\n",
			isDirectory ? 'D' : 'F', WideToAnsi(entry.cFileName).c_str(),
			size, FormatFileTime(entry.ftLastWriteTime).c_str());
		result += line;
	} while (FindNextFileW(search, &entry));
	FindClose(search);
	return result;
}

std::string FileOperationError(const char* message, DWORD code)
{
	char buffer[160];
	_snprintf_s(buffer, _TRUNCATE, "err:%s(%lu)", message, code);
	return buffer;
}

std::string ApplyFileOperation(const FileOp& request)
{
	std::wstring source, destination;
	if (!ResolveFilePath(request.path1, source) ||
		(request.op == RC_OP_RENAME && !ResolveFilePath(request.path2, destination)))
		return "err:路径越权";

	switch (request.op)
	{
	case RC_OP_DELETE:
		if (DeleteFileW(source.c_str()) || RemoveDirectoryW(source.c_str()))
			return "ok";
		return FileOperationError("删除失败", GetLastError());
	case RC_OP_MKDIR:
	{
		EnsureParentDirectories(source);
		if (CreateDirectoryW(source.c_str(), nullptr))
			return "ok";
		const DWORD error = GetLastError();
		if (error == ERROR_ALREADY_EXISTS)
		{
			const DWORD attributes = GetFileAttributesW(source.c_str());
			if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
				return "ok";
		}
		return FileOperationError("创建目录失败", error);
	}
	case RC_OP_RENAME:
		if (MoveFileW(source.c_str(), destination.c_str()))
			return "ok";
		return FileOperationError("重命名失败", GetLastError());
	default:
		return "err:未知文件操作";
	}
}
}

void HandleFileList(Packet* packet)
{
	std::string path(packet->body, static_cast<size_t>(packet->header.body_len));
	if (path.empty())
		path = FileRoot().empty() ? "C:\\" : FileRoot();
	std::wstring resolved;
	if (!ResolveFilePath(path, resolved))
	{
		SendText(Sess().clientSock, CMD_FILE_LIST_RES, "err:路径越权(不允许 .. 或超出 --root 沙箱)");
		return;
	}
	SendText(Sess().clientSock, CMD_FILE_LIST_RES, ListDirectory(resolved));
}

void HandleFileOp(Packet* packet)
{
	if (packet->header.body_len < static_cast<int>(sizeof(FileOp)))
		return;
	FileOp request;
	memcpy(&request, packet->body, sizeof(request));
	request.path1[sizeof(request.path1) - 1] = '\0';
	request.path2[sizeof(request.path2) - 1] = '\0';
	const std::string result = ApplyFileOperation(request);
	Log("file op %d: %s -> %s", request.op, request.path1, result.c_str());
	SendText(Sess().clientSock, CMD_FILE_OP_RES, result);
}
