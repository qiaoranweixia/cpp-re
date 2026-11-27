#include "client_shared.h"
#include "client_ui_internal.h"
#include "client_view_render.h"
#include <objidl.h>
#include <gdiplus.h>

#pragma comment(lib, "gdiplus.lib")

namespace
{
LONG_PTR windowStyleBeforeFullscreen = 0;

bool FindImageEncoder(const wchar_t* mime, CLSID& clsid)
{
	UINT count = 0, bytes = 0;
	if (Gdiplus::GetImageEncodersSize(&count, &bytes) != Gdiplus::Ok || bytes == 0)
		return false;
	auto* encoders = static_cast<Gdiplus::ImageCodecInfo*>(malloc(bytes));
	if (!encoders)
		return false;

	bool found = false;
	if (Gdiplus::GetImageEncoders(count, bytes, encoders) == Gdiplus::Ok)
	{
		for (UINT i = 0; i < count; ++i)
		{
			if (wcscmp(encoders[i].MimeType, mime) != 0)
				continue;
			clsid = encoders[i].Clsid;
			found = true;
			break;
		}
	}
	free(encoders);
	return found;
}

void RestoreWindowPresentation(HWND hwnd)
{
	InterlockedExchange(&g_fullscreen, 0);
	SetWindowLongPtrA(hwnd, GWL_STYLE, windowStyleBeforeFullscreen);
	SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
		SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
	SetWindowPlacement(hwnd, &g_fs_wp);
	for (int i = 0; i < g_fs_count; ++i)
		ShowWindow(g_fs_saved[i], SW_SHOW);
	g_fs_count = 0;

	ExtRefreshPanelVisibility(hwnd);
	Layout(hwnd);
	ExtLayout(hwnd);
}
}

