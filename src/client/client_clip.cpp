// Clipboard channel negotiation, request state and desktop integration.
#include "client_shared.h"
#include "client_clipboard_detail.h"
#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace
{
using namespace ClientClipboard;
constexpr int AutoSync = 1;
constexpr int Capabilities = RC_CLIP_CAP_FILE_STREAM | RC_CLIP_CAP_OFFER_ID;

struct Offer
{
	ULONGLONG connection;
	DWORD clipboardSequence;
	int id;
	int formats;
	bool fullStream;
	Memory memory;
	std::vector<OfferedFile> files;
	int applied = 0;
};

struct Download
{
	explicit Download(std::shared_ptr<Offer> value) : offer(std::move(value)), receiver(offer->files) {}
	std::shared_ptr<Offer> offer;
	FileReceiver receiver;
	bool done = false;
	bool success = false;
	size_t progress = 0;
};

struct Outbound
{
	ULONGLONG connection;
	ClipMsg request;
	std::shared_ptr<const Snapshot> snapshot;
	std::atomic<bool> cancelled{false};
};

struct ClipboardState
{
	std::mutex lock;
	std::condition_variable progress;
	bool enabled = true;
	bool ready = false;
	ULONGLONG connection = 0;
	int peerFlags = 0;
	DWORD lastSequence = 0;
	int offerId = 0;
	int localId = 0;
	std::shared_ptr<const Snapshot> local;
	std::shared_ptr<Offer> remote;
	std::shared_ptr<Offer> provider;
	bool clearProvider = false;
	std::shared_ptr<Download> download;
	std::shared_ptr<Outbound> sending;
	std::deque<std::shared_ptr<Outbound>> sendQueue;
	bool worker = false;
	std::atomic<bool> sendingFile{false};
	std::atomic<bool> receivingFile{false};
};

// Process lifetime: detached network workers may still be unwinding during window shutdown.
ClipboardState& State()
{
	static auto* state = new ClipboardState;
	return *state;
}

void ScheduleClipboardUpdate()
{
	if (g_hwnd) PostMessageA(g_hwnd, WM_APP_CLIP_APPLY, 0, 0);
}

bool Send(ULONGLONG connection, const ClipMsg& message, std::string_view bytes = {})
{
	if (!connection || bytes.size() > RC_MAX_BODY - sizeof(message)) return false;
	std::string packet(reinterpret_cast<const char*>(&message), sizeof(message));
	if (!bytes.empty()) packet.append(bytes.data(), bytes.size());
	return SendCmdPacket(CMD_CLIP_CHANNEL, packet.data(), static_cast<int>(packet.size()), connection);
}

ClipMsg Message(int type, int format, int id = 0, unsigned int index = 0,
	unsigned long long offset = 0, unsigned long long size = 0, bool last = false)
{
	return {type, format, index, offset, size, last ? 1 : 0, 0, id};
}

void SendHello(ULONGLONG connection, bool enabled)
{
	Send(connection, Message(RC_CM_HELLO, Formats, Capabilities | (enabled ? AutoSync : 0)));
}

void FinishDownloadLocked(ClipboardState& state, bool success)
{
	if (state.download)
	{
		state.download->done = true;
		state.download->success = success;
		state.download.reset();
		state.receivingFile.store(false);
		state.progress.notify_all();
	}
}

void ResetOffersLocked(ClipboardState& state)
{
	FinishDownloadLocked(state, false);
	state.clearProvider = state.clearProvider || static_cast<bool>(state.provider);
	state.provider.reset();
	state.remote.reset();
	state.local.reset();
	state.localId = 0;
	state.sendQueue.clear();
	if (state.sending) state.sending->cancelled.store(true);
}

int Primary(int formats)
{
	return (formats & RC_CF_PNG) ? RC_CF_PNG : (formats & TextFormats) ? RC_CF_UNICODE : 0;
}

bool SendMemory(const Outbound& outgoing)
{
	const auto& memory = outgoing.snapshot->memory;
	const int requested = Primary(outgoing.request.fmt);
	if (!requested || requested != Primary(memory.formats)) return false;
	const auto sendFormat = [&](int format, const std::string& bytes) {
		return !outgoing.cancelled.load() && Send(outgoing.connection,
			Message(RC_CM_DATA, format, outgoing.request.flags, 0, 0, bytes.size(), true), bytes);
	};
	if (requested == RC_CF_PNG) return sendFormat(RC_CF_PNG, memory.png);
	if (!sendFormat(RC_CF_UNICODE, memory.text)) return false;
	if ((memory.formats & RC_CF_HTML) && !sendFormat(RC_CF_HTML, memory.html)) return false;
	return !(memory.formats & RC_CF_RTF) || sendFormat(RC_CF_RTF, memory.rtf);
}

void RunOutgoing()
{
	auto& state = State();
	for (;;)
	{
		std::shared_ptr<Outbound> outgoing;
		{
			const std::lock_guard lock(state.lock);
			if (state.sendQueue.empty())
			{
				state.sending.reset();
				state.worker = false;
				return;
			}
			outgoing = std::move(state.sendQueue.front());
			state.sendQueue.pop_front();
			state.sending = outgoing;
		}

		const auto& request = outgoing->request;
		bool success = false;
		if (request.fmt == RC_CF_FILES)
		{
			const auto& files = outgoing->snapshot->files;
			if (request.seq < files.size() && !outgoing->cancelled.load())
			{
				const auto& file = files[request.seq];
				state.sendingFile.store(true);
				success = StreamFile(file, request.offset,
					[&](unsigned long long offset, std::string_view bytes, bool last) {
						return !outgoing->cancelled.load() && Send(outgoing->connection,
							Message(RC_CM_DATA, RC_CF_FILES, request.flags, request.seq,
								offset, file.descriptor.size, last), bytes);
					});
				state.sendingFile.store(false);
			}
		}
		else
			success = SendMemory(*outgoing);

		if (!success && !outgoing->cancelled.load())
			Send(outgoing->connection, Message(RC_CM_ABORT, request.fmt, request.flags, request.seq),
				"Clipboard content is unavailable");
	}
}

void QueueOutgoing(const ClipMsg& request, ULONGLONG connection)
{
	auto& state = State();
	{
		const std::lock_guard lock(state.lock);
		if (state.enabled && state.ready && state.connection == connection && state.local &&
			state.localId == request.flags && state.sendQueue.size() < 4)
		{
			auto outgoing = std::make_shared<Outbound>();
			outgoing->connection = connection;
			outgoing->request = request;
			outgoing->snapshot = state.local;
			state.sendQueue.push_back(std::move(outgoing));
			if (state.worker) return;
			try
			{
				std::thread(RunOutgoing).detach();
				state.worker = true;
				return;
			}
			catch (const std::system_error&)
			{
				state.sendQueue.clear();
			}
		}
	}
	Send(connection, Message(RC_CM_ABORT, request.fmt, request.flags, request.seq),
		"Clipboard offer was superseded");
}

void HandleOffer(const ClipMsg& message, std::string_view data, ULONGLONG connection)
{
	auto& state = State();
	auto offer = std::make_shared<Offer>();
	offer->connection = connection;
	offer->clipboardSequence = GetClipboardSequenceNumber();
	offer->id = message.flags;
	offer->formats = message.fmt & Formats;
	const bool files = (offer->formats & RC_CF_FILES) != 0;
	const int primary = Primary(offer->formats);
	if (files ? !DecodeFileOffer(message, data, offer->files) : (!primary || !data.empty() || message.size > MaxMemory))
		return;
	{
		const std::lock_guard lock(state.lock);
		if (!state.enabled || !state.ready || state.connection != connection ||
			((state.peerFlags & RC_CLIP_CAP_OFFER_ID) ? offer->id <= 0 : offer->id != 0))
			return;
		offer->fullStream = (state.peerFlags & RC_CLIP_CAP_FILE_STREAM) != 0;
		state.remote = offer;
	}
	if (files)
		ScheduleClipboardUpdate();
	else if (!Send(connection, Message(RC_CM_REQUEST, primary, offer->id)))
	{
		const std::lock_guard lock(state.lock);
		if (state.remote == offer) state.remote.reset();
	}
}

void HandleMemoryData(const ClipMsg& message, std::string_view data, ULONGLONG connection)
{
	auto& state = State();
	const int format = (message.fmt & TextFormats) ? RC_CF_UNICODE : message.fmt;
	bool notify = false;
	{
		const std::lock_guard lock(state.lock);
		const auto& offer = state.remote;
		if (!offer || !offer->files.empty() || offer->connection != connection || offer->id != message.flags ||
			message.seq != 0 || !(offer->formats & (format == RC_CF_UNICODE ? TextFormats : format)) ||
			(offer->memory.formats & format))
			return;
		auto& memory = offer->memory;
		std::string* target = nullptr;
		switch (format)
		{
		case RC_CF_UNICODE: target = &memory.text; break;
		case RC_CF_PNG: target = &memory.png; break;
		case RC_CF_HTML: target = &memory.html; break;
		case RC_CF_RTF: target = &memory.rtf; break;
		default: return;
		}
		// Old senders used per-chunk sizes; current senders use the total.
		if (message.offset != target->size() || data.size() > MaxMemory - target->size() ||
			message.size > MaxMemory || (message.size != data.size() && message.size < target->size() + data.size()) ||
			(message.last && message.size != data.size() && message.size != target->size() + data.size()))
		{
			if (format == Primary(offer->formats))
				state.remote.reset();
			return;
		}
		if (!data.empty()) target->append(data.data(), data.size());
		if (message.last)
		{
			memory.formats |= format;
			notify = (memory.formats & Primary(offer->formats)) != 0;
		}
	}
	if (notify) ScheduleClipboardUpdate();
}

bool RequestFile(const Download& download)
{
	return Send(download.offer->connection, Message(RC_CM_REQUEST, RC_CF_FILES, download.offer->id,
		download.receiver.Index(), download.receiver.Offset()));
}

void HandleFileData(const ClipMsg& message, std::string_view data, ULONGLONG connection)
{
	auto& state = State();
	std::shared_ptr<Download> download;
	bool requestMore = false;
	bool failure = false;
	ClipMsg nextRequest{};
	{
		const std::lock_guard lock(state.lock);
		download = state.download;
		if (!download || download->offer->connection != connection || download->offer->id != message.flags) return;
		const auto result = download->receiver.Append(message, data);
		++download->progress;
		if (result == FileReceiver::Result::Complete)
			FinishDownloadLocked(state, true);
		else if (result == FileReceiver::Result::Failed)
		{
			FinishDownloadLocked(state, false);
			failure = true;
		}
		else
		{
			requestMore = result == FileReceiver::Result::Next || !download->offer->fullStream;
			if (requestMore)
				nextRequest = Message(RC_CM_REQUEST, RC_CF_FILES, download->offer->id,
					download->receiver.Index(), download->receiver.Offset());
			state.progress.notify_all();
		}
	}
	if (failure)
	{
		LogLine("剪贴板文件接收失败：数据不完整或本地文件无法写入");
		Send(connection, Message(RC_CM_ABORT, RC_CF_FILES, download->offer->id, message.seq));
	}
	if (requestMore && !Send(connection, nextRequest))
	{
		const std::lock_guard lock(state.lock);
		if (state.download == download) FinishDownloadLocked(state, false);
	}
}

void HandleAbort(const ClipMsg& message, ULONGLONG connection)
{
	auto& state = State();
	const std::lock_guard lock(state.lock);
	if (state.download && state.download->offer->connection == connection &&
		state.download->offer->id == message.flags && (message.fmt & RC_CF_FILES))
		FinishDownloadLocked(state, false);
	if (state.remote && state.remote->files.empty() && state.remote->connection == connection &&
		state.remote->id == message.flags && (Primary(message.fmt) || !message.fmt))
		state.remote.reset();
	if (state.sending && state.sending->connection == connection &&
		state.sending->request.flags == message.flags && (message.fmt & RC_CF_FILES))
		state.sending->cancelled.store(true);
}

void HandlePaste()
{
	INPUT input[4]{};
	input[0].type = input[1].type = input[2].type = input[3].type = INPUT_KEYBOARD;
	input[0].ki.wVk = input[3].ki.wVk = VK_CONTROL;
	input[1].ki.wVk = input[2].ki.wVk = 'V';
	input[2].ki.dwFlags = input[3].ki.dwFlags = KEYEVENTF_KEYUP;
	SendInput(4, input, sizeof(INPUT));
}
}

