#include "agent_session.h"
#include "agent_paths.h"
#include "agent_transfer.h"
#include <objbase.h>
#include <climits>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <map>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace
{
using FileHandle = std::unique_ptr<FILE, decltype(&fclose)>;

struct DownloadJob
{
	unsigned int id;
	unsigned long long offset;
	std::wstring path;
	SOCKET socket;
	unsigned long long sessionId;
};

struct PendingPath
{
	std::wstring name;

	PendingPath() = default;
	PendingPath(PendingPath&& other) noexcept : name(std::exchange(other.name, {})) {}
	~PendingPath()
	{
		if (!name.empty())
			DeleteFileW(name.c_str());
	}
};

struct Upload
{
	PendingPath pending;
	FileHandle file{ nullptr, fclose };
	std::wstring destination;
	unsigned long long nextOffset = 0;
	unsigned long long expectedSize = 0;
	bool resumed = false;
	const char* error = nullptr;
};

std::map<unsigned int, Upload> uploads;

FileHandle OpenFile(const std::wstring& path, const wchar_t* mode)
{
	FILE* file = nullptr;
	_wfopen_s(&file, path.c_str(), mode);
	return FileHandle(file, fclose);
}

std::wstring ExtendedAbsolutePath(std::wstring path)
{
	// A generated sibling may exceed MAX_PATH even when the requested name fits.
	if (path.size() < MAX_PATH || path.rfind(L"\\\\?\\", 0) == 0)
		return path;
	for (auto& ch : path)
	{
		if (ch == L'/')
			ch = L'\\';
	}
	if (path.rfind(L"\\\\", 0) == 0)
		return L"\\\\?\\UNC\\" + path.substr(2);
	if (path.size() >= 3 && path[1] == L':' && path[2] == L'\\')
		return L"\\\\?\\" + path;
	return path;
}

DWORD OpenStagedUpload(Upload& upload, const std::wstring& path)
{
	const DWORD attributes = GetFileAttributesW(path.c_str());
	if (attributes != INVALID_FILE_ATTRIBUTES &&
		(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)))
		return ERROR_ACCESS_DENIED;

	GUID id;
	wchar_t suffix[40];
	if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, _countof(suffix)))
		return ERROR_GEN_FAILURE;
	const size_t slash = path.find_last_of(L"\\/");
	const size_t prefix = slash != std::wstring::npos ? slash + 1 :
		(path.size() >= 2 && path[1] == L':' ? 2 : 0);
	std::wstring temporary = ExtendedAbsolutePath(path.substr(0, prefix) + L".rcu-" + suffix + L".tmp");
	const HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
		CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE)
		return GetLastError();
	upload.pending.name = std::move(temporary);

	const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY | _O_WRONLY);
	if (fd == -1)
	{
		CloseHandle(handle);
		return ERROR_OPEN_FAILED;
	}
	upload.file.reset(_fdopen(fd, "wb"));
	if (!upload.file)
	{
		_close(fd);
		return ERROR_OPEN_FAILED;
	}
	upload.destination = path;
	return ERROR_SUCCESS;
}

bool CommitStagedUpload(Upload& upload)
{
	const std::wstring& temporary = upload.pending.name;
	const std::wstring& destination = upload.destination;
	if (!FileRoot().empty())
	{
		std::wstring checked;
		if (!ResolveFilePath(WideToUtf8(destination), checked) || checked != destination)
			return false;
	}

	// ReplaceFile preserves the original DACL and attributes. Its backup lets us
	// restore the original if Windows moves it before failing to rename the upload.
	const std::wstring backup = ExtendedAbsolutePath(temporary + L".bak");
	if (ReplaceFileW(destination.c_str(), temporary.c_str(), backup.c_str(), 0, nullptr, nullptr))
	{
		if (!DeleteFileW(backup.c_str()))
			Log("upload committed, backup remains: %s", WideToUtf8(backup).c_str());
		return true;
	}
	const DWORD error = GetLastError();
	if (error == ERROR_FILE_NOT_FOUND)
		return MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
	if (error == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2 &&
		!MoveFileExW(backup.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH))
		Log("upload commit failed, original backup: %s", WideToUtf8(backup).c_str());
	Log("upload commit failed: %lu", error);
	return false;
}

bool SeekWithinFile(FILE* file, unsigned long long offset)
{
	if (offset == 0)
		return true;
	if (offset > LLONG_MAX || _fseeki64(file, 0, SEEK_END) != 0)
		return false;
	const auto size = _ftelli64(file);
	return size >= 0 && offset <= static_cast<unsigned long long>(size)
		&& _fseeki64(file, static_cast<long long>(offset), SEEK_SET) == 0;
}

void SendDownloadEnd(const DownloadJob& job, unsigned long long offset, unsigned int flags)
{
	const FileChunk chunk = { job.id, offset, 0, flags };
	SendSessionCmd(job.socket, CMD_FILE_END, reinterpret_cast<const char*>(&chunk), sizeof(chunk), job.sessionId);
}