std::string ExtSaveShot(const std::string& pathIn)
{
	std::string path = ExtTrim(pathIn);
	if (path.empty())
	{
		SYSTEMTIME time;
		GetLocalTime(&time);
		char name[160];
		_snprintf_s(name, _TRUNCATE, "\\rc_shot_%04d%02d%02d_%02d%02d%02d.jpg",
			time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
		path = ExtExeDir() + name;
	}

	EnterCriticalSection(&g_state_lock);
	const bool hasImage = ViewHasCurrentFrame();
	const HBITMAP copy = hasImage
		? static_cast<HBITMAP>(CopyImage(static_cast<HBITMAP>(g_image), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION))
		: nullptr;
	LeaveCriticalSection(&g_state_lock);

	if (!copy)
	{
		ConPrint(hasImage ? "  截图失败: 无法复制当前画面" : "  截图失败: 还没有画面(请先等待第一帧)");
		return {};
	}
	CImage snapshot;
	snapshot.Attach(copy);

	const auto dot = path.find_last_of('.');
	const bool png = dot != std::string::npos && ExtLower(path.substr(dot + 1)) == "png";
	CLSID encoder;
	Gdiplus::Bitmap bitmap(copy, nullptr);
	if (!FindImageEncoder(png ? L"image/png" : L"image/jpeg", encoder) ||
		bitmap.Save(ExtA2W(path).c_str(), &encoder, nullptr) != Gdiplus::Ok)
	{
		ConPrint("  截图无法保存到: %s", path.c_str());
		return {};
	}

	ConPrint("  已保存截图: %s", path.c_str());
	LogLine("截图已保存: %s", path.c_str());
	return path;
}

void ViewNotifyResize()
{
	InterlockedExchange(&g_need_full_render, 1);
	if (g_view != NULL)
	{
		InvalidateRect(g_view, NULL, TRUE);
		UpdateWindow(g_view);
	}
}

static void ExtUpdateViewModeText(HWND hwnd)
{
	const LONG fit = InterlockedCompareExchange(&g_view_fit, 0, 0);
	const LONG zoom = InterlockedCompareExchange(&g_view_zoom, 0, 0);
	char t[96];
	if (fit == 1)
		_snprintf_s(t, _TRUNCATE, "画面  ·  铺满窗口");
	else if (fit == 2)
		_snprintf_s(t, _TRUNCATE, "画面  ·  缩放 %d%%", (int)zoom);
	else
		_snprintf_s(t, _TRUNCATE, "画面  ·  等比适应");
	SetWindowTextA(GetDlgItem(hwnd, IDC_LBL_VIEWMODE), t);
}

/* mode: -1=只调百分比  0=适应  1=铺满  2=手动百分比 */
void ExtSetFitMode(HWND hwnd, LONG mode, int zoomDelta)
{
	char t[96];
	if (zoomDelta != 0)
	{
		LONG z = InterlockedCompareExchange(&g_view_zoom, 0, 0) + zoomDelta;
		if (z < 20) z = 20;
		if (z > 400) z = 400;
		InterlockedExchange(&g_view_zoom, z);
		InterlockedExchange(&g_view_fit, 2);
		_snprintf_s(t, _TRUNCATE, "  画面缩放: %d%%", (int)z);
	}
	else
	{
		if (mode >= 0)
			InterlockedExchange(&g_view_fit, mode);
		if (mode == 2)
			InterlockedExchange(&g_view_zoom, 100);
		const LONG fit = InterlockedCompareExchange(&g_view_fit, 0, 0);
		if (fit == 1)
			_snprintf_s(t, _TRUNCATE, "  画面铺展: 铺满窗口(拉伸, 无黑边)");
		else if (fit == 2)
			_snprintf_s(t, _TRUNCATE, "  画面铺展: 原始尺寸 1:1");
		else
			_snprintf_s(t, _TRUNCATE, "  画面铺展: 适应窗口(等比, 保留黑边)");
	}
	ExtUpdateViewModeText(hwnd);
	ViewNotifyResize();
	ConPrint("%s", t);
}

void ExtSetFullScreen(HWND hwnd, bool on)
{
	if (!hwnd || on == (InterlockedCompareExchange(&g_fullscreen, 0, 0) != 0))
		return;

	if (on)
	{
		WINDOWPLACEMENT placement = {};
		placement.length = sizeof(placement);
		MONITORINFO monitor = {};
		monitor.cbSize = sizeof(monitor);
		if (!GetWindowPlacement(hwnd, &placement) ||
			!GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
			return;

		const LONG_PTR style = GetWindowLongPtrA(hwnd, GWL_STYLE);
		SetLastError(NO_ERROR);
		const LONG_PTR previousStyle = SetWindowLongPtrA(hwnd, GWL_STYLE,
			(style & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) | WS_POPUP);
		if (!previousStyle && GetLastError() != NO_ERROR)
			return;

		windowStyleBeforeFullscreen = previousStyle;
		g_fs_wp = placement;
		g_fs_count = 0;
		InterlockedExchange(&g_fullscreen, 1);
		for (HWND child = GetWindow(hwnd, GW_CHILD);
			child && g_fs_count < RC_FS_MAXWND; child = GetWindow(child, GW_HWNDNEXT))
		{
			if (child != g_view && (GetWindowLongPtrA(child, GWL_STYLE) & WS_VISIBLE) != 0)
			{
				g_fs_saved[g_fs_count++] = child;
				ShowWindow(child, SW_HIDE);
			}
		}
		const RECT& bounds = monitor.rcMonitor;
		if (!SetWindowPos(hwnd, HWND_TOP, bounds.left, bounds.top,
			bounds.right - bounds.left, bounds.bottom - bounds.top,
			SWP_FRAMECHANGED | SWP_SHOWWINDOW))
		{
			RestoreWindowPresentation(hwnd);
			return;
		}

		Layout(hwnd);
		SetFocus(g_view);
		ConPrint("  已进入全屏模式 (按 Esc 退出，Ctrl+Alt+F11 切换)");
	}
	else
	{
		RestoreWindowPresentation(hwnd);
		ConPrint("  已退出全屏模式");
	}
	ViewNotifyResize();
}

namespace
{
void SetTextIfChanged(HWND window, const char* text)
{
	if (!window)
		return;
	char previous[320] = {};
	GetWindowTextA(window, previous, sizeof(previous));
	if (strcmp(previous, text) != 0)
		SetWindowTextA(window, text);
}
}

void UpdateStatusBar(HWND hwnd)
{
	const bool connected = InterlockedCompareExchange(&g_connected, 0, 0) != 0;
	const bool connecting = !connected && ClientConnectionPending();
	char details[320] = {};
	char title[128] = "RemoteControl 控制端";
	if (connected)
	{
		int width = 0, height = 0;
		EnterCriticalSection(&g_state_lock);
		if (ViewHasCurrentFrame())
		{
			width = g_image.GetWidth();
			height = g_image.GetHeight();
		}
		LeaveCriticalSection(&g_state_lock);

		_snprintf_s(title, _TRUNCATE, "RemoteControl  ·  %s:%d", g_ip, g_port);
		if (width > 0 && height > 0)
		{
			_snprintf_s(details, _TRUNCATE, "%s:%d   |   延迟 %d ms   |   %d.%d fps   |   %d KB/s   |   %d×%d  %s",
				g_ip, g_port, g_last_rtt, g_stat_fps_x10 / 10, g_stat_fps_x10 % 10,
				g_stat_kbps, width, height, g_encoder == RC_ENC_JPEG ? "JPEG" : "PNG");
		}
		else
			_snprintf_s(details, _TRUNCATE, "%s:%d   |   正在等待首帧画面", g_ip, g_port);
	}
	else if (connecting)
		strcpy_s(details, "正在建立连接，可选择断开取消");
	else
		strcpy_s(details, "填写远程地址和端口，然后选择连接");

	SetTextIfChanged(GetDlgItem(hwnd, IDC_UI_CONNECTION_STATE), connected ? "已连接" : connecting ? "连接中" : "未连接");
	SetTextIfChanged(GetDlgItem(hwnd, IDC_STATIC_STATUS), details);
	SetTextIfChanged(hwnd, title);
	EnableWindow(GetDlgItem(hwnd, IDC_BTN_CONNECT), !connected && !connecting);
	EnableWindow(GetDlgItem(hwnd, IDC_BTN_DISCONNECT), connected || connecting);
}