bool SendClipboard(int op, const std::string& text)
{
	if (!g_connected) return false;
	ClipReq request{op};
	std::string body(reinterpret_cast<const char*>(&request), sizeof(request));
	body += ExtGbk2Utf8(text);
	return SendCmdPacket(CMD_CLIPBOARD, body.data(), static_cast<int>(body.size()));
}

void CClipConnectionChanged(bool connected)
{
	auto& state = State();
	const auto connection = connected ? ClientConnection() : 0;
	bool enabled;
	{
		const std::lock_guard lock(state.lock);
		ResetOffersLocked(state);
		state.connection = connection;
		state.ready = false;
		state.peerFlags = 0;
		state.lastSequence = GetClipboardSequenceNumber();
		enabled = state.enabled;
	}
	if (g_hwnd && connection) SendHello(connection, enabled);
	ScheduleClipboardUpdate();
}

void CClipSetEnabled(bool enabled)
{
	auto& state = State();
	ULONGLONG connection;
	{
		const std::lock_guard lock(state.lock);
		state.enabled = enabled;
		connection = state.connection;
		ResetOffersLocked(state);
		state.ready = false;
		state.lastSequence = 0;
	}
	SendHello(connection, enabled);
	ScheduleClipboardUpdate();
}

void CClipPollLocal(bool changed)
{
	CClipApplyPending();
	if (!g_hwnd || GetClipboardOwner() == g_hwnd) return;
	auto& state = State();
	ULONGLONG connection;
	{
		const std::lock_guard lock(state.lock);
		if (!state.enabled || !state.ready || !state.connection ||
			(!changed && GetClipboardSequenceNumber() == state.lastSequence))
			return;
		connection = state.connection;
	}
	auto snapshot = std::make_shared<Snapshot>();
	if (!ReadSnapshot(g_hwnd, *snapshot)) return;

	int id = 0;
	{
		const std::lock_guard lock(state.lock);
		if (!state.enabled || !state.ready || state.connection != connection ||
			!snapshot->sequence || snapshot->sequence == state.lastSequence)
			return;
		state.lastSequence = snapshot->sequence;
		if (snapshot->memory.formats == 0 && snapshot->files.empty())
		{
			state.local.reset();
			state.localId = 0;
			return;
		}
		if (state.peerFlags & RC_CLIP_CAP_OFFER_ID)
		{
			if (state.offerId == INT_MAX) state.offerId = 0;
			id = ++state.offerId;
		}
		state.local = snapshot;
		state.localId = id;
	}

	const bool files = !snapshot->files.empty();
	const auto& memory = snapshot->memory;
	const size_t bytes = (memory.formats & RC_CF_PNG) ? memory.png.size() : memory.text.size();
	ClipMsg message = Message(RC_CM_OFFER, files ? RC_CF_FILES : memory.formats, id, 0, 0, bytes);
	std::string descriptors;
	if (files)
	{
		message.count = static_cast<int>(snapshot->files.size());
		descriptors.reserve(snapshot->files.size() * sizeof(ClipFileDesc));
		for (const auto& file : snapshot->files)
			descriptors.append(reinterpret_cast<const char*>(&file.descriptor), sizeof(file.descriptor));
	}
	if (!Send(connection, message, descriptors))
	{
		const std::lock_guard lock(state.lock);
		if (state.local == snapshot) state.lastSequence = 0;
	}
}

