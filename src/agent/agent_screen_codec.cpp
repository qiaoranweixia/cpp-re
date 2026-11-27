#include "agent_screen_codec.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cwchar>
#include <memory>

namespace
{
class ScreenCodecs
{
public:
	ScreenCodecs()
	{
		Gdiplus::GdiplusStartupInput input;
		if (Gdiplus::GdiplusStartup(&token_, &input, nullptr) != Gdiplus::Ok)
		{
			token_ = 0;
			return;
		}
		UINT count = 0, size = 0;
		if (Gdiplus::GetImageEncodersSize(&count, &size) != Gdiplus::Ok || !size)
			return;
		const std::unique_ptr<void, decltype(&free)> storage(malloc(size), free);
		auto* const info = static_cast<Gdiplus::ImageCodecInfo*>(storage.get());
		if (!info || Gdiplus::GetImageEncoders(count, size, info) != Gdiplus::Ok)
			return;
		for (UINT index = 0; index < count; ++index)
		{
			if (wcscmp(info[index].MimeType, L"image/png") == 0)
				png_ = info[index].Clsid;
			else if (wcscmp(info[index].MimeType, L"image/jpeg") == 0)
				jpeg_ = info[index].Clsid;
		}
	}

	~ScreenCodecs()
	{
		if (token_)
			Gdiplus::GdiplusShutdown(token_);
	}

	ScreenCodecs(const ScreenCodecs&) = delete;
	ScreenCodecs& operator=(const ScreenCodecs&) = delete;
	bool Ready() const { return token_ != 0; }
	const CLSID& Encoder(int format) const { return format == RC_ENC_JPEG ? jpeg_ : png_; }

private:
	ULONG_PTR token_ = 0;
	CLSID jpeg_{};
	CLSID png_{};
};

bool Encode(Gdiplus::Bitmap& bitmap, const CLSID& codec, int format, ULONG quality,
	std::vector<char>& packet)
{
	const CLSID missing{};
	if (IsEqualGUID(codec, missing))
		return false;
	IStream* raw = nullptr;
	if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &raw)))
		return false;
	const auto release = [](IStream* stream) { stream->Release(); };
	const std::unique_ptr<IStream, decltype(release)> stream(raw, release);

	Gdiplus::EncoderParameters parameters{};
	parameters.Count = 1;
	parameters.Parameter[0].Guid = Gdiplus::EncoderQuality;
	parameters.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
	parameters.Parameter[0].NumberOfValues = 1;
	parameters.Parameter[0].Value = &quality;
	if (bitmap.Save(stream.get(), &codec, format == RC_ENC_JPEG ? &parameters : nullptr) != Gdiplus::Ok)
		return false;

	STATSTG info{};
	HGLOBAL memory = nullptr;
	if (FAILED(stream->Stat(&info, STATFLAG_NONAME)) || !info.cbSize.QuadPart ||
		info.cbSize.QuadPart > RC_MAX_BODY - sizeof(ScreenFrameHead) ||
		FAILED(GetHGlobalFromStream(stream.get(), &memory)))
		return false;
	const auto size = static_cast<size_t>(info.cbSize.QuadPart);
	packet.resize(sizeof(ScreenFrameHead) + size);
	const void* const bytes = GlobalLock(memory);
	if (!bytes)
		return false;
	memcpy(packet.data() + sizeof(ScreenFrameHead), bytes, size);
	GlobalUnlock(memory);
	return true;
}
}

bool EncodeScreenPixels(BYTE* pixels, int width, int height, int stride, int encoding,
	int quality, int& encodedFormat, std::vector<char>& packet)
{
	static const ScreenCodecs codecs;
	if (!codecs.Ready() || !pixels || width <= 0 || height <= 0)
		return false;
	Gdiplus::Bitmap bitmap(width, height, stride, PixelFormat32bppRGB, pixels);
	if (bitmap.GetLastStatus() != Gdiplus::Ok)
		return false;

	const ULONG configuredQuality = static_cast<ULONG>(std::clamp(quality, 10, 100));
	const auto attempt = [&](int format, ULONG selectedQuality)
	{
		if (!Encode(bitmap, codecs.Encoder(format), format, selectedQuality, packet))
			return false;
		encodedFormat = format;
		return true;
	};
	if (attempt(encoding, configuredQuality))
		return true;
	if (encoding == RC_ENC_JPEG && attempt(RC_ENC_PNG, configuredQuality))
		return true;

	// A lossless full frame can exceed the protocol's payload cap at high resolutions.
	const ULONG fallbackQuality = (std::min)(configuredQuality, 45UL);
	return (encoding != RC_ENC_JPEG || fallbackQuality < configuredQuality)
		&& attempt(RC_ENC_JPEG, fallbackQuality);
}
