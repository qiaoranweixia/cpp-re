#include "client_shared.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>
#pragma comment(lib, "gdiplus.lib")

namespace
{
constexpr UINT kCameraUpdate = WM_APP + 11;
constexpr UINT_PTR kStatsTimer = 1;
constexpr ULONGLONG kStatsWindowMs = 1000;
constexpr int kStatusHeight = 20;
constexpr char kCameraClass[] = "RcCamWnd";

struct CameraMailbox
{
	std::mutex lock;
	HWND window = nullptr;
	ULONGLONG connection = 0;
	bool ready = false;
	bool posted = false;
	bool disconnected = false;
	std::vector<char> frame;
	std::deque<std::string> status;
};

CameraMailbox& Mailbox()
{
	// The receiver can still unwind as the process exits.
	static auto* mailbox = new CameraMailbox;
	return *mailbox;
}

// Except for the mailbox, camera state belongs to the window thread.
HWND cameraWindow = nullptr;
ULONG_PTR gdiplusToken = 0;
ULONGLONG activeConnection = 0;
CameraReq activeRequest{};
bool fallbackTried = false;
std::string cameraStatus = "未开始";
std::unique_ptr<Gdiplus::Bitmap> cameraImage;
bool imageNeedsPaint = false;
std::deque<ULONGLONG> paintedAt;
unsigned long long totalPainted = 0;
int titleFps = -1;

void PostUpdate(CameraMailbox& mailbox)
{
	if (!mailbox.posted && mailbox.window)
		mailbox.posted = PostMessageA(mailbox.window, kCameraUpdate, 0, 0) != FALSE;
}

void ArmReceiver(ULONGLONG connection)
{
	auto& mailbox = Mailbox();
	const std::lock_guard guard(mailbox.lock);
	mailbox.connection = connection;
	mailbox.ready = false;
	mailbox.disconnected = false;
	mailbox.frame.clear();
	mailbox.status.clear();
}

void ResetDisplay()
{
	cameraImage.reset();
	imageNeedsPaint = false;
	paintedAt.clear();
	totalPainted = 0;
	titleFps = -1;
}

int DisplayFps()
{
	const auto now = GetTickCount64();
	while (!paintedAt.empty() && now - paintedAt.front() >= kStatsWindowMs)
		paintedAt.pop_front();
	return static_cast<int>(paintedAt.size());
}

void UpdateTitle(bool force = false)
{
	const int fps = DisplayFps();
	if (!cameraWindow || (!force && fps == titleFps)) return;
	titleFps = fps;
	const UINT width = cameraImage ? cameraImage->GetWidth() : 0;
	const UINT height = cameraImage ? cameraImage->GetHeight() : 0;
	char title[256];
	_snprintf_s(title, _TRUNCATE, "摄像头 - %s  %ux%u  显示 %d fps", cameraStatus.c_str(), width, height, fps);
	SetWindowTextA(cameraWindow, title);
}

void RefreshCamera()
{
	UpdateTitle(true);
	if (cameraWindow) InvalidateRect(cameraWindow, nullptr, FALSE);
}

bool SendCamera(const CameraReq& request, ULONGLONG connection)
{
	return SendCmdPacket(CMD_CAMERA, reinterpret_cast<const char*>(&request), sizeof(request), connection);
}

void StopCamera(bool notify, const std::string& status)
{
	const auto connection = std::exchange(activeConnection, 0);
	ArmReceiver(0);
	ResetDisplay();
	cameraStatus = status;
	if (notify && connection)
		SendCamera({RC_CAM_STOP, 0, 0, 0, 10, 75}, connection);
	RefreshCamera();
}

struct ReleaseStream
{
	void operator()(IStream* stream) const { stream->Release(); }
};

std::unique_ptr<Gdiplus::Bitmap> DecodeCamera(const std::vector<char>& jpeg)
{
	HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, jpeg.size());
	if (!memory) return {};
	void* data = GlobalLock(memory);
	if (!data)
	{
		GlobalFree(memory);
		return {};
	}
	memcpy(data, jpeg.data(), jpeg.size());
	GlobalUnlock(memory);