void CClipApplyPending()
{
	if (!g_hwnd) return;
	auto& state = State();
	std::shared_ptr<Offer> offer;
	Memory memory;
	bool clear;
	{
		const std::lock_guard lock(state.lock);
		clear = state.clearProvider;
		state.clearProvider = false;
		offer = state.remote;
		if (offer && offer->files.empty())
		{
			const auto available = offer->memory.formats;
			if (!(available & Primary(offer->formats)) || available == offer->applied)
				offer.reset();
			else
				memory = offer->memory;
		}
	}
	if (clear) ClearDelayedFiles(g_hwnd);
	if (!offer || offer->connection != ClientConnection()) return;
	const bool files = !offer->files.empty();
	const auto result = files ? PublishDelayedFiles(g_hwnd, offer->clipboardSequence) :
		PublishMemory(g_hwnd, offer->clipboardSequence, memory);
	if (result == PublishResult::Busy) return;

	const std::lock_guard lock(state.lock);
	if (result == PublishResult::Published && files && state.connection == offer->connection && state.enabled)
		state.provider = offer;
	if (state.remote != offer) return;
	if (files || result != PublishResult::Published)
		state.remote.reset();
	else
		offer->applied = memory.formats;
}

void CClipLostOwnership()
{
	auto& state = State();
	const std::lock_guard lock(state.lock);
	state.provider.reset();
	FinishDownloadLocked(state, false);
}

