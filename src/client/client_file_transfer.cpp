// 文件传输：会话绑定、下载落盘及上传分块。
#include "client_core.h"
#include "../common/protocol.h"
#include "client_file_transfer.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

struct FileDownload
{
	std::atomic<DownloadStatus> status{DownloadStatus::Pending};
	std::string destination;
	std::string temporary;
	HANDLE file = INVALID_HANDLE_VALUE;
	unsigned int id = 0;
	unsigned long long bytes = 0;
};

namespace
{
	std::mutex downloadLock;
	FileDownloadPtr activeDownload;
	std::atomic<bool> downloadActive{false};
	std::atomic<unsigned int> activeUploads{0};
	std::atomic<unsigned int> nextFileId{1000};

	std::string AbsoluteFilePath(const std::string& path, size_t& filenameOffset)
	{
		if (path.empty())
			return {};
		const DWORD capacity = GetFullPathNameA(path.c_str(), 0, nullptr, nullptr);
		if (!capacity)
			return {};
		std::string result(capacity, '\0');
		char* basename = nullptr;
		const DWORD length = GetFullPathNameA(path.c_str(), capacity, result.data(), &basename);
		if (!length || length >= capacity || !basename || !*basename)
			return {};
		filenameOffset = static_cast<size_t>(basename - result.data());
		result.resize(length);
		return result;
	}