	IStream* raw = nullptr;
	if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &raw)) || !raw)
	{
		GlobalFree(memory);
		return {};
	}
	const std::unique_ptr<IStream, ReleaseStream> stream(raw);
	const std::unique_ptr<Gdiplus::Bitmap> source(Gdiplus::Bitmap::FromStream(stream.get()));
	if (!source || source->GetLastStatus() != Gdiplus::Ok) return {};
	const UINT width = source->GetWidth(), height = source->GetHeight();
	if (!width || !height || width > 8192 || height > 8192 ||
		static_cast<unsigned long long>(width) * height > 32ULL * 1024 * 1024)
		return {};

	// Materialize pixels while the JPEG source stream is still alive.
	auto bitmap = std::make_unique<Gdiplus::Bitmap>(static_cast<int>(width), static_cast<int>(height), PixelFormat32bppPARGB);
	if (bitmap->GetLastStatus() != Gdiplus::Ok) return {};
	Gdiplus::Graphics graphics(bitmap.get());
	if (graphics.DrawImage(source.get(), 0, 0, static_cast<int>(width), static_cast<int>(height)) != Gdiplus::Ok)
		return {};
	return bitmap;
}

bool IsCameraStarted(const std::string& status)
{
	return status.rfind("ok:camera starting", 0) == 0;
}

bool IsCameraStopped(const std::string& status)
{
	return status.rfind("ok:camera stopped", 0) == 0;
}

bool IsCameraError(const std::string& status)
{
	return status.rfind("err:", 0) == 0 || status.find("fail") != std::string::npos ||
		status.find("error") != std::string::npos || status.find("失败") != std::string::npos ||
		status.find("没有") != std::string::npos;
}

bool ApplyCameraStatus(const std::string& status)
{
	ConPrint("  摄像头: %s", status.c_str());
	if (IsCameraError(status))
	{
		if (activeRequest.width > 0 && !fallbackTried && status.find("协商失败") != std::string::npos)
		{
			fallbackTried = true;
			activeRequest.width = activeRequest.height = 0;
			ArmReceiver(activeConnection);
			if (SendCamera(activeRequest, activeConnection))
			{
				cameraStatus = "正在尝试摄像头原生分辨率";
				ConPrint("  摄像头: 请求分辨率不被支持，正在尝试原生分辨率");
				RefreshCamera();
				return false;
			}
		}
		StopCamera(false, status);
		return false;
	}
	if (IsCameraStopped(status))
	{
		StopCamera(false, "已停止");
		return false;
	}
	cameraStatus = status;
	RefreshCamera();
	return true;
}