void CClipRenderFiles()
{
	auto& state = State();
	std::shared_ptr<Download> download;
	{
		const std::lock_guard lock(state.lock);
		if (!state.enabled || !state.provider || state.download) return;
		download = std::make_shared<Download>(state.provider);
		state.download = download;
		state.receivingFile.store(true);
	}
	const bool requested = RequestFile(*download);
	bool success = false;
	{
		std::unique_lock lock(state.lock);
		if (!requested && state.download == download)
			FinishDownloadLocked(state, false);
		while (!download->done)
		{
			const size_t oldProgress = download->progress;
			const bool notified = state.progress.wait_for(lock, std::chrono::seconds(30),
				[&] { return download->done || download->progress != oldProgress; });
			if (!notified && state.download == download)
				FinishDownloadLocked(state, false);
		}
		success = download->success;
	}
	if (success && RenderFileList(download->receiver.Paths()))
	{
		download->receiver.Preserve();
		const std::lock_guard lock(state.lock);
		if (state.provider == download->offer) state.provider.reset();
	}
	else
	{
		Send(download->offer->connection, Message(RC_CM_ABORT, RC_CF_FILES, download->offer->id));
		LogLine("剪贴板文件粘贴失败，远端文件未完整接收");
	}
}

bool CClipFileActive()
{
	auto& state = State();
	return state.receivingFile.load() || state.sendingFile.load();
}

