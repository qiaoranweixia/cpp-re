#include "agent_clip.h"
#include "agent_clip_files.h"
#include "agent_session.h"
#include <chrono>
#include <climits>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace
{
constexpr int AllFormats = RC_CF_TEXT | RC_CF_UNICODE | RC_CF_PNG | RC_CF_FILES | RC_CF_RTF | RC_CF_HTML;
constexpr size_t MemoryLimit = RC_MAX_BODY - sizeof(ClipMsg);
constexpr ULONGLONG IdleTransferMs = 30000;
constexpr UINT FormatChanged = WM_CLIPBOARDUPDATE;

struct ClipLock
{
	explicit ClipLock(bool wait = true)
	{
		if (wait)
		{
			EnterCriticalSection(&Clip().lock);
			held = true;
		}
		else
			held = TryEnterCriticalSection(&Clip().lock) != FALSE;
	}
	~ClipLock() { if (held) LeaveCriticalSection(&Clip().lock); }
	ClipLock(const ClipLock&) = delete;
	ClipLock& operator=(const ClipLock&) = delete;
	bool held = false;
};

struct DelayedFiles
{
	std::mutex mutex;
	std::condition_variable changed;
	bool done = false;
	std::vector<std::wstring> paths;
};

struct IncomingOffer
{
	int id = 0;
	int format = 0;
	DWORD localSequence = 0;
	DWORD textSequence = 0;
	ULONGLONG activity = 0;
	std::shared_ptr<DelayedFiles> delayed;
	int bufferFormat = 0;
	std::string buffer;
};

struct ClipboardChannel
{
	bool ready = false;
	bool autoSync = true;
	bool peerStreaming = false;
	bool offerIds = false;
	bool peerLocked = false;
	ULONGLONG outboundActivity = 0;
	int nextOfferId = 0x40000000;
	int localOfferId = 0;
	ClipboardSnapshot local;
	IncomingOffer incoming;
	ClipboardFileReceive files;
	std::shared_ptr<ClipboardSendJob> outbound;
	ClipboardPeer peer;
};

ClipCtx context;
ClipboardChannel channel;
std::atomic<HWND> clipboardWindow{ nullptr };
std::mutex delayedLock;
std::shared_ptr<DelayedFiles> publishedDelay;

ClipMsg Message(int operation, int format, int offerId = 0)
{
	ClipMsg message{};
	message.msg = operation;
	message.fmt = format;
	message.flags = offerId;
	return message;
}

void SendAbort(int format, int offerId, unsigned int index, const char* reason)
{
	ClipMsg message = Message(RC_CM_ABORT, format, offerId);
	message.seq = index;
	message.last = 1;
	SendClipboardMessage(channel.peer, message, reason, strlen(reason));
}

void SendMemory(int format, int offerId, const std::string& data)
{
	ClipMsg message = Message(RC_CM_DATA, format, offerId);
	message.size = data.size();
	message.last = 1;
	SendClipboardMessage(channel.peer, message, data.data(), data.size());
}

void FinishDelayed(const std::shared_ptr<DelayedFiles>& job,
	const std::vector<std::wstring>& paths = {})
{
	if (!job)
		return;
	{
		const std::lock_guard<std::mutex> lock(job->mutex);
		job->paths = paths;
		job->done = true;
	}
	job->changed.notify_all();
}

void ResetIncoming()
{
	FinishDelayed(channel.incoming.delayed);
	channel.incoming = {};
	channel.files.Reset();
}

void AbortIncoming(const char* reason)
{
	const int format = channel.incoming.format;
	const int id = channel.incoming.id;
	const auto index = channel.files.Index();
	const bool receivingFiles = channel.files.Active();
	ResetIncoming();
	if (format)
		SendAbort(format, id, index, reason);
	if (receivingFiles)
		SendClipboardMessage(channel.peer, Message(RC_CM_UNLOCK, RC_CF_FILES, id));
}

void ResetChannel()
{
	if (channel.outbound)
		channel.outbound->cancelled = true;
	channel.outbound.reset();
	ResetIncoming();
	channel.local = {};
	channel.localOfferId = 0;
	channel.peerLocked = false;
	channel.outboundActivity = 0;
	channel.ready = false;
	channel.peer = {};
}

void RequestCurrentFile()
{
	ClipMsg request = Message(RC_CM_REQUEST, RC_CF_FILES, channel.incoming.id);
	request.seq = channel.files.Index();
	request.count = channel.files.Count();
	if (!SendClipboardMessage(channel.peer, request))
		ResetIncoming();
}

void StartIncoming(const ClipMsg& offer, const char* data, size_t size)
{
	if (!channel.autoSync)
		return;
	if (channel.offerIds && offer.flags <= 0)
		return;
	if (channel.files.Active())
		AbortIncoming("clipboard offer replaced");
	else
		ResetIncoming();

	channel.incoming.id = channel.offerIds ? offer.flags : 0;
	channel.incoming.format = offer.fmt;
	channel.incoming.localSequence = GetClipboardSequenceNumber();
	channel.incoming.activity = GetTickCount64();
	if (offer.fmt & RC_CF_FILES)
	{
		if (offer.count <= 0 || size % sizeof(ClipFileDesc) != 0 ||
			static_cast<size_t>(offer.count) != size / sizeof(ClipFileDesc))
		{
			AbortIncoming("invalid clipboard file list");
			return;
		}
		std::vector<ClipFileDesc> files(offer.count);
		memcpy(files.data(), data, size);
		if (!channel.files.Begin(std::move(files)))
		{
			AbortIncoming("clipboard file list cannot be received");
			return;
		}
		if (channel.peerStreaming)
		{
			auto job = std::make_shared<DelayedFiles>();
			{
				const std::lock_guard<std::mutex> lock(delayedLock);
				publishedDelay = job;
			}
			const DWORD sequence = AdvertiseClipboardFiles(clipboardWindow.load());
			if (sequence)
			{
				channel.incoming.delayed = job;
				channel.incoming.localSequence = sequence;
				Clip().lastSeq = sequence;
			}
			else
				FinishDelayed(job);
		}
		SendClipboardMessage(channel.peer, Message(RC_CM_LOCK, RC_CF_FILES, channel.incoming.id));
		RequestCurrentFile();
		return;
	}

	const int format = offer.fmt & RC_CF_PNG ? RC_CF_PNG :
		offer.fmt & RC_CF_UNICODE ? RC_CF_UNICODE : offer.fmt & RC_CF_TEXT;
	if (!format || !SendClipboardMessage(channel.peer, Message(RC_CM_REQUEST, format, channel.incoming.id)))
		ResetIncoming();
}

void SendRequestedContent(const ClipMsg& request)
{
	if ((channel.offerIds && request.flags != channel.localOfferId) || !channel.local.format)
	{
		SendAbort(request.fmt, request.flags, request.seq, "clipboard offer is no longer available");
		return;
	}
	if (request.fmt & RC_CF_FILES)
	{
		const auto& files = channel.local.files;
		if (request.seq >= files.size())
		{
			SendAbort(RC_CF_FILES, request.flags, request.seq, "clipboard file index is unavailable");
			return;
		}
		if (channel.outbound && !channel.outbound->finished)
		{
			SendAbort(RC_CF_FILES, request.flags, request.seq, "another clipboard file is being sent");
			return;
		}
		auto job = std::make_shared<ClipboardSendJob>();
		job->peer = channel.peer;
		job->file = files[request.seq];
		job->index = request.seq;
		job->offset = request.offset;
		job->count = static_cast<int>(files.size());
		job->offerId = channel.localOfferId;
		if (!StartClipboardFileSend(job))
		{
			SendAbort(RC_CF_FILES, request.flags, request.seq, "clipboard file sender could not start");
			return;
		}
		channel.outbound = job;
		channel.outboundActivity = GetTickCount64();
		return;
	}

	const int localFormat = channel.local.format;
	const int id = channel.localOfferId;
	if ((request.fmt & RC_CF_PNG) && localFormat == RC_CF_PNG)
		SendMemory(RC_CF_PNG, id, channel.local.data);
	else if ((request.fmt & (RC_CF_UNICODE | RC_CF_TEXT)) && (localFormat & (RC_CF_UNICODE | RC_CF_TEXT)))
	{
		SendMemory(localFormat & (RC_CF_UNICODE | RC_CF_TEXT), id, channel.local.data);
		if (!channel.local.html.empty())
			SendMemory(RC_CF_HTML, id, channel.local.html);
		if (!channel.local.rtf.empty())
			SendMemory(RC_CF_RTF, id, channel.local.rtf);
	}
	else if (request.fmt == RC_CF_HTML && !channel.local.html.empty())
		SendMemory(RC_CF_HTML, id, channel.local.html);
	else if (request.fmt == RC_CF_RTF && !channel.local.rtf.empty())
		SendMemory(RC_CF_RTF, id, channel.local.rtf);
	else
		SendAbort(request.fmt, request.flags, request.seq, "requested clipboard format is unavailable");
}

void ReceiveFileData(const ClipMsg& message, const char* data, size_t size)
{
	if (!channel.files.Active())
		return;
	using Result = ClipboardFileReceive::Result;
	const auto outcome = channel.files.Receive(message, data, size);
	if (outcome == Result::Failed)
	{
		AbortIncoming("clipboard file data is incomplete or invalid");
		return;
	}
	if (outcome == Result::Next)
	{
		RequestCurrentFile();
		return;
	}
	if (outcome != Result::Complete)
		return;

	const bool unchanged = channel.incoming.delayed ?
		GetClipboardOwner() == clipboardWindow.load() :
		GetClipboardSequenceNumber() == channel.incoming.localSequence;
	if (!unchanged)
	{
		AbortIncoming("local clipboard changed during transfer");
		return;
	}
	const auto& paths = channel.files.Paths();
	const int count = channel.files.Count();
	if (channel.incoming.delayed)
	{
		FinishDelayed(channel.incoming.delayed, paths);
		channel.incoming.delayed.reset();
	}
	else
	{
		const DWORD sequence = WriteClipboardFiles(clipboardWindow.load(), paths);
		if (!sequence)
		{
			AbortIncoming("cannot publish clipboard files");
			return;
		}
		Clip().lastSeq = sequence;
	}
	channel.files.KeepPublished();
	const int offerId = channel.incoming.id;
	ResetIncoming();
	SendClipboardMessage(channel.peer, Message(RC_CM_UNLOCK, RC_CF_FILES, offerId));
	Log("clip: %d files ready", count);
}

void ReceiveMemoryData(const ClipMsg& message, const char* data, size_t size)
{
	auto& incoming = channel.incoming;
	const bool text = message.fmt == RC_CF_TEXT || message.fmt == RC_CF_UNICODE;
	const bool rich = message.fmt == RC_CF_HTML || message.fmt == RC_CF_RTF;
	if (!text && !rich && message.fmt != RC_CF_PNG)
		return;
	if ((text && !(incoming.format & (RC_CF_TEXT | RC_CF_UNICODE))) ||
		(!text && !(incoming.format & message.fmt)))
		return;
	if (message.offset == 0 && incoming.bufferFormat == 0)
	{
		incoming.buffer.clear();
		incoming.bufferFormat = message.fmt;
	}
	const auto offset = incoming.buffer.size();
	if (incoming.bufferFormat != message.fmt || message.offset != offset ||
		size > MemoryLimit - offset || message.size > MemoryLimit ||
		(message.last != 0 && message.last != 1) ||
		(!message.last && !size) ||
		(message.size != size && (message.size < offset + size ||
			(message.last && message.size != offset + size))))
	{
		AbortIncoming("clipboard data length or offset is invalid");
		return;
	}
	incoming.buffer.append(data, size);
	if (!message.last)
		return;

	DWORD sequence = 0;
	const HWND owner = clipboardWindow.load();
	if (rich)
	{
		sequence = AppendClipboardFormat(owner, incoming.textSequence, message.fmt, incoming.buffer);
		if (sequence)
			incoming.textSequence = sequence;
	}
	else if (GetClipboardSequenceNumber() == incoming.localSequence)
	{
		sequence = text ? WriteClipboardText(owner, incoming.buffer) :
			WriteClipboardPng(owner, incoming.buffer);
		if (text)
			incoming.textSequence = sequence;
	}
	if (sequence)
		Clip().lastSeq = sequence;
	incoming.buffer.clear();
	incoming.bufferFormat = 0;
}

void ReceiveData(const ClipMsg& message, const char* data, size_t size)
{
	if (!channel.incoming.format || (channel.offerIds && channel.incoming.id != message.flags))
		return;
	channel.incoming.activity = GetTickCount64();
	if (message.fmt == RC_CF_FILES)
		ReceiveFileData(message, data, size);
	else if (!(channel.incoming.format & RC_CF_FILES))
		ReceiveMemoryData(message, data, size);
}

bool OutboundBusy(ULONGLONG now)
{
	if (channel.peerLocked && now - channel.outboundActivity < IdleTransferMs)
		return true;
	const auto& job = channel.outbound;
	return job && (!job->finished ||
		(job->index + 1 < static_cast<unsigned int>(job->count) &&
			now - channel.outboundActivity < IdleTransferMs));
}

void PollClipboard()
{
	ClipboardPeer peer;
	ClipMsg offer{};
	std::vector<ClipFileDesc> files;
	{
		const ClipLock lock(false);
		if (!lock.held || !channel.ready || !channel.autoSync)
			return;
		const auto now = GetTickCount64();
		if (channel.incoming.activity && now - channel.incoming.activity >= IdleTransferMs)
		{
			if (channel.files.Active())
				AbortIncoming("clipboard transfer timed out");
			else
				ResetIncoming();
		}
		if (channel.files.Active() || OutboundBusy(now))
			return;
		const DWORD sequence = GetClipboardSequenceNumber();
		if (!sequence || sequence == Clip().lastSeq.load())
			return;
		const HWND owner = clipboardWindow.load();
		if (owner && GetClipboardOwner() == owner)
		{
			Clip().lastSeq = sequence;
			return;
		}
		ClipboardSnapshot snapshot;
		if (!ReadClipboardSnapshot(snapshot))
			return;
		Clip().lastSeq = snapshot.sequence;
		channel.local = std::move(snapshot);
		if (!channel.local.format)
		{
			channel.localOfferId = 0;
			return;
		}
		if (channel.nextOfferId == INT_MAX)
			channel.nextOfferId = 0x40000000;
		channel.localOfferId = channel.offerIds ? channel.nextOfferId++ : 0;
		offer = Message(RC_CM_OFFER, channel.local.format, channel.localOfferId);
		offer.count = static_cast<int>(channel.local.files.size());
		offer.size = channel.local.data.size();
		for (const auto& file : channel.local.files)
		{
			if (ULLONG_MAX - offer.size < file.size)
			{
				offer.size = ULLONG_MAX;
				break;
			}
			offer.size += file.size;
		}
		peer = channel.peer;
		files = channel.local.files;
	}
	SendClipboardMessage(peer, offer, files.data(), files.size() * sizeof(ClipFileDesc));
}

void RenderDelayed(bool wait)
{
	std::shared_ptr<DelayedFiles> job;
	{
		const std::lock_guard<std::mutex> lock(delayedLock);
		job = publishedDelay;
	}
	if (!job)
		return;
	std::unique_lock<std::mutex> lock(job->mutex);
	if (wait)
		job->changed.wait_for(lock, std::chrono::seconds(10), [&job] { return job->done; });
	if (job->done && !job->paths.empty() && RenderClipboardFiles(job->paths))
		Clip().lastSeq = GetClipboardSequenceNumber();
}

LRESULT CALLBACK ClipboardWindowProc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
	if (message == FormatChanged)
		return 0;
	if (message == WM_RENDERFORMAT && wp == CF_HDROP)
	{
		RenderDelayed(true);
		return 0;
	}
	if (message == WM_RENDERALLFORMATS)
	{
		if (OpenClipboard(window))
		{
			if (GetClipboardOwner() == window)
				RenderDelayed(false);
			CloseClipboard();
		}
		return 0;
	}
	return DefWindowProcW(window, message, wp, lp);
}