DWORD WINAPI SendDownload(LPVOID arg)
{
	std::unique_ptr<DownloadJob> job(static_cast<DownloadJob*>(arg));
	const auto file = OpenFile(job->path, L"rb");
	if (!file || !SeekWithinFile(file.get(), job->offset))
	{
		SendDownloadEnd(*job, job->offset, RC_FF_ERROR);
		Log("download failed: cannot open file or seek (id=%u)", job->id);
		return 0;
	}

	std::vector<char> body(sizeof(FileChunk) + RC_FILE_CHUNK);
	unsigned long long offset = job->offset;
	unsigned int flags = RC_FF_BEGIN;
	for (;;)
	{
		const size_t count = fread(body.data() + sizeof(FileChunk), 1, RC_FILE_CHUNK, file.get());
		if (count == 0)
			break;
		const FileChunk chunk = { job->id, offset, static_cast<unsigned int>(count), flags };
		memcpy(body.data(), &chunk, sizeof(chunk));
		if (!SendSessionCmd(job->socket, CMD_FILE_DATA, body.data(),
			static_cast<int>(sizeof(chunk) + count), job->sessionId))
			return 0;
		offset += count;
		flags = RC_FF_DATA;
	}

	const bool failed = ferror(file.get()) != 0;
	SendDownloadEnd(*job, offset, failed ? RC_FF_ERROR : RC_FF_END);
	Log("download finished id=%u bytes=%llu failed=%d", job->id, offset, failed);
	return 0;
}

void ReportUploadError(unsigned int id, unsigned long long offset, const char* reason)
{
	const FileChunk chunk = { id, offset, 0, RC_FF_ERROR };
	const SOCKET socket = Sess().clientSock;
	SendCmd(socket, CMD_FILE_END, reinterpret_cast<const char*>(&chunk), sizeof(chunk));
	SendText(socket, CMD_FILE_PROGRESS, std::string("上传失败: ") + reason);
	Log("upload failed id=%u offset=%llu (%s)", id, offset, reason);
}

std::wstring DesktopFallback(const std::wstring& requestedPath)
{
	const size_t slash = requestedPath.find_last_of(L"\\/");
	const std::wstring name = slash == std::wstring::npos ? requestedPath : requestedPath.substr(slash + 1);
	if (name.empty())
		return {};

	wchar_t profile[MAX_PATH];
	const DWORD length = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
	if (length == 0 || length >= MAX_PATH)
		return {};

	const std::wstring base = profile;
	std::wstring desktop = base + L"\\Desktop";
	const DWORD localAttributes = GetFileAttributesW(desktop.c_str());
	if (localAttributes == INVALID_FILE_ATTRIBUTES || !(localAttributes & FILE_ATTRIBUTE_DIRECTORY))
	{
		const std::wstring oneDrive = base + L"\\OneDrive\\Desktop";
		const DWORD attributes = GetFileAttributesW(oneDrive.c_str());
		if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
			desktop = oneDrive;
		else
			CreateDirectoryW(desktop.c_str(), nullptr);
	}
	return desktop + L"\\" + name;
}

bool ReadFileRequest(Packet* packet, FileRequest& request)
{
	if (packet->header.body_len < static_cast<int>(sizeof(request)))
		return false;
	memcpy(&request, packet->body, sizeof(request));
	request.path[sizeof(request.path) - 1] = '\0';
	return true;
}
}

void HandleFileDownload(Packet* packet)
{
	FileRequest request;
	if (!ReadFileRequest(packet, request))
		return;

	DownloadJob job{ request.file_id, request.offset, {}, Sess().clientSock, Sess().sessionId.load() };
	if (!ResolveFilePath(request.path, job.path))
	{
		SendDownloadEnd(job, request.offset, RC_FF_ERROR);
		return;
	}

	auto* queued = new (std::nothrow) DownloadJob(std::move(job));
	if (!queued)
	{
		SendDownloadEnd(job, request.offset, RC_FF_ERROR);
		return;
	}
	HANDLE thread = CreateThread(nullptr, 0, SendDownload, queued, 0, nullptr);
	if (thread != nullptr)
	{
		CloseHandle(thread);
		return;
	}
	SendDownloadEnd(*queued, request.offset, RC_FF_ERROR);
	delete queued;
	Log("create download thread failed");
}

