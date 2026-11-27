#include "agent_clip_files.h"
#include "agent_paths.h"
#include <objbase.h>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <utility>

namespace
{
std::wstring LeafName(const ClipFileDesc& file)
{
	const auto* end = static_cast<const char*>(memchr(file.name, '\0', sizeof(file.name)));
	if (!end || end == file.name)
		return {};
	std::string_view path(file.name, end - file.name);
	const size_t slash = path.find_last_of("/\\");
	if (slash != std::string_view::npos)
		path.remove_prefix(slash + 1);
	const std::wstring name = DecodeClipboardUtf8(path);
	if (name.empty() || name.size() > 255 || name.back() == L'.' || name.back() == L' ' ||
		name.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos)
		return {};
	for (const wchar_t ch : name)
	{
		if (ch < 32)
			return {};
	}
	const auto stem = std::wstring_view(name).substr(0, name.find(L'.'));
	const auto base = stem.substr(0, stem.find_last_not_of(L' ') + 1);
	for (const auto reserved : { L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$" })
	{
		if (CompareStringOrdinal(base.data(), static_cast<int>(base.size()), reserved, -1, TRUE) == CSTR_EQUAL)
			return {};
	}
	if (base.size() == 4 && std::wstring_view(L"123456789¹²³").find(base.back()) != std::wstring_view::npos &&
		(CompareStringOrdinal(base.data(), 3, L"COM", 3, TRUE) == CSTR_EQUAL ||
		 CompareStringOrdinal(base.data(), 3, L"LPT", 3, TRUE) == CSTR_EQUAL))
		return {};
	return name;
}

std::wstring NewReceiveDirectory()
{
	std::wstring base;
	if (FileRoot().empty())
	{
		wchar_t temporary[MAX_PATH + 1];
		const DWORD length = GetTempPathW(_countof(temporary), temporary);
		if (length == 0 || length >= _countof(temporary))
			return {};
		base.assign(temporary, length);
	}
	else if (!ResolveFilePath(FileRoot(), base))
		return {};

	if (base.back() != L'\\' && base.back() != L'/')
		base += L'\\';
	GUID id;
	wchar_t suffix[40];
	if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, _countof(suffix)))
		return {};
	base += L"RCClip-";
	base += suffix;
	return CreateDirectoryW(base.c_str(), nullptr) ? base : std::wstring();
}

void AbortSend(const std::shared_ptr<ClipboardSendJob>& job, const char* reason)
{
	job->finished = true;
	if (!job->cancelled)
	{
		ClipMsg abort{};
		abort.msg = RC_CM_ABORT;
		abort.fmt = RC_CF_FILES;
		abort.seq = job->index;
		abort.last = 1;
		abort.flags = job->offerId;
		SendClipboardMessage(job->peer, abort, reason, strlen(reason));
	}
}

void SendFile(const std::shared_ptr<ClipboardSendJob>& job)
{
	if (job->cancelled)
	{
		job->finished = true;
		return;
	}
	const auto& desc = job->file;
	std::wstring path = DecodeClipboardUtf8(desc.name);
	if (!FileRoot().empty() && !ResolveFilePath(desc.name, path))
		path.clear();
	if (path.empty() || desc.is_dir || desc.size > LLONG_MAX || job->offset > desc.size)
	{
		AbortSend(job, "clipboard file or offset is unavailable");
		return;
	}
	FILE* raw = nullptr;
	_wfopen_s(&raw, path.c_str(), L"rb");
	const std::unique_ptr<FILE, decltype(&fclose)> file(raw, fclose);
	if (!file || _fseeki64(file.get(), 0, SEEK_END) != 0 ||
		_ftelli64(file.get()) != static_cast<long long>(desc.size) ||
		_fseeki64(file.get(), static_cast<long long>(job->offset), SEEK_SET) != 0)
	{
		AbortSend(job, "clipboard file changed or cannot be opened");
		return;
	}

	std::vector<char> bytes(RC_CLIP_CHUNK);
	auto offset = job->offset;
	while (!job->cancelled)
	{
		const auto want = static_cast<size_t>((std::min)(desc.size - offset,
			static_cast<unsigned long long>(bytes.size())));
		if (want && fread(bytes.data(), 1, want, file.get()) != want)
		{
			AbortSend(job, "clipboard file read failed");
			return;
		}
		ClipMsg chunk{};
		chunk.msg = RC_CM_DATA;
		chunk.fmt = RC_CF_FILES;
		chunk.seq = job->index;
		chunk.offset = offset;
		chunk.size = desc.size;
		chunk.last = offset + want == desc.size;
		chunk.count = job->count;
		chunk.flags = job->offerId;
		if (chunk.last)
			job->finished = true; // The peer may request the next file as soon as this frame arrives.
		if (!SendClipboardMessage(job->peer, chunk, bytes.data(), want) || chunk.last)
			break;
		offset += want;
	}
	job->finished = true;
}
}

