#pragma once

#include "agent_clip_win.h"
#include <atomic>
#include <memory>

struct ClipboardPeer
{
	SOCKET socket = INVALID_SOCKET;
	unsigned long long sessionId = 0;
};

bool SendClipboardMessage(const ClipboardPeer& peer, const ClipMsg& message,
	const void* payload = nullptr, size_t size = 0);

struct ClipboardSendJob
{
	ClipboardPeer peer;
	ClipFileDesc file{};
	unsigned int index = 0;
	unsigned long long offset = 0;
	int count = 0;
	int offerId = 0;
	std::atomic<bool> cancelled{ false };
	std::atomic<bool> finished{ false };
};

bool StartClipboardFileSend(const std::shared_ptr<ClipboardSendJob>& job);

class ClipboardFileReceive
{
public:
	enum class Result { Continue, Next, Complete, Failed };

	~ClipboardFileReceive() { Reset(); }
	bool Begin(std::vector<ClipFileDesc> files);
	Result Receive(const ClipMsg& message, const char* data, size_t size);
	void Reset();
	void KeepPublished();
	bool Active() const { return !directory_.empty(); }
	unsigned int Index() const { return index_; }
	int Count() const { return static_cast<int>(files_.size()); }
	const std::vector<std::wstring>& Paths() const { return paths_; }

private:
	bool OpenCurrentFile();
	std::wstring directory_;
	std::vector<ClipFileDesc> files_;
	std::vector<std::wstring> paths_;
	FILE* stream_ = nullptr;
	unsigned int index_ = 0;
	unsigned long long offset_ = 0;
};