void ConsumeCameraUpdate(HWND hwnd)
{
	std::vector<char> jpeg;
	std::deque<std::string> status;
	ULONGLONG connection;
	bool disconnected;
	{
		auto& mailbox = Mailbox();
		const std::lock_guard guard(mailbox.lock);
		mailbox.posted = false;
		disconnected = std::exchange(mailbox.disconnected, false);
		connection = mailbox.connection;
		jpeg.swap(mailbox.frame);
		status.swap(mailbox.status);
	}
	if (disconnected || (activeConnection && activeConnection != ClientConnection()))
	{
		StopCamera(false, "连接已断开");
		return;
	}
	if (!connection || connection != activeConnection) return;
	for (const auto& line : status)
		if (!ApplyCameraStatus(line)) return;

	if (jpeg.empty() || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return;
	auto bitmap = DecodeCamera(jpeg);
	if (!bitmap || connection != ClientConnection()) return;
	const bool firstFrame = !cameraImage;
	cameraImage = std::move(bitmap);
	imageNeedsPaint = true;
	InvalidateRect(hwnd, nullptr, FALSE);
	// WM_PAINT is lower priority than posted frame notifications.
	UpdateWindow(hwnd);
	if (firstFrame) UpdateTitle(true);
}

void ClearRegion(HDC dc, int left, int top, int right, int bottom)
{
	if (right <= left || bottom <= top) return;
	const RECT region{left, top, right, bottom};
	FillRect(dc, &region, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
}

void PaintCamera(HWND hwnd, HDC dc)
{
	RECT bounds{};
	GetClientRect(hwnd, &bounds);
	RECT body = bounds;
	body.bottom = (std::max)(body.top, body.bottom - kStatusHeight);
	const bool canPaint = cameraImage && activeConnection == ClientConnection() &&
		body.right > body.left && body.bottom > body.top;
	if (canPaint)
	{
		const double width = cameraImage->GetWidth();
		const double height = cameraImage->GetHeight();
		const double sx = (body.right - body.left) / width;
		const double sy = (body.bottom - body.top) / height;
		const double scale = sx < sy ? sx : sy;
		const int dw = (std::max)(1, static_cast<int>(width * scale));
		const int dh = (std::max)(1, static_cast<int>(height * scale));
		const int x = body.left + (body.right - body.left - dw) / 2;
		const int y = body.top + (body.bottom - body.top - dh) / 2;
		const RECT imageArea{x, y, x + dw, y + dh};
		// Clear the letterbox only. Erasing the image rectangle before drawing
		// the next opaque frame creates a visible flash on some displays.
		ClearRegion(dc, body.left, body.top, body.right, imageArea.top);
		ClearRegion(dc, body.left, imageArea.bottom, body.right, body.bottom);
		ClearRegion(dc, body.left, imageArea.top, imageArea.left, imageArea.bottom);
		ClearRegion(dc, imageArea.right, imageArea.top, body.right, imageArea.bottom);
		if (RectVisible(dc, &imageArea))
		{
			Gdiplus::Graphics graphics(dc);
			graphics.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
			if (graphics.DrawImage(cameraImage.get(), x, y, dw, dh) == Gdiplus::Ok &&
				imageNeedsPaint && IsWindowVisible(hwnd) && !IsIconic(hwnd))
			{
				imageNeedsPaint = false;
				paintedAt.push_back(GetTickCount64());
				++totalPainted;
			}
		}
	}
	else
	{
		ClearRegion(dc, body.left, body.top, body.right, body.bottom);
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, RGB(190, 190, 190));
		body.top = (body.top + body.bottom) / 2 - 10;
		DrawTextA(dc, activeConnection ? "等待摄像头画面" : "摄像头未开启",
			-1, &body, DT_CENTER | DT_SINGLELINE);
	}
	char label[256];
	_snprintf_s(label, _TRUNCATE, "状态: %s  %ux%u  显示 %d fps  已显示 %llu 帧",
		cameraStatus.c_str(), canPaint ? cameraImage->GetWidth() : 0,
		canPaint ? cameraImage->GetHeight() : 0, DisplayFps(), totalPainted);
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, RGB(0, 220, 120));
	bounds.top = body.bottom;
	ClearRegion(dc, bounds.left, bounds.top, bounds.right, bounds.bottom);
	DrawTextA(dc, label, -1, &bounds, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
}

LRESULT CALLBACK CameraProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch (message)
	{
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT:
	{
		PAINTSTRUCT paint;
		const HDC dc = BeginPaint(hwnd, &paint);
		PaintCamera(hwnd, dc);
		EndPaint(hwnd, &paint);
		return 0;
	}
	case WM_SIZE:
		InvalidateRect(hwnd, nullptr, FALSE);
		return 0;
	case kCameraUpdate:
		ConsumeCameraUpdate(hwnd);
		return 0;
	case WM_TIMER:
		if (wParam == kStatsTimer)
		{
			{
				auto& mailbox = Mailbox();
				const std::lock_guard guard(mailbox.lock);
				if (mailbox.disconnected || !mailbox.status.empty() || !mailbox.frame.empty())
					PostUpdate(mailbox);
			}
			const int fps = DisplayFps();
			if (fps != titleFps)
			{
				UpdateTitle();
				RECT footer{};
				GetClientRect(hwnd, &footer);
				footer.top = (std::max)(footer.top, footer.bottom - kStatusHeight);
				InvalidateRect(hwnd, &footer, FALSE);
			}
			return 0;
		}
		break;
	case WM_CLOSE:
		ExtCamStop(true);
		ShowWindow(hwnd, SW_HIDE);
		return 0;
	case WM_DESTROY:
	{
		KillTimer(hwnd, kStatsTimer);
		auto& mailbox = Mailbox();
		const std::lock_guard guard(mailbox.lock);
		mailbox.window = nullptr;
		mailbox.connection = 0;
		mailbox.posted = false;
		mailbox.frame.clear();
		mailbox.status.clear();
		cameraWindow = nullptr;
		break;
	}
	}
	return DefWindowProcA(hwnd, message, wParam, lParam);
}

