#include "client_shared.h"
#include "client_ui_internal.h"
#include <algorithm>
#include <commctrl.h>

namespace
{
constexpr int kMargin = 14;
constexpr int kGap = 6;
constexpr int kHeaderHeight = 86;
constexpr int kFooterHeight = 30;
constexpr int kPanelInset = 10;
constexpr int kTabHeight = 34;

struct Chrome
{
	RECT header;
	RECT viewport;
	RECT panel;
	RECT footer;
};

Chrome MeasureChrome(const RECT& client)
{
	Chrome chrome = {};
	chrome.header = { 0, 0, client.right, kHeaderHeight };
	chrome.footer = { 0, (std::max)(0L, client.bottom - kFooterHeight), client.right, client.bottom };
	chrome.viewport = { kMargin, kHeaderHeight + 10, client.right - kMargin, chrome.footer.top - 10 };
	if (!InterlockedCompareExchange(&g_panel_collapsed, 0, 0))
	{
		const int panelWidth = std::clamp(static_cast<int>(client.right) * 34 / 100, 328, 452);
		chrome.panel = chrome.viewport;
		chrome.panel.left = (std::max)(chrome.panel.right - panelWidth, chrome.viewport.left);
		chrome.viewport.right = chrome.panel.left - 10;
	}
	return chrome;
}

void MoveControl(HWND hwnd, int id, int x, int y, int width, int height)
{
	if (HWND control = GetDlgItem(hwnd, id))
		MoveWindow(control, x, y, (std::max)(width, 0), (std::max)(height, 0), TRUE);
}

void MoveButtonRow(HWND hwnd, const int* ids, int count, int x, int y, int width, int height)
{
	const int cell = ((std::max)(width, 0) + kGap) / count;
	for (int i = 0; i < count; ++i)
		MoveControl(hwnd, ids[i], x + i * cell, y,
			i == count - 1 ? width - i * cell : cell - kGap, height);
}

void LayoutHeader(HWND hwnd, int width)
{
	constexpr int panelButtonWidth = 104;
	constexpr int badgeWidth = 100;
	const int panelButtonX = width - kMargin - panelButtonWidth;
	const int badgeX = panelButtonX - 10 - badgeWidth;
	const int hostX = kMargin + 76;
	const int hostWidth = std::clamp(badgeX - hostX - 278, 136, 320);
	MoveControl(hwnd, IDC_UI_HOST_LABEL, kMargin, 10, 72, 28);
	MoveControl(hwnd, IDC_EDIT_IP, hostX, 10, hostWidth, 28);
	const int portLabelX = hostX + hostWidth + 12;
	MoveControl(hwnd, IDC_UI_PORT_LABEL, portLabelX, 10, 34, 28);
	MoveControl(hwnd, IDC_EDIT_PORT, portLabelX + 34, 10, 62, 28);
	const int connectX = portLabelX + 104;
	MoveControl(hwnd, IDC_BTN_CONNECT, connectX, 10, 76, 28);
	MoveControl(hwnd, IDC_BTN_DISCONNECT, connectX + 82, 10, 70, 28);
	MoveControl(hwnd, IDC_UI_CONNECTION_STATE, badgeX, 10, badgeWidth, 28);
	MoveControl(hwnd, IDC_BTN_PANEL, panelButtonX, 10, panelButtonWidth, 28);

	MoveControl(hwnd, IDC_UI_FPS_LABEL, kMargin, 48, 36, 28);
	MoveControl(hwnd, IDC_COMBO_FPS, kMargin + 40, 49, 56, 180);
	MoveControl(hwnd, IDC_UI_ENCODER_LABEL, kMargin + 106, 48, 36, 28);
	MoveControl(hwnd, IDC_COMBO_ENC, kMargin + 146, 49, 68, 180);
	MoveControl(hwnd, IDC_UI_QUALITY_LABEL, kMargin + 224, 48, 36, 28);
	MoveControl(hwnd, IDC_COMBO_Q, kMargin + 264, 49, 60, 180);

	constexpr int shortcuts[] = { IDC_BTN_SNAP, IDC_BTN_LOCATE, IDC_BTN_CLIPGET, IDC_BTN_SYSINFO, IDC_BTN_CAM };
	constexpr int shortcutWidths[] = { 62, 76, 72, 78, 68 };
	int x = width - kMargin;
	for (int i = _countof(shortcuts) - 1; i >= 0; --i)
	{
		x -= shortcutWidths[i];
		MoveControl(hwnd, shortcuts[i], x, 48, shortcutWidths[i], 28);
		x -= kGap;
	}
}

void LayoutConsolePage(HWND hwnd, int x, int y, int width, int height)
{
	const int inputY = y + height - 64;
	MoveControl(hwnd, IDC_CMD_OUT, x, y, width, inputY - y - kGap);
	MoveControl(hwnd, IDC_CMD_IN, x, inputY, width - 142, 28);
	MoveControl(hwnd, IDC_BTN_RUN, x + width - 136, inputY, 64, 28);
	MoveControl(hwnd, IDC_BTN_CLEAR, x + width - 66, inputY, 66, 28);
	MoveControl(hwnd, IDC_BTN_HELP, x, inputY + 34, 64, 26);
	MoveControl(hwnd, IDC_CMD_TIP, x + 72, inputY + 36, width - 72, 22);
}

void LayoutRecordPage(HWND hwnd, int x, int y, int width, int height)
{
	MoveControl(hwnd, IDC_REC_LBL, x, y, 82, 28);
	MoveControl(hwnd, IDC_EDIT_RECSEC, x + 86, y, 50, 28);
	MoveControl(hwnd, IDC_CHK_MOUSE, x + 146, y, 62, 28);
	MoveControl(hwnd, IDC_CHK_KEY, x + 214, y, 62, 28);

	constexpr int actions[] = { IDC_BTN_RECSTART, IDC_BTN_RECSTOP, IDC_BTN_RECPLAY, IDC_BTN_RECSAVE };
	MoveButtonRow(hwnd, actions, _countof(actions), x, y + 34, width, 28);
	const int half = (width - kGap) / 2;
	MoveControl(hwnd, IDC_REC_LBL2, x, y + 68, 40, 28);
	MoveControl(hwnd, IDC_COMBO_RECSRC, x + 42, y + 69, half - 42, 180);
	MoveControl(hwnd, IDC_REC_LBL3, x + half + kGap, y + 68, 40, 28);
	MoveControl(hwnd, IDC_COMBO_RECDST, x + half + kGap + 42, y + 69, width - half - kGap - 42, 180);

	MoveControl(hwnd, IDC_BTN_RECCLEAR, x, y + 102, 64, 26);
	MoveControl(hwnd, IDC_REC_STATUS, x + 72, y + 102, width - 72, 26);
	MoveControl(hwnd, IDC_EDIT_RECOUT, x, y + 134, width, height - 160);
	MoveControl(hwnd, IDC_REC_TIP, x, y + height - 22, width, 22);
}

void LayoutToolPage(HWND hwnd, int x, int y, int width, int height)
{
	constexpr int quickActions[] = { IDC_BTN_SNAPSAVE, IDC_BTN_TOOLLOCATE, IDC_BTN_TOOLSYSINFO };
	constexpr int tools[] = { IDC_BTN_TOOLCLIPGET, IDC_BTN_CLIPCLR, IDC_BTN_GENAPK };
	MoveButtonRow(hwnd, quickActions, _countof(quickActions), x, y, width, 26);
	MoveButtonRow(hwnd, tools, _countof(tools), x, y + 30, width, 26);

	const int audioButtonWidth = std::clamp(width * 4 / 10, 122, 162);
	const int audioSliderX = x + audioButtonWidth + kGap;
	const int audioSliderWidth = width - audioButtonWidth - kGap;
	MoveControl(hwnd, IDC_AUD_STATUS, x, y + 62, width, 18);
	MoveControl(hwnd, IDC_BTN_AUDSYS, x, y + 82, audioButtonWidth, 24);
	MoveControl(hwnd, IDC_SLD_AUDSYS, audioSliderX, y + 82, audioSliderWidth, 24);
	MoveControl(hwnd, IDC_BTN_AUDMIC, x, y + 109, audioButtonWidth, 24);
	MoveControl(hwnd, IDC_SLD_AUDMIC, audioSliderX, y + 109, audioSliderWidth, 24);

	const int clipHeight = std::clamp(height - 346, 36, 64);
	MoveControl(hwnd, IDC_CLIP_LBL, x, y + 141, width, 18);
	MoveControl(hwnd, IDC_EDIT_CLIPTXT, x, y + 161, width, clipHeight);
	const int clipActionsY = y + 166 + clipHeight;
	MoveControl(hwnd, IDC_BTN_CLIPSET, x, clipActionsY, 132, 26);
	MoveControl(hwnd, IDC_CHK_CLIPSYNC, x + 142, clipActionsY, width - 142, 26);

	const int viewY = clipActionsY + 33;
	MoveControl(hwnd, IDC_LBL_VIEWMODE, x, viewY, width, 18);
	constexpr int viewActions[] = { IDC_BTN_FITADAPT, IDC_BTN_FITFILL, IDC_BTN_FULLSCREEN };
	constexpr int zoomActions[] = { IDC_BTN_ZOOMOUT, IDC_BTN_ZOOM100, IDC_BTN_ZOOMIN };
	MoveButtonRow(hwnd, viewActions, _countof(viewActions), x, viewY + 20, width, 25);
	MoveButtonRow(hwnd, zoomActions, _countof(zoomActions), x, viewY + 49, width, 25);

	const int outputY = viewY + 80;
	const int tipY = y + height - 20;
	MoveControl(hwnd, IDC_TOOL_OUT, x, outputY, width, tipY - outputY - 4);
	MoveControl(hwnd, IDC_TOOL_TIP, x, tipY, width, 20);
}

void LayoutFilesPage(HWND hwnd, int x, int y, int width, int height)
{
	constexpr int labelWidth = 40;
	constexpr int refreshWidth = 66;
	MoveControl(hwnd, IDC_LBL_PATH, x, y, labelWidth, 28);
	MoveControl(hwnd, IDC_EDIT_PATH, x + labelWidth, y, width - labelWidth - refreshWidth - kGap, 28);
	MoveControl(hwnd, IDC_BTN_REFRESH, x + width - refreshWidth, y, refreshWidth, 28);

	constexpr int transferActions[] = { IDC_BTN_UP, IDC_BTN_DOWNLOAD, IDC_BTN_UPLOAD };
	constexpr int fileActions[] = { IDC_BTN_MKDIR, IDC_BTN_RENAME, IDC_BTN_DELETE };
	MoveButtonRow(hwnd, transferActions, _countof(transferActions), x, y + 34, width, 28);
	MoveButtonRow(hwnd, fileActions, _countof(fileActions), x, y + 68, width, 28);
	MoveControl(hwnd, IDC_LBL_NAME, x, y + 103, labelWidth, 28);
	MoveControl(hwnd, IDC_EDIT_NAME, x + labelWidth, y + 103, width - labelWidth, 28);

	const int logHeight = std::clamp(height / 4, 62, 126);
	const int listY = y + 137;
	const int logY = y + height - logHeight;
	MoveControl(hwnd, IDC_LIST_FILES, x, listY, width, logY - listY - kGap);
	MoveControl(hwnd, IDC_EDIT_LOG, x, logY, width, logHeight);
}

void HideFullscreenSiblings(HWND hwnd)
{
	for (HWND child = GetWindow(hwnd, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
		if (child != g_view && IsWindowVisible(child))
			ShowWindow(child, SW_HIDE);
}
}

void ExtPaintChrome(HWND hwnd, HDC dc)
{
	RECT client = {};
	if (!GetClientRect(hwnd, &client))
		return;
	if (InterlockedCompareExchange(&g_fullscreen, 0, 0))
	{
		FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
		return;
	}

	const Chrome chrome = MeasureChrome(client);
	FillRect(dc, &client, GetSysColorBrush(COLOR_BTNFACE));
	FillRect(dc, &chrome.header, GetSysColorBrush(COLOR_WINDOW));
	FillRect(dc, &chrome.panel, GetSysColorBrush(COLOR_WINDOW));
	FrameRect(dc, &chrome.panel, GetSysColorBrush(COLOR_3DSHADOW));
	FrameRect(dc, &chrome.viewport, GetSysColorBrush(COLOR_3DSHADOW));
	const RECT headerRule = { 0, chrome.header.bottom - 1, client.right, chrome.header.bottom };
	const RECT footerRule = { 0, chrome.footer.top, client.right, chrome.footer.top + 1 };
	FillRect(dc, &headerRule, GetSysColorBrush(COLOR_3DSHADOW));
	FillRect(dc, &footerRule, GetSysColorBrush(COLOR_3DSHADOW));
}

HBRUSH ExtStaticColors(HWND, HDC dc, HWND control)
{
	const int id = GetDlgCtrlID(control);
	int background = COLOR_WINDOW;
	int foreground = COLOR_WINDOWTEXT;
	if (id == IDC_STATIC_STATUS || id == IDC_UI_CONNECTION_STATE)
		background = COLOR_BTNFACE;
	if (id == IDC_UI_CONNECTION_STATE && g_connected)
	{
		background = COLOR_HIGHLIGHT;
		foreground = COLOR_HIGHLIGHTTEXT;
	}
	SetBkColor(dc, GetSysColor(background));
	SetTextColor(dc, GetSysColor(foreground));
	return GetSysColorBrush(background);
}

void ExtLayout(HWND hwnd)
{
	if (InterlockedCompareExchange(&g_fullscreen, 0, 0) ||
		InterlockedCompareExchange(&g_panel_collapsed, 0, 0) || IsIconic(hwnd))
		return;

	RECT client = {};
	if (!GetClientRect(hwnd, &client))
		return;
	const RECT panel = MeasureChrome(client).panel;
	const int x = panel.left + kPanelInset;
	const int y = panel.top + kPanelInset + kTabHeight + kGap;
	const int width = panel.right - panel.left - 2 * kPanelInset;
	const int height = panel.bottom - kPanelInset - y;
	if (width <= 0 || height <= 0)
		return;

	if (HWND tab = GetDlgItem(hwnd, IDC_TAB))
	{
		MoveWindow(tab, x, panel.top + kPanelInset, width, kTabHeight, TRUE);
		SendMessageA(tab, TCM_SETITEMSIZE, 0, MAKELPARAM((width - 8) / 4, 26));
	}

	switch (ExtCurrentPage())
	{
	case EXT_PAGE_FILES: LayoutFilesPage(hwnd, x, y, width, height); break;
	case EXT_PAGE_CMD:   LayoutConsolePage(hwnd, x, y, width, height); break;
	case EXT_PAGE_REC:   LayoutRecordPage(hwnd, x, y, width, height); break;
	case EXT_PAGE_TOOL:
		LayoutToolPage(hwnd, x, y, width, height);
		ExtAudioUpdateUI(hwnd);
		break;
	}
}

void Layout(HWND hwnd)
{
	RECT client = {};
	if (IsIconic(hwnd) || !GetClientRect(hwnd, &client))
		return;
	if (InterlockedCompareExchange(&g_fullscreen, 0, 0))
	{
		if (g_view)
		{
			MoveWindow(g_view, 0, 0, client.right, client.bottom, TRUE);
			SetWindowPos(g_view, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		}
		HideFullscreenSiblings(hwnd);
		return;
	}

	const Chrome chrome = MeasureChrome(client);
	LayoutHeader(hwnd, client.right);
	MoveControl(hwnd, IDC_STATIC_STATUS, kMargin, chrome.footer.top + 1, client.right - 2 * kMargin, kFooterHeight - 1);
	if (g_view)
	{
		const RECT& area = chrome.viewport;
		MoveWindow(g_view, area.left + 1, area.top + 1,
			(std::max)(0L, area.right - area.left - 2), (std::max)(0L, area.bottom - area.top - 2), TRUE);
	}
	InvalidateRect(hwnd, nullptr, FALSE);
}
