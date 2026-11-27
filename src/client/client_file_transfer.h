#pragma once

#include <memory>
#include <string>

struct Packet;
struct FileDownload;
using FileDownloadPtr = std::shared_ptr<FileDownload>;

enum class DownloadStatus { Pending, Complete, Failed };

FileDownloadPtr StartFileDownload(const std::string& remote, const std::string& local, unsigned long long expectedConnection = 0);
DownloadStatus GetDownloadStatus(const FileDownloadPtr& download);
void CancelFileDownload(const FileDownloadPtr& download = {});
bool FileDownloadActive();

bool StartFileUpload(const std::string& local, const std::string& remote, unsigned long long expectedConnection = 0);
bool FileTransferActive();
bool FileTransferOnPacket(Packet* packet);