bool MakeCameraWindow()
{
	if (cameraWindow) return true;
	if (!gdiplusToken)
	{
		Gdiplus::GdiplusStartupInput startup;
		if (Gdiplus::GdiplusStartup(&gdiplusToken, &startup, nullptr) != Gdiplus::Ok)
		{
			ConPrint("  摄像头: GDI+ 初始化失败");
			return false;
		}
	}
	WNDCLASSEXA type{};
	type.cbSize = sizeof(type);
	type.style = CS_HREDRAW | CS_VREDRAW;
	type.lpfnWndProc = CameraProc;
	type.hInstance = GetModuleHandleA(nullptr);
	type.hCursor = LoadCursor(nullptr, IDC_ARROW);
	type.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
	type.lpszClassName = kCameraClass;
	RegisterClassExA(&type);
	cameraWindow = CreateWindowExA(WS_EX_TOOLWINDOW, kCameraClass, "摄像头 - 未开始",
		WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 760, 580,
		nullptr, nullptr, type.hInstance, nullptr);
	if (!cameraWindow)
	{
		ConPrint("  摄像头: 创建窗口失败");
		return false;
	}
	SetTimer(cameraWindow, kStatsTimer, 250, nullptr);
	auto& mailbox = Mailbox();
	const std::lock_guard guard(mailbox.lock);
	mailbox.window = cameraWindow;
	return true;
}
}

void ExtCamReceive(const Packet* packet, ULONGLONG connection)
{
	if (packet->header.cmd == CMD_CAMERA_FRAME)
	{
		if (packet->header.body_len < static_cast<int>(sizeof(CameraFrameHead)) + 8) return;
		CameraFrameHead header;
		memcpy(&header, packet->body, sizeof(header));
		const char* jpeg = packet->body + sizeof(header);
		if (header.format != RC_CAM_FMT_JPEG ||
			header.bytes != packet->header.body_len - static_cast<int>(sizeof(header)) ||
			static_cast<unsigned char>(jpeg[0]) != 0xff || static_cast<unsigned char>(jpeg[1]) != 0xd8)
			return;
		auto& mailbox = Mailbox();
		const std::lock_guard guard(mailbox.lock);
		if (!mailbox.window || mailbox.connection != connection || ClientConnection() != connection)
			return;
		// Current agents acknowledge start before sending frames. Sequence 1 also
		// permits a legacy agent that sends the first frame without that reply.
		if (!mailbox.ready && header.seq != 1) return;
		mailbox.ready = true;
		mailbox.frame.assign(jpeg, jpeg + header.bytes);
		PostUpdate(mailbox);
		return;
	}

	if (packet->header.body_len <= 0) return;
	std::string status(packet->body, (std::min)(packet->header.body_len, 511));
	while (!status.empty() && (status.back() == '\r' || status.back() == '\n' || status.back() == '\0' || status.back() == ' '))
		status.pop_back();
	if (status.empty()) return;
	auto& mailbox = Mailbox();
	const std::lock_guard guard(mailbox.lock);
	if (!mailbox.window || mailbox.connection != connection || ClientConnection() != connection)
		return;
	if (IsCameraStarted(status))
		mailbox.ready = true;
	else if (IsCameraStopped(status))
	{
		// A prior worker also reports stopped after failed negotiation or a restart.
		if (!mailbox.ready) return;
		mailbox.ready = false;
	}
	else if (IsCameraError(status))
		mailbox.ready = false;
	if (mailbox.status.size() >= 16) mailbox.status.pop_front();
	mailbox.status.push_back(std::move(status));
	PostUpdate(mailbox);
}