bool StartClipboardFileSend(const std::shared_ptr<ClipboardSendJob>& job)
{
	try
	{
		std::thread(SendFile, job).detach();
		return true;
	}
	catch (const std::system_error&)
	{
		return false;
	}
}

bool ClipboardFileReceive::Begin(std::vector<ClipFileDesc> files)
{
	Reset();
	if (files.empty())
		return false;
	for (const auto& file : files)
	{
		if (file.is_dir || file.size > LLONG_MAX || LeafName(file).empty())
			return false;
	}
	directory_ = NewReceiveDirectory();
	if (directory_.empty())
		return false;
	files_ = std::move(files);
	return true;
}

bool ClipboardFileReceive::OpenCurrentFile()
{
	const std::wstring name = LeafName(files_[index_]);
	for (unsigned int copy = 1; copy <= paths_.size() + 1; ++copy)
	{
		std::wstring leaf = name;
		if (copy > 1)
		{
			const size_t dot = name.find_last_of(L'.');
			const size_t split = dot == 0 || dot == std::wstring::npos ? name.size() : dot;
			leaf.insert(split, L" (" + std::to_wstring(copy) + L")");
		}
		std::wstring full = directory_ + L"\\" + leaf;
		int fd = -1;
		const errno_t error = _wsopen_s(&fd, full.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY,
			_SH_DENYRW, _S_IREAD | _S_IWRITE);
		if (error == EEXIST)
			continue;
		if (error)
			return false;
		paths_.push_back(std::move(full));
		stream_ = _fdopen(fd, "wb");
		if (!stream_)
			_close(fd);
		return stream_ != nullptr;
	}
	return false;
}

ClipboardFileReceive::Result ClipboardFileReceive::Receive(const ClipMsg& message, const char* data, size_t size)
{
	if (!Active() || index_ >= files_.size() || message.seq != index_ || message.offset != offset_)
		return Result::Failed;
	const auto expected = files_[index_].size;
	if (size > RC_CLIP_CHUNK || size > expected - offset_ ||
		(message.size != expected && message.size != size) ||
		(message.last != 0 && message.last != 1) ||
		(!message.last && size == 0) || (message.last && offset_ + size != expected))
		return Result::Failed;
	if (!stream_ && !OpenCurrentFile())
		return Result::Failed;
	if (size && fwrite(data, 1, size, stream_) != size)
		return Result::Failed;
	offset_ += size;
	if (!message.last)
		return Result::Continue;
	const int result = fclose(stream_);
	stream_ = nullptr;
	if (result)
		return Result::Failed;
	offset_ = 0;
	++index_;
	return index_ == files_.size() ? Result::Complete : Result::Next;
}

void ClipboardFileReceive::Reset()
{
	if (stream_)
		fclose(stream_);
	stream_ = nullptr;
	for (const auto& path : paths_)
		DeleteFileW(path.c_str());
	if (!directory_.empty())
		RemoveDirectoryW(directory_.c_str());
	KeepPublished();
}

void ClipboardFileReceive::KeepPublished()
{
	directory_.clear();
	files_.clear();
	paths_.clear();
	index_ = 0;
	offset_ = 0;
}
