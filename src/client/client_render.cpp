#include "client_shared.h"
#include "client_view_render.h"
#include <algorithm>

namespace
{
ULONGLONG imageConnection = 0; // 由 g_state_lock 保护。

void DrawIdleText(HDC dc, HWND hwnd, const wchar_t* value, RECT area, int pointSize, int weight,
	COLORREF color, UINT flags)
{
	const UINT dpi = GetDpiForWindow(hwnd);
	HFONT font = CreateFontW(-MulDiv(pointSize, dpi ? dpi : 96, 72), 0, 0, 0, weight, FALSE, FALSE,
		FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
		DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
	HGDIOBJ previous = SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
	SetTextColor(dc, color);
	DrawTextW(dc, value, -1, &area, flags | DT_CENTER | DT_NOPREFIX);
	SelectObject(dc, previous);
	if (font)
		DeleteObject(font);
}

void DrawIdleViewport(HWND hwnd, HDC dc)
{
	RECT area{};
	GetClientRect(hwnd, &area);
	HIGHCONTRASTW contrast{};
	contrast.cbSize = sizeof(contrast);
	const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
		(contrast.dwFlags & HCF_HIGHCONTRASTON);
	const int width = area.right, height = area.bottom;
	const COLORREF background = highContrast ? GetSysColor(COLOR_WINDOW) : RGB(15, 23, 42);
	const COLORREF cardColor = highContrast ? background : RGB(23, 36, 59);
	const COLORREF foreground = highContrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(242, 247, 255);
	const COLORREF secondary = highContrast ? foreground : RGB(184, 203, 228);
	const COLORREF accent = highContrast ? foreground : RGB(118, 185, 255);
	const HBRUSH brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
	SetDCBrushColor(dc, background);
	FillRect(dc, &area, brush);
	if (width < 160 || height < 98)
		return;

	const int cardWidth = (std::min)(520, width - 36);
	const int cardHeight = (std::min)(180, height - 22);
	const int left = (width - cardWidth) / 2;
	const int top = (height - cardHeight) / 2;
	const HGDIOBJ previousBrush = SelectObject(dc, brush);
	const HGDIOBJ previousPen = SelectObject(dc, GetStockObject(DC_PEN));
	SetDCBrushColor(dc, cardColor);
	SetDCPenColor(dc, highContrast ? foreground : RGB(48, 67, 95));
	RoundRect(dc, left, top, left + cardWidth, top + cardHeight, 20, 20);
	SelectObject(dc, previousPen);
	SelectObject(dc, previousBrush);

	const int previousMode = SetBkMode(dc, TRANSPARENT);
	const bool connected = g_connected != 0;
	const bool connecting = !connected && ClientConnectionPending();
	const int titleY = top + (cardHeight >= 150 ? 55 : 25);
	if (cardHeight >= 150)
		DrawIdleText(dc, hwnd, connected ? L"连接已建立" : L"远程控制",
			{left + 12, top + 22, left + cardWidth - 12, top + 45}, 10, FW_SEMIBOLD, accent, DT_SINGLELINE);
	DrawIdleText(dc, hwnd, connected ? L"正在接收画面" : connecting ? L"正在连接被控端" : L"等待连接被控端",
		{left + 12, titleY, left + cardWidth - 12, titleY + 38},
		cardWidth >= 300 ? 20 : 13, FW_SEMIBOLD, foreground, DT_SINGLELINE | DT_END_ELLIPSIS);
	if (cardHeight >= 118)
		DrawIdleText(dc, hwnd, connected ? L"第一帧到达后会自动显示远程桌面。"
			: connecting ? L"连接建立后会自动请求画面。" : L"填写上方地址和端口，点击连接或按回车。",
			{left + 22, titleY + 42, left + cardWidth - 22, top + cardHeight - 12},
			11, FW_NORMAL, secondary, DT_WORDBREAK);
	SetBkMode(dc, previousMode);
}
}

bool ViewHasCurrentFrame()
{
	return g_connected && !g_image.IsNull() && imageConnection == ClientConnection();
}

/* 等比缩放后的目标矩形(居中放置，多出的边走黑) */
void CalcDstRect(int cw, int ch, int iw, int ih, RECT& d)
{
	const LONG fit = InterlockedCompareExchange(&g_view_fit, 0, 0);
	int dw = cw, dh = ch;
	if (fit == 1)
	{
		dw = cw;
		dh = ch;                       /* 铺满: 拉伸到整个窗口, 不再留黑边 */
	}
	else if (fit == 2 && iw > 0 && ih > 0)
	{
		const LONG zoom = InterlockedCompareExchange(&g_view_zoom, 0, 0);
		dw = (int)((long long)iw * (zoom > 0 ? zoom : 100) / 100);
		dh = (int)((long long)ih * (zoom > 0 ? zoom : 100) / 100);
	}
	else if (iw > 0 && ih > 0)
	{
		if ((long long)cw * ih > (long long)ch * iw)
			dw = (int)((long long)ch * iw / ih);
		else
			dh = (int)((long long)cw * ih / iw);
	}
	if (fit != 2)
	{
		if (dw > cw) dw = cw;
		if (dh > ch) dh = ch;
	}
	if (dw < 1) dw = 1;
	if (dh < 1) dh = 1;
	d.left = (cw - dw) / 2;
	d.top = (ch - dh) / 2;
	d.right = d.left + dw;
	d.bottom = d.top + dh;
}

/* 释放后台缓冲 */
void CacheFree()
{
	if (g_cacheDC != NULL)
	{
		if (g_cacheOld != NULL) { SelectObject(g_cacheDC, g_cacheOld); g_cacheOld = NULL; }
		DeleteDC(g_cacheDC);
		g_cacheDC = NULL;
	}
	if (g_cacheBmp != NULL) { DeleteObject(g_cacheBmp); g_cacheBmp = NULL; }
	g_cacheW = g_cacheH = 0;
}

/* 保证后台缓冲与客户区同尺寸(变化时重建并涂黑) */
static bool CacheEnsure(int cw, int ch)
{
	if (g_cacheDC != NULL && g_cacheW == cw && g_cacheH == ch)
		return true;
	CacheFree();
	g_cacheDC = CreateCompatibleDC(NULL);
	if (g_cacheDC == NULL)
		return false;
	BITMAPINFO bi;
	memset(&bi, 0, sizeof(bi));
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = cw;
	bi.bmiHeader.biHeight = -ch;
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	void* bits = NULL;
	g_cacheBmp = CreateDIBSection(g_cacheDC, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
	if (g_cacheBmp == NULL)
	{
		DeleteDC(g_cacheDC);
		g_cacheDC = NULL;
		return false;
	}
	g_cacheOld = SelectObject(g_cacheDC, g_cacheBmp);
	g_cacheW = cw;
	g_cacheH = ch;
	RECT rc = { 0, 0, cw, ch };
	FillRect(g_cacheDC, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
	return true;
}

/* 把源图上的一个矩形区域缩放后画进后台缓冲(增量刷新用，代价与区域大小成正比) */
static void CacheRenderRegion(int sx, int sy, int sw, int sh)
{
	if (g_image.IsNull() || g_view == NULL || sw <= 0 || sh <= 0)
		return;
	RECT cr;
	GetClientRect(g_view, &cr);
	const int cw = cr.right, ch = cr.bottom;
	if (cw <= 0 || ch <= 0 || !CacheEnsure(cw, ch))
		return;

	const int iw = g_image.GetWidth(), ih = g_image.GetHeight();
	if (iw <= 0 || ih <= 0)
		return;
	RECT d;
	CalcDstRect(cw, ch, iw, ih, d);
	const int dw = d.right - d.left, dh = d.bottom - d.top;

	int dx0 = d.left + (int)((long long)sx * dw / iw);
	int dy0 = d.top  + (int)((long long)sy * dh / ih);
	int dx1 = d.left + (int)(((long long)(sx + sw) * dw + iw - 1) / iw);
	int dy1 = d.top  + (int)(((long long)(sy + sh) * dh + ih - 1) / ih);
	if (dx1 <= dx0) dx1 = dx0 + 1;
	if (dy1 <= dy0) dy1 = dy0 + 1;
	if (dx0 < 0) dx0 = 0;
	if (dy0 < 0) dy0 = 0;
	if (dx1 > cw) dx1 = cw;
	if (dy1 > ch) dy1 = ch;

	HDC sdc = g_image.GetDC();
	SetStretchBltMode(g_cacheDC, HALFTONE);
	StretchBlt(g_cacheDC, dx0, dy0, dx1 - dx0, dy1 - dy0, sdc, sx, sy, sw, sh, SRCCOPY);
	g_image.ReleaseDC();

	/* 图像两侧的黑边(不同宽高比)也要刷一次，避免残影 */
	RECT rc = { 0, 0, cw, ch };
	if (d.left > 0) { RECT l = { 0, 0, d.left, ch };           FillRect(g_cacheDC, &l, (HBRUSH)GetStockObject(BLACK_BRUSH)); }
	if (d.right < cw) { RECT r = { d.right, 0, cw, ch };       FillRect(g_cacheDC, &r, (HBRUSH)GetStockObject(BLACK_BRUSH)); }
	if (d.top > 0) { RECT u = { d.left, 0, d.right, d.top };   FillRect(g_cacheDC, &u, (HBRUSH)GetStockObject(BLACK_BRUSH)); }
	if (d.bottom < ch) { RECT b = { d.left, d.bottom, d.right, ch }; FillRect(g_cacheDC, &b, (HBRUSH)GetStockObject(BLACK_BRUSH)); }
	(void)rc;
}

/* 整图重画进后台缓冲 */
static void CacheRenderFull()
{
	if (g_image.IsNull())
		return;
	CacheRenderRegion(0, 0, g_image.GetWidth(), g_image.GetHeight());
}

/* 源图区域 → 客户区坐标(用于只重画变化的那一块) */
static bool CacheMapSrcToClient(int sx, int sy, int sw, int sh, RECT& out)
{
	if (g_view == NULL || g_image.IsNull())
		return false;
	RECT cr;
	GetClientRect(g_view, &cr);
	const int cw = cr.right, ch = cr.bottom;
	const int iw = g_image.GetWidth(), ih = g_image.GetHeight();
	if (cw <= 0 || ch <= 0 || iw <= 0 || ih <= 0)
		return false;
	RECT d;
	CalcDstRect(cw, ch, iw, ih, d);
	const int dw = d.right - d.left, dh = d.bottom - d.top;
	out.left   = d.left + (int)((long long)sx * dw / iw);
	out.top    = d.top  + (int)((long long)sy * dh / ih);
	out.right  = d.left + (int)(((long long)(sx + sw) * dw + iw - 1) / iw);
	out.bottom = d.top  + (int)(((long long)(sy + sh) * dh + ih - 1) / ih);
	if (out.right  <= out.left) out.right  = out.left + 1;
	if (out.bottom <= out.top)  out.bottom = out.top + 1;
	if (out.left < 0) out.left = 0;
	if (out.top < 0) out.top = 0;
	if (out.right > cw) out.right = cw;
	if (out.bottom > ch) out.bottom = ch;
	return true;
}

void HandleScreenPacket(Packet* p, ULONGLONG connection)
{
	if (connection != ClientConnection() || p->header.body_len < (int)sizeof(ScreenFrameHead))
		return;
	ScreenFrameHead head;
	memcpy(&head, p->body, sizeof(head));
	const char* data = p->body + sizeof(head);
	const int dataLen = p->header.body_len - (int)sizeof(head);

	/* 统计学：帧率 / 码率 / 往返延迟 */
	InterlockedExchange(&g_frame_pending, 0);
	if (g_frame_evt != NULL)
		SetEvent(g_frame_evt);
	InterlockedIncrement(&g_stat_frames);
	InterlockedExchangeAdd(&g_stat_bytes, dataLen > 0 ? dataLen : 0);
	if (g_last_req_tick != 0)
		g_last_rtt = (LONG)(GetTickCount64() - g_last_req_tick);

	if (head.w <= 0 || head.h <= 0 || dataLen <= 0)
		return;                         /* 无变化帧：什么都不用画 */
	constexpr long long maxCanvasPixels = 64LL * 1024 * 1024;
	if (head.x < 0 || head.y < 0 || head.full_w < head.w || head.full_h < head.h ||
		head.x > head.full_w - head.w || head.y > head.full_h - head.h ||
		static_cast<long long>(head.full_w) * head.full_h > maxCanvasPixels)
		return;

	CImage region;
	HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)dataLen);
	if (hMem == NULL)
		return;
	void* dst = GlobalLock(hMem);
	if (dst == NULL)
	{
		GlobalFree(hMem);
		return;
	}
	memcpy(dst, data, (size_t)dataLen);
	GlobalUnlock(hMem);

	IStream* pStream = NULL;
	bool ok = false;
	if (CreateStreamOnHGlobal(hMem, FALSE, &pStream) == S_OK)
	{
		if (SUCCEEDED(region.Load(pStream)))
			ok = true;
		pStream->Release();
	}
	GlobalFree(hMem);
	if (!ok || region.IsNull() || region.GetWidth() != head.w || region.GetHeight() != head.h)
		return;

	EnterCriticalSection(&g_state_lock);
	if (connection != ClientConnection())
	{
		LeaveCriticalSection(&g_state_lock);
		return;
	}
	const bool newSession = imageConnection != connection;
	const bool needNew = newSession || g_image.IsNull() || g_image.GetWidth() != head.full_w ||
		g_image.GetHeight() != head.full_h;
	if (needNew)
	{
		if (head.x != 0 || head.y != 0 || head.w != head.full_w || head.h != head.full_h)
		{
			InterlockedExchange(&g_need_full, 1);
			LeaveCriticalSection(&g_state_lock);
			return;
		}
		if (!g_image.IsNull())
			g_image.Destroy();
		g_image.Create(head.full_w, head.full_h, 32);
		if (!g_image.IsNull())
		{
			imageConnection = connection;
			if (newSession)
				g_locate_on = false;
		}
	}
	bool fullRendered = false;
	if (!g_image.IsNull())
	{
		HDC sdc = region.GetDC();
		HDC ddc = g_image.GetDC();
		if (sdc != NULL && ddc != NULL)
			BitBlt(ddc, head.x, head.y, head.w, head.h, sdc, 0, 0, SRCCOPY);
		if (ddc != NULL) g_image.ReleaseDC();
		if (sdc != NULL) region.ReleaseDC();

		if ((head.flags & RC_FR_FULL) || needNew)
		{
			CacheRenderFull();
			InterlockedExchange(&g_need_full_render, 0);    /* 整帧已到, 恢复正常局部刷新 */
			fullRendered = true;
		}
		else if (InterlockedCompareExchange(&g_need_full_render, 1, 1) != 0)
		{
			CacheRenderFull();                              /* 尺寸刚变: 局部帧也整屏重建 */
			fullRendered = true;
		}
		else
			CacheRenderRegion(head.x, head.y, head.w, head.h);
	}
	RECT dirty{};
	const HWND view = g_view;
	const bool partial = !fullRendered && CacheMapSrcToClient(head.x, head.y, head.w, head.h, dirty);
	LeaveCriticalSection(&g_state_lock);
	if (view != NULL)
		InvalidateRect(view, partial ? &dirty : NULL, FALSE);
}

/* ---------------- 视图上的定位十字 ---------------- */
static void ExtDrawMarker(HWND hwnd, HDC hdc)
{
	if (!g_locate_on || g_locate_sw <= 0 || g_locate_sh <= 0 || g_image.IsNull())
		return;
	RECT rc;
	GetClientRect(hwnd, &rc);
	int dw = rc.right - rc.left;
	int dh = rc.bottom - rc.top;
	if (dw <= 0 || dh <= 0)
		return;

	RECT destination;
	CalcDstRect(dw, dh, g_image.GetWidth(), g_image.GetHeight(), destination);
	const int x = destination.left + MulDiv(g_locate_x, destination.right - destination.left, g_locate_sw);
	const int y = destination.top + MulDiv(g_locate_y, destination.bottom - destination.top, g_locate_sh);

	HPEN pen = CreatePen(PS_SOLID, 2, RGB(255, 0, 0));
	if (pen == NULL)
		return;
	HPEN old = (HPEN)SelectObject(hdc, pen);
	MoveToEx(hdc, x - 30, y, NULL);
	LineTo(hdc, x + 30, y);
	MoveToEx(hdc, x, y - 30, NULL);
	LineTo(hdc, x, y + 30);
	SelectObject(hdc, old);
	DeleteObject(pen);

	Ellipse(hdc, x - 6, y - 6, x + 6, y + 6);
	SetBkMode(hdc, TRANSPARENT);
	SetTextColor(hdc, RGB(255, 0, 0));
	char lab[96];
	_snprintf_s(lab, _TRUNCATE, "(%d, %d)", g_locate_x, g_locate_y);
	TextOutA(hdc, x + 10, y + 8, lab, (int)strlen(lab));
}


void ViewResizeCache()
{
	EnterCriticalSection(&g_state_lock);
	CacheFree();
	if (ViewHasCurrentFrame())
		CacheRenderFull();
	LeaveCriticalSection(&g_state_lock);
}

static void DrawRemoteView(HWND hwnd, HDC dc, const RECT& dirty)
{
	EnterCriticalSection(&g_state_lock);
	const bool hasFrame = ViewHasCurrentFrame() && g_cacheDC != NULL;
	if (hasFrame)
	{
		const int w = dirty.right - dirty.left;
		const int h = dirty.bottom - dirty.top;
		if (w > 0 && h > 0)
			BitBlt(dc, dirty.left, dirty.top, w, h, g_cacheDC, dirty.left, dirty.top, SRCCOPY);
		ExtDrawMarker(hwnd, dc);
	}
	LeaveCriticalSection(&g_state_lock);
	if (!hasFrame)
		DrawIdleViewport(hwnd, dc);
}

void PaintRemoteView(HWND hwnd)
{
	PAINTSTRUCT ps{};
	HDC hdc = BeginPaint(hwnd, &ps);
	if (hdc)
		DrawRemoteView(hwnd, hdc, ps.rcPaint);
	EndPaint(hwnd, &ps);
}

void PrintRemoteView(HWND hwnd, HDC dc)
{
	RECT area{};
	if (dc && GetClientRect(hwnd, &area))
		DrawRemoteView(hwnd, dc, area);
}