void ExtCamConnectionChanged()
{
	auto& mailbox = Mailbox();
	const std::lock_guard guard(mailbox.lock);
	if (!mailbox.connection) return;
	mailbox.connection = 0;
	mailbox.ready = false;
	mailbox.disconnected = true;
	mailbox.frame.clear();
	mailbox.status.clear();
	PostUpdate(mailbox);
}

void ExtCamStop(bool notify)
{
	StopCamera(notify, "已停止");
}

void ExtCamPrintStatus()
{
	const bool current = activeConnection && activeConnection == ClientConnection();
	ConPrint("  摄像头: %s  %ux%u  显示 %d fps  已显示 %llu 帧",
		current || !activeConnection ? cameraStatus.c_str() : "连接已断开",
		current && cameraImage ? cameraImage->GetWidth() : 0,
		current && cameraImage ? cameraImage->GetHeight() : 0,
		current ? DisplayFps() : 0, current ? totalPainted : 0);
}

void ExtCamToggle(HWND owner)
{
	(void)owner;
	ULONGLONG connection;
	if (!g_connected || ClientSocket(&connection) == INVALID_SOCKET)
	{
		ConPrint("  摄像头: 未连接被控端");
		return;
	}
	if (!MakeCameraWindow()) return;
	if (activeConnection == connection)
	{
		ExtCamStop(true);
		ConPrint("  摄像头: 已停止(窗口保留, 再次点击可恢复)");
		return;
	}

	ResetDisplay();
	activeConnection = connection;
	fallbackTried = false;
	activeRequest = {RC_CAM_START, 0, g_cam_reqW, g_cam_reqH, g_cam_reqFps, g_cam_reqQ};
	ArmReceiver(connection);
	if (!SendCamera(activeRequest, connection))
	{
		StopCamera(false, "请求发送失败");
		ConPrint("  摄像头: 请求发送失败(连接是否已断?)");
		return;
	}

	char settings[96];
	if (activeRequest.width > 0 && activeRequest.height > 0)
		_snprintf_s(settings, _TRUNCATE, "%dx%d / 请求 %d fps / q%d", activeRequest.width,
			activeRequest.height, activeRequest.fps, activeRequest.quality);
	else
		_snprintf_s(settings, _TRUNCATE, "原生分辨率 / 请求 %d fps / q%d", activeRequest.fps, activeRequest.quality);
	cameraStatus = std::string("正在启动 ") + settings;
	ShowWindow(cameraWindow, SW_SHOW);
	SetForegroundWindow(cameraWindow);
	RefreshCamera();
	ConPrint("  摄像头: 已请求被控端开启(默认设备, %s)", settings);
}

void ExtAllowDropMessages(HWND h)
{
	if (h == NULL) return;
	typedef BOOL (WINAPI *PFN_CWMFE)(HWND, UINT, DWORD, PVOID);
	static PFN_CWMFE pFn = NULL;
	static bool asked = false;
	if (!asked)
	{
		asked = true;
		HMODULE u = GetModuleHandleA("user32.dll");
		if (u != NULL) pFn = (PFN_CWMFE)GetProcAddress(u, "ChangeWindowMessageFilterEx");
	}
	if (pFn == NULL) return;
	const DWORD ALLOW = 1;         /* MSGFLT_ALLOW */
	pFn(h, WM_DROPFILES, ALLOW, NULL);
	pFn(h, 0x0049, ALLOW, NULL);   /* WM_COPYGLOBALDATA: DragQueryFile 取数据需要 */
	pFn(h, WM_COPYDATA, ALLOW, NULL);
}