void HandleFileUploadBegin(Packet* packet)
{
	FileRequest request;
	if (!ReadFileRequest(packet, request))
		return;

	// A repeated begin supersedes the old transfer and closes its handle before reopening.
	uploads.erase(request.file_id);
	std::wstring path;
	if (!ResolveFilePath(request.path, path))
	{
		ReportUploadError(request.file_id, request.offset, "路径越权");
		return;
	}
	if (request.offset > LLONG_MAX || (request.file_size && request.offset > request.file_size))
	{
		ReportUploadError(request.file_id, request.offset, "断点位置无效");
		return;
	}

	Upload upload;
	upload.nextOffset = request.offset;
	upload.expectedSize = request.file_size;
	upload.resumed = request.offset != 0;
	if (upload.resumed)
	{
		upload.file = OpenFile(path, L"r+b");
		if (!upload.file || !SeekWithinFile(upload.file.get(), request.offset))
		{
			ReportUploadError(request.file_id, request.offset, "无法打开续传文件或断点位置超出目标文件");
			return;
		}
	}
	else
	{
		DWORD error = OpenStagedUpload(upload, path);
		if (error == ERROR_PATH_NOT_FOUND || error == ERROR_FILE_NOT_FOUND)
		{
			EnsureParentDirectories(path);
			error = OpenStagedUpload(upload, path);
		}
		if (error != ERROR_SUCCESS && FileRoot().empty() &&
			(error == ERROR_ACCESS_DENIED || error == ERROR_PATH_NOT_FOUND || error == ERROR_FILE_NOT_FOUND))
		{
			const std::wstring fallback = DesktopFallback(path);
			if (!fallback.empty())
			{
				error = OpenStagedUpload(upload, fallback);
				if (error == ERROR_SUCCESS)
				{
					const std::string destination = WideToUtf8(fallback);
					SendText(Sess().clientSock, CMD_FILE_PROGRESS,
						"上传提示: 原目标不可写, 已自动改存到被控端 " + destination);
					Log("upload fallback -> %s", destination.c_str());
				}
			}
		}
		if (error != ERROR_SUCCESS)
		{
			char message[96];
			_snprintf_s(message, _TRUNCATE, "无法创建上传文件 [Windows=%lu]", error);
			ReportUploadError(request.file_id, request.offset, message);
			return;
		}
	}

	uploads.emplace(request.file_id, std::move(upload));
	Log("upload begin id=%u -> %s (offset=%llu)", request.file_id, request.path, request.offset);
}

void HandleFileData(Packet* packet)
{
	if (packet->header.body_len < static_cast<int>(sizeof(FileChunk)))
		return;
	FileChunk chunk;
	memcpy(&chunk, packet->body, sizeof(chunk));
	const auto found = uploads.find(chunk.file_id);
	if (found == uploads.end() || found->second.error)
		return;

	auto& upload = found->second;
	const auto payload = static_cast<unsigned int>(packet->header.body_len - sizeof(FileChunk));
	if (payload == 0 || payload > RC_FILE_CHUNK || payload != chunk.data_len ||
		chunk.offset != upload.nextOffset || payload > LLONG_MAX - upload.nextOffset ||
		(upload.expectedSize && payload > upload.expectedSize - upload.nextOffset))
	{
		upload.error = "文件分块长度或偏移无效";
		return;
	}
	if (fwrite(packet->body + sizeof(FileChunk), 1, payload, upload.file.get()) != payload)
	{
		upload.error = "被控端磁盘写入错误";
		return;
	}
	upload.nextOffset += payload;
}

void HandleFileEnd(Packet* packet)
{
	if (packet->header.body_len < static_cast<int>(sizeof(FileChunk)))
		return;
	FileChunk chunk;
	memcpy(&chunk, packet->body, sizeof(chunk));
	const auto found = uploads.find(chunk.file_id);
	if (found == uploads.end())
		return;

	Upload upload = std::move(found->second);
	uploads.erase(found);
	const char* error = upload.error;
	if (chunk.flags & RC_FF_ERROR)
		error = "控制端中止上传";
	else if (chunk.flags != RC_FF_END || chunk.data_len != 0 ||
		chunk.offset != upload.nextOffset ||
		(upload.expectedSize && upload.nextOffset != upload.expectedSize))
		error = "文件结束位置或大小不匹配";

	if (!error && upload.resumed && upload.expectedSize &&
		(fflush(upload.file.get()) != 0 ||
			_chsize_s(_fileno(upload.file.get()), upload.nextOffset) != 0))
		error = "被控端无法提交续传文件";
	if (fclose(upload.file.release()) != 0 && !error)
		error = "被控端磁盘写入错误";
	if (!error && !upload.resumed)
	{
		if (CommitStagedUpload(upload))
			upload.pending.name.clear();
		else
			error = "无法提交上传文件";
	}
	if (error)
	{
		ReportUploadError(chunk.file_id, upload.nextOffset, error);
		return;
	}

	char message[128];
	_snprintf_s(message, _TRUNCATE, "上传完成 file_id=%u 共 %llu 字节", chunk.file_id, upload.nextOffset);
	SendText(Sess().clientSock, CMD_FILE_PROGRESS, message);
	Log("upload finished id=%u bytes=%llu", chunk.file_id, upload.nextOffset);
}

void ResetFileUploads()
{
	uploads.clear();
}