	// 只能在 downloadLock 内调用。先关闭并提交文件，再发布传输结果。
	void FinishDownload(const char* failure)
	{
		FileDownload& download = *activeDownload;
		if (!failure && !FlushFileBuffers(download.file))
			failure = "无法将文件写入磁盘";
		CloseHandle(download.file);
		if (!failure && !MoveFileExA(download.temporary.c_str(), download.destination.c_str(),
			MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
			failure = "无法替换目标文件";

		if (failure)
		{
			DeleteFileA(download.temporary.c_str());
			LogLine("下载失败 (%s): %s", failure, download.destination.c_str());
		}
		else
		{
			LogLine("下载完成: %s (%llu 字节)", download.destination.c_str(), download.bytes);
		}
		download.status.store(failure ? DownloadStatus::Failed : DownloadStatus::Complete);
		activeDownload.reset();
		downloadActive.store(false);
	}

	struct UploadJob
	{
		std::string local;
		FileRequest request;
		ULONGLONG connection;
	};

	struct UploadActivity
	{
		UploadActivity() { ++activeUploads; }
		~UploadActivity() { --activeUploads; }
	};

	DWORD WINAPI UploadThread(LPVOID parameter)
	{
		const std::unique_ptr<UploadJob> job(static_cast<UploadJob*>(parameter));
		FILE* file = nullptr;
		if (fopen_s(&file, job->local.c_str(), "rb") != 0 || !file)
		{
			LogLine("上传失败，无法打开本地文件: %s", job->local.c_str());
			return 0;
		}
		const std::unique_ptr<FILE, decltype(&fclose)> input(file, fclose);
		const auto length = _fseeki64(input.get(), 0, SEEK_END) == 0 ? _ftelli64(input.get()) : -1;
		if (length < 0 || _fseeki64(input.get(), 0, SEEK_SET) != 0)
		{
			LogLine("上传失败，无法读取文件大小: %s", job->local.c_str());
			return 0;
		}

		FileRequest request = job->request;
		request.file_size = static_cast<unsigned long long>(length);
		std::vector<char> packet(sizeof(FileChunk) + RC_FILE_CHUNK);
		const UploadActivity activity;
		if (!SendCmdPacket(CMD_FILE_UPLOAD_BEGIN, reinterpret_cast<const char*>(&request), sizeof(request), job->connection))
		{
			LogLine("上传失败，无法发送请求: %s", request.path);
			return 0;
		}
		LogLine("开始上传 %s -> %s (%llu 字节)", job->local.c_str(), request.path, request.file_size);

		unsigned long long offset = 0;
		while (offset < request.file_size)
		{
			const auto remaining = request.file_size - offset;
			const auto limit = remaining < RC_FILE_CHUNK ? static_cast<size_t>(remaining) : RC_FILE_CHUNK;
			const size_t count = fread(packet.data() + sizeof(FileChunk), 1, limit, input.get());
			if (count == 0 || ferror(input.get()))
				break;
			const FileChunk chunk = { request.file_id, offset, static_cast<unsigned int>(count),
				static_cast<unsigned int>(offset == 0 ? RC_FF_BEGIN : RC_FF_DATA) };
			memcpy(packet.data(), &chunk, sizeof(chunk));
			if (!SendCmdPacket(CMD_FILE_DATA, packet.data(), static_cast<int>(sizeof(chunk) + count), job->connection))
				break;
			offset += count;
		}

		const bool allSent = offset == request.file_size;
		const FileChunk end = { request.file_id, offset, 0, static_cast<unsigned int>(allSent ? RC_FF_END : RC_FF_ERROR) };
		const bool endSent = SendCmdPacket(CMD_FILE_END, reinterpret_cast<const char*>(&end), sizeof(end), job->connection);
		if (allSent && endSent)
			LogLine("上传数据已发送，等待被控端确认: %s (%llu 字节)", request.path, offset);
		else
			LogLine("上传中断: %s (%llu/%llu 字节)", request.path, offset, request.file_size);
		return 0;
	}

	void HandleDownloadPacket(Packet* packet)
	{
		const int payloadSize = packet->header.body_len - static_cast<int>(sizeof(FileChunk));
		if (payloadSize < 0)
			return;
		FileChunk chunk;
		memcpy(&chunk, packet->body, sizeof(chunk));

		const std::lock_guard lock(downloadLock);
		if (!activeDownload || chunk.file_id != activeDownload->id)
			return;
		FileDownload& download = *activeDownload;
		if (packet->header.cmd == CMD_FILE_END)
		{
			if (chunk.flags & RC_FF_ERROR)
				FinishDownload("被控端返回错误");
			else if ((chunk.flags & RC_FF_END) && chunk.offset == download.bytes && chunk.data_len == 0 && payloadSize == 0)
				FinishDownload(nullptr);
			else
				FinishDownload("结束包的字节数不匹配");
			return;
		}

		if (chunk.offset != download.bytes || chunk.data_len != static_cast<unsigned int>(payloadSize) ||
			payloadSize <= 0 || payloadSize > RC_FILE_CHUNK)
		{
			FinishDownload("数据块长度或偏移无效");
			return;
		}
		DWORD written = 0;
		if (!WriteFile(download.file, packet->body + sizeof(FileChunk), static_cast<DWORD>(payloadSize), &written, nullptr) ||
			written != static_cast<DWORD>(payloadSize))
		{
			FinishDownload("本地写入失败");
			return;
		}
		download.bytes += written;
	}
}

FileDownloadPtr StartFileDownload(const std::string& remote, const std::string& local, unsigned long long expectedConnection)
{
	ULONGLONG connection;
	if (ClientSocket(&connection) == INVALID_SOCKET || (expectedConnection && expectedConnection != connection))
	{
		LogLine("下载失败: 连接已断开或变更");
		return {};
	}
	FileRequest request{};
	if (remote.size() >= sizeof(request.path))
	{
		LogLine("下载失败: 远端文件路径过长");
		return {};
	}
	const auto download = std::make_shared<FileDownload>();
	size_t filenameOffset;
	download->destination = AbsoluteFilePath(local, filenameOffset);
	if (download->destination.empty())
	{
		LogLine("下载失败: 无效的本地路径 %s", local.c_str());
		return {};
	}
	request.file_id = ++nextFileId;
	download->id = request.file_id;
	strcpy_s(request.path, remote.c_str());

	char tempName[80];
	sprintf_s(tempName, ".rc-download-%lu-%u.tmp", GetCurrentProcessId(), download->id);
	download->temporary = download->destination.substr(0, filenameOffset) + tempName;
	if (_stricmp(download->temporary.c_str(), download->destination.c_str()) == 0)
		download->temporary += ".part";
	{
		const std::lock_guard lock(downloadLock);
		if (activeDownload)
		{
			LogLine("已有文件在下载，完成后请重试");
			return {};
		}
		download->file = CreateFileA(download->temporary.c_str(), GENERIC_WRITE, 0, nullptr,
			CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (download->file == INVALID_HANDLE_VALUE)
		{
			LogLine("无法创建下载临时文件: %s (错误 %lu)", download->temporary.c_str(), GetLastError());
			return {};
		}
		activeDownload = download;
		downloadActive.store(true);
	}

	if (!SendCmdPacket(CMD_FILE_DOWNLOAD, reinterpret_cast<const char*>(&request), sizeof(request), connection))
	{
		const std::lock_guard lock(downloadLock);
		if (activeDownload == download)
			FinishDownload("无法发送下载请求");
		return {};
	}
	LogLine("开始下载 %s -> %s", remote.c_str(), download->destination.c_str());
	return download;
}

DownloadStatus GetDownloadStatus(const FileDownloadPtr& download)
{
	return download ? download->status.load() : DownloadStatus::Failed;
}

void CancelFileDownload(const FileDownloadPtr& download)
{
	const std::lock_guard lock(downloadLock);
	if (activeDownload && (!download || download == activeDownload))
		FinishDownload("传输已取消或连接已断开");
}

bool FileDownloadActive()
{
	return downloadActive.load();
}

bool StartFileUpload(const std::string& local, const std::string& remote, unsigned long long expectedConnection)
{
	ULONGLONG connection;
	if (ClientSocket(&connection) == INVALID_SOCKET || (expectedConnection && expectedConnection != connection))
	{
		LogLine("上传失败: 连接已断开或变更");
		return false;
	}
	FileRequest request{};
	if (remote.size() >= sizeof(request.path))
	{
		LogLine("上传失败: 远端文件路径过长");
		return false;
	}
	request.file_id = ++nextFileId;
	strcpy_s(request.path, remote.c_str());

	auto* job = new UploadJob{ local, request, connection };
	HANDLE thread = CreateThread(nullptr, 0, UploadThread, job, 0, nullptr);
	if (!thread)
	{
		delete job;
		LogLine("创建上传线程失败");
		return false;
	}
	CloseHandle(thread);
	return true;
}

bool FileTransferActive()
{
	return FileDownloadActive() || activeUploads.load() != 0;
}

bool FileTransferOnPacket(Packet* packet)
{
	switch (packet->header.cmd)
	{
	case CMD_FILE_DATA:
	case CMD_FILE_END:
		HandleDownloadPacket(packet);
		return true;
	case CMD_FILE_PROGRESS:
		LogLine("被控端: %s", std::string(packet->body, static_cast<size_t>(packet->header.body_len)).c_str());
		return true;
	default:
		return false;
	}
}
