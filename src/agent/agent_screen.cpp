#include "agent_screen.h"
#include "agent_screen_codec.h"
#include "agent_session.h"
#include <algorithm>
#include <cstddef>
#include <new>

namespace
{
constexpr ULONGLONG ResizeStableMs = 800;
constexpr long long MaxCapturePixels = 64LL * 1024 * 1024;
constexpr int Padding = 8;

struct ScreenCapture
{
	HDC dc = nullptr;
	HBITMAP bitmap = nullptr;
	HGDIOBJ previousBitmap = nullptr;
	BYTE* pixels = nullptr;
	SIZE size{};
	SIZE candidate{};
	SIZE lastSent{};
	ULONGLONG resizeAt = 0;
	ScreenCtrl controls{ 0, 70, RC_ENC_PNG, 1, 1 };
	std::vector<BYTE> previous;
	std::vector<char> packet;
	bool hasBaseline = false;

	~ScreenCapture() { ReleaseBuffer(); }

	void ReleaseBuffer()
	{
		if (dc && previousBitmap)
			SelectObject(dc, previousBitmap);
		if (bitmap)
			DeleteObject(bitmap);
		if (dc)
			DeleteDC(dc);
		dc = nullptr;
		bitmap = nullptr;
		previousBitmap = nullptr;
		pixels = nullptr;
		size = {};
		previous.clear();
		hasBaseline = false;
	}
};

ScreenCapture capture;

bool SameSize(const SIZE& a, const SIZE& b)
{
	return a.cx == b.cx && a.cy == b.cy;
}

bool CaptureBuffer(HDC desktop, const SIZE& size)
{
	if (capture.dc && SameSize(capture.size, size))
		return true;
	capture.ReleaseBuffer();
	try
	{
		capture.previous.resize(static_cast<size_t>(size.cx) * size.cy * 4);
	}
	catch (const std::bad_alloc&)
	{
		return false;
	}

	capture.dc = CreateCompatibleDC(desktop);
	if (!capture.dc)
		return false;
	BITMAPINFO info{};
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = size.cx;
	info.bmiHeader.biHeight = -size.cy;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	void* pixels = nullptr;
	capture.bitmap = CreateDIBSection(capture.dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
	if (capture.bitmap && pixels)
	{
		capture.previousBitmap = SelectObject(capture.dc, capture.bitmap);
		if (capture.previousBitmap && capture.previousBitmap != HGDI_ERROR)
		{
			capture.pixels = static_cast<BYTE*>(pixels);
			capture.size = size;
			return true;
		}
		capture.previousBitmap = nullptr;
	}
	capture.ReleaseBuffer();
	return false;
}

bool FindDamage(const BYTE* current, const BYTE* previous, int width, int height, RECT& damage)
{
	const size_t stride = static_cast<size_t>(width) * 4;
	int left = width, right = 0, top = height, bottom = 0;
	for (int row = 0; row < height; ++row)
	{
		const BYTE* const a = current + static_cast<size_t>(row) * stride;
		const BYTE* const b = previous + static_cast<size_t>(row) * stride;
		if (memcmp(a, b, stride) == 0)
			continue;
		const auto start = std::mismatch(a, a + stride, b).first - a;
		const auto end = std::mismatch(std::make_reverse_iterator(a + stride),
			std::make_reverse_iterator(a + start), std::make_reverse_iterator(b + stride)).first.base() - a;
		left = (std::min)(left, static_cast<int>(start / 4));
		right = (std::max)(right, static_cast<int>((end + 3) / 4));
		top = (std::min)(top, row);
		bottom = row + 1;
	}
	if (bottom == 0)
		return false;
	damage = { (std::max)(0, left - Padding), (std::max)(0, top - Padding),
		(std::min)(width, right + Padding), (std::min)(height, bottom + Padding) };
	return true;
}

void AcknowledgeWithoutPixels()
{
	ScreenFrameHead frame{};
	frame.full_w = capture.lastSent.cx;
	frame.full_h = capture.lastSent.cy;
	frame.format = capture.controls.encode;
	frame.flags = RC_FR_NODATA;
	SendCmd(Sess().clientSock, CMD_SCREEN, reinterpret_cast<const char*>(&frame), sizeof(frame));
}

bool CaptureDesktop(const SIZE& size)
{
	const HDC desktop = GetDC(nullptr);
	if (!desktop)
		return false;
	const bool captured = CaptureBuffer(desktop, size) &&
		BitBlt(capture.dc, 0, 0, size.cx, size.cy, desktop, 0, 0, SRCCOPY | CAPTUREBLT) &&
		GdiFlush();
	ReleaseDC(nullptr, desktop);
	return captured;
}

void KeepSentPixels(const RECT& sent)
{
	const size_t stride = static_cast<size_t>(capture.size.cx) * 4;
	const size_t bytes = static_cast<size_t>(sent.right - sent.left) * 4;
	for (LONG row = sent.top; row < sent.bottom; ++row)
	{
		const size_t offset = static_cast<size_t>(row) * stride + sent.left * 4;
		memcpy(capture.previous.data() + offset, capture.pixels + offset, bytes);
	}
	capture.hasBaseline = true;
	capture.lastSent = capture.size;
	capture.controls.force_full = 0;
}
}

void ResetScreenSession()
{
	capture.ReleaseBuffer();
	std::vector<BYTE>().swap(capture.previous);
	std::vector<char>().swap(capture.packet);
	capture.candidate = {};
	capture.lastSent = {};
	capture.resizeAt = 0;
	capture.controls = { 0, 70, RC_ENC_PNG, 1, 1 };
}

void ApplyScreenControls(Packet* packet)
{
	if (packet->header.body_len < static_cast<int>(offsetof(ScreenCtrl, force_full)))
		return;
	ScreenCtrl controls{};
	const auto bytes = (std::min)(static_cast<size_t>(packet->header.body_len), sizeof(controls));
	memcpy(&controls, packet->body, bytes);
	controls.fps = std::clamp(controls.fps, 0, 60);
	controls.quality = std::clamp(controls.quality, 10, 100);
	controls.encode = controls.encode == RC_ENC_JPEG ? RC_ENC_JPEG : RC_ENC_PNG;
	controls.force_full = controls.force_full || capture.controls.force_full ||
		controls.encode != capture.controls.encode || controls.quality != capture.controls.quality;
	capture.controls = controls;
}

void HandleScreen(Packet* packet)
{
	if (packet->header.body_len)
		ApplyScreenControls(packet);

	const SIZE size{ GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
	if (size.cx <= 0 || size.cy <= 0 ||
		static_cast<long long>(size.cx) * size.cy > MaxCapturePixels)
	{
		AcknowledgeWithoutPixels();
		return;
	}

	const ULONGLONG now = GetTickCount64();
	if (!SameSize(size, capture.candidate))
	{
		capture.candidate = size;
		capture.resizeAt = now;
	}
	if (capture.lastSent.cx && !SameSize(size, capture.lastSent) &&
		now - capture.resizeAt < ResizeStableMs)
	{
		AcknowledgeWithoutPixels();
		return;
	}
	if (!CaptureDesktop(size))
	{
		AcknowledgeWithoutPixels();
		return;
	}

	RECT region{ 0, 0, size.cx, size.cy };
	bool full = capture.controls.force_full || !capture.hasBaseline;
	if (!full && !FindDamage(capture.pixels, capture.previous.data(), size.cx, size.cy, region))
	{
		AcknowledgeWithoutPixels();
		return;
	}
	const auto area = static_cast<long long>(region.right - region.left) * (region.bottom - region.top);
	if (!full && area * 100 > static_cast<long long>(size.cx) * size.cy * 55)
	{
		full = true;
		region = { 0, 0, size.cx, size.cy };
	}

	ScreenFrameHead frame{};
	frame.full_w = size.cx;
	frame.full_h = size.cy;
	frame.x = region.left;
	frame.y = region.top;
	frame.w = region.right - region.left;
	frame.h = region.bottom - region.top;
	frame.flags = full ? RC_FR_FULL : RC_FR_PARTIAL;
	const int stride = size.cx * 4;
	BYTE* const pixels = capture.pixels + static_cast<size_t>(region.top) * stride + region.left * 4;
	bool encoded = false;
	try
	{
		encoded = EncodeScreenPixels(pixels, frame.w, frame.h, stride, capture.controls.encode,
			capture.controls.quality, frame.format, capture.packet);
	}
	catch (const std::bad_alloc&)
	{
	}
	if (!encoded)
	{
		AcknowledgeWithoutPixels();
		return;
	}
	memcpy(capture.packet.data(), &frame, sizeof(frame));
	if (SendCmd(Sess().clientSock, CMD_SCREEN, capture.packet.data(), static_cast<int>(capture.packet.size())))
		KeepSentPixels(region);
}