void SendLegacyResponse(int operation, const std::string& text)
{
	const ClipReq response{ operation };
	std::string body(reinterpret_cast<const char*>(&response), sizeof(response));
	body += text;
	SendText(Sess().clientSock, CMD_CLIPBOARD_RES, body);
}
}

ClipCtx& Clip()
{
	return context;
}

bool SendClipboardMessage(const ClipboardPeer& peer, const ClipMsg& message, const void* payload, size_t size)
{
	if (size > MemoryLimit || peer.socket == INVALID_SOCKET)
		return false;
	std::string body(reinterpret_cast<const char*>(&message), sizeof(message));
	if (size)
		body.append(static_cast<const char*>(payload), size);
	return SendSessionCmd(peer.socket, CMD_CLIP_CHANNEL, body.data(),
		static_cast<int>(body.size()), peer.sessionId);
}

void ClipInReset()
{
	const ClipLock lock;
	ResetChannel();
}

void HandleClipChannel(Packet* packet)
{
	if (packet->header.body_len < static_cast<int>(sizeof(ClipMsg)))
		return;
	ClipMsg message;
	memcpy(&message, packet->body, sizeof(message));
	const char* data = packet->body + sizeof(message);
	const size_t size = static_cast<size_t>(packet->header.body_len) - sizeof(message);

	const ClipLock lock;
	if (message.msg == RC_CM_HELLO)
	{
		ResetChannel();
		channel.ready = true;
		channel.autoSync = (message.flags & 1) != 0;
		channel.peerStreaming = (message.flags & RC_CLIP_CAP_FILE_STREAM) != 0;
		channel.offerIds = (message.flags & RC_CLIP_CAP_OFFER_ID) != 0;
		channel.peer = { Sess().clientSock, Sess().sessionId.load() };
		if (GetClipboardOwner() != clipboardWindow.load())
			Clip().lastSeq = 0; // Advertise a locally owned clipboard for the new session.
		SendClipboardMessage(channel.peer, Message(RC_CM_HELLO, AllFormats,
			RC_CLIP_CAP_FILE_STREAM | RC_CLIP_CAP_OFFER_ID));
		return;
	}
	if (!channel.ready)
		return;

	switch (message.msg)
	{
	case RC_CM_OFFER:
		StartIncoming(message, data, size);
		break;
	case RC_CM_REQUEST:
		SendRequestedContent(message);
		break;
	case RC_CM_DATA:
		ReceiveData(message, data, size);
		break;
	case RC_CM_LOCK:
		if (!channel.offerIds || message.flags == channel.localOfferId)
		{
			channel.peerLocked = true;
			channel.outboundActivity = GetTickCount64();
		}
		break;
	case RC_CM_UNLOCK:
		if (!channel.offerIds || message.flags == channel.localOfferId)
		{
			channel.peerLocked = false;
			channel.outboundActivity = 0;
		}
		break;
	case RC_CM_ABORT:
		if (channel.incoming.format && (!channel.offerIds || message.flags == channel.incoming.id))
		{
			const bool receivingFiles = channel.files.Active();
			const int id = channel.incoming.id;
			ResetIncoming();
			if (receivingFiles)
				SendClipboardMessage(channel.peer, Message(RC_CM_UNLOCK, RC_CF_FILES, id));
		}
		if (channel.outbound && (!channel.offerIds || message.flags == channel.outbound->offerId))
			channel.outbound->cancelled = true;
		break;
	case RC_CM_PASTE:
	{
		INPUT input[4]{};
		for (auto& key : input)
			key.type = INPUT_KEYBOARD;
		input[0].ki.wVk = input[3].ki.wVk = VK_CONTROL;
		input[1].ki.wVk = input[2].ki.wVk = 'V';
		input[2].ki.dwFlags = input[3].ki.dwFlags = KEYEVENTF_KEYUP;
		SendInput(_countof(input), input, sizeof(INPUT));
		break;
	}
	}
}