void CClipHandleChannel(Packet* packet)
{
	if (!packet || packet->header.body_len < static_cast<int>(sizeof(ClipMsg))) return;
	ClipMsg message;
	memcpy(&message, packet->body, sizeof(message));
	const std::string_view bytes(packet->body + sizeof(message), packet->header.body_len - sizeof(message));
	const auto connection = ClientConnection();
	auto& state = State();
	{
		const std::lock_guard lock(state.lock);
		if (state.connection != connection || !state.connection) return;
		if (message.msg == RC_CM_HELLO)
		{
			state.peerFlags = message.flags;
			state.ready = true;
		}
		else if (!state.enabled || !state.ready)
			return;
	}

	switch (message.msg)
	{
	case RC_CM_HELLO:
		ScheduleClipboardUpdate();
		break;
	case RC_CM_OFFER:
		HandleOffer(message, bytes, connection);
		break;
	case RC_CM_REQUEST:
		QueueOutgoing(message, connection);
		break;
	case RC_CM_DATA:
		if (message.fmt == RC_CF_FILES) HandleFileData(message, bytes, connection);
		else HandleMemoryData(message, bytes, connection);
		break;
	case RC_CM_ABORT:
		HandleAbort(message, connection);
		break;
	case RC_CM_PASTE:
		HandlePaste();
		break;
	default:
		break;
	}
}