DWORD WINAPI ClipWatchThread(LPVOID)
{
	const HINSTANCE instance = GetModuleHandleW(nullptr);
	WNDCLASSEXW type{};
	type.cbSize = sizeof(type);
	type.lpfnWndProc = ClipboardWindowProc;
	type.hInstance = instance;
	type.lpszClassName = L"RCClipWatch";
	RegisterClassExW(&type);
	const HWND window = CreateWindowExW(0, type.lpszClassName, L"", 0, 0, 0, 0, 0,
		HWND_MESSAGE, nullptr, instance, nullptr);
	clipboardWindow = window;
	if (window)
		AddClipboardFormatListener(window);
	while (Sess().running)
	{
		MSG message;
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		{
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		PollClipboard();
		MsgWaitForMultipleObjectsEx(0, nullptr, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
	}
	if (window)
	{
		RemoveClipboardFormatListener(window);
		clipboardWindow = nullptr;
		DestroyWindow(window);
	}
	return 0;
}

void HandleClipboard(Packet* packet)
{
	ClipReq request{ RC_CLIP_GET };
	const bool hasHeader = packet->header.body_len >= static_cast<int>(sizeof(request));
	if (hasHeader)
		memcpy(&request, packet->body, sizeof(request));

	const ClipLock lock;
	if (request.op == RC_CLIP_SET || request.op == RC_CLIP_CLEAR)
	{
		if (channel.files.Active())
			AbortIncoming("explicit clipboard command replaced transfer");
		else
			ResetIncoming();
	}
	if (request.op == RC_CLIP_SET)
	{
		const size_t size = static_cast<size_t>(packet->header.body_len) - sizeof(request);
		const std::string text(packet->body + sizeof(request), size);
		const DWORD sequence = WriteClipboardText(clipboardWindow.load(), text);
		if (sequence)
			Clip().lastSeq = sequence;
		SendLegacyResponse(RC_CLIP_SET, sequence ? "ok:已写入被控端剪贴板" : "err:无法写入剪贴板");
	}
	else if (request.op == RC_CLIP_CLEAR)
	{
		const DWORD sequence = ClearClipboard(clipboardWindow.load());
		if (sequence)
			Clip().lastSeq = sequence;
		SendLegacyResponse(RC_CLIP_CLEAR, sequence ? "ok:剪贴板已清空" : "err:无法清空剪贴板");
	}
	else
	{
		std::string text;
		const bool read = ReadClipboardText(text);
		SendLegacyResponse(RC_CLIP_GET, read ? text : "err:剪贴板为空或无法读取");
	}
}
