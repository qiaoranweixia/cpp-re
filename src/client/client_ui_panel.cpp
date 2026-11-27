#include "client_shared.h"
#include "client_ui_internal.h"
#include <commctrl.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace
{
HFONT CreateUiFont(bool emphasized)
{
	NONCLIENTMETRICSW metrics = {};
	metrics.cbSize = sizeof(metrics);
	if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0))
	{
		if (emphasized)
			metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
		if (HFONT font = CreateFontIndirectW(&metrics.lfMessageFont))
			return font;
	}
	return static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
}

HFONT ExtUiFont(bool emphasized)
{
	static HFONT regular = CreateUiFont(false);
	static HFONT strong = CreateUiFont(true);
	return emphasized ? strong : regular;
}

int currentPage = EXT_PAGE_FILES;

bool IsPanelVisible()
{
	return InterlockedCompareExchange(&g_panel_collapsed, 0, 0) == 0 &&
		InterlockedCompareExchange(&g_fullscreen, 0, 0) == 0;
}

void ShowControls(HWND hwnd, const int* ids, int count, bool show)
{
	for (int i = 0; i < count; ++i)
	{
		HWND control = GetDlgItem(hwnd, ids[i]);
		if (control)
			ShowWindow(control, show ? SW_SHOW : SW_HIDE);
	}
}

void CreatePageTabs(HWND hwnd)
{
	const HWND tab = Mk(hwnd, WC_TABCONTROLA, "", TCS_FIXEDWIDTH | TCS_FOCUSONBUTTONDOWN | WS_TABSTOP,
		0, 0, 100, 32, IDC_TAB);
	const char* labels[] = { "文件操作", "命令行", "键鼠录制", "工具" };
	for (int i = 0; i < _countof(labels); ++i)
	{
		TCITEMA item = {};
		item.mask = TCIF_TEXT;
		item.pszText = const_cast<char*>(labels[i]);
		SendMessageA(tab, TCM_INSERTITEMA, i, reinterpret_cast<LPARAM>(&item));
	}
}

void CreateConsoleControls(HWND hwnd)
{
	Mk(hwnd, "EDIT", "", WS_BORDER | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
		0, 0, 100, 100, IDC_CMD_OUT);
	Mk(hwnd, "EDIT", "", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 100, 22, IDC_CMD_IN);
	Mk(hwnd, "BUTTON", "执行", BS_DEFPUSHBUTTON, 0, 0, 70, 24, IDC_BTN_RUN);
	Mk(hwnd, "BUTTON", "清空", BS_PUSHBUTTON, 0, 0, 70, 24, IDC_BTN_CLEAR);
	Mk(hwnd, "BUTTON", "帮助", BS_PUSHBUTTON, 0, 0, 70, 22, IDC_BTN_HELP);
	Mk(hwnd, "STATIC", "示例  help / ls / shot / sysinfo",
		0, 0, 0, 100, 20, IDC_CMD_TIP);
}

void CreateRecordControls(HWND hwnd)
{
	Mk(hwnd, "STATIC", "录制时长(秒):", 0, 0, 0, 90, 18, IDC_REC_LBL);
	Mk(hwnd, "EDIT", "10", WS_BORDER | ES_NUMBER, 0, 0, 50, 22, IDC_EDIT_RECSEC);
	HWND ck1 = Mk(hwnd, "BUTTON", "鼠标", BS_AUTOCHECKBOX, 0, 0, 60, 20, IDC_CHK_MOUSE);
	HWND ck2 = Mk(hwnd, "BUTTON", "键盘", BS_AUTOCHECKBOX, 0, 0, 60, 20, IDC_CHK_KEY);
	SendMessageA(ck1, BM_SETCHECK, BST_CHECKED, 0);
	SendMessageA(ck2, BM_SETCHECK, BST_CHECKED, 0);
	Mk(hwnd, "BUTTON", "开始录制", BS_PUSHBUTTON, 0, 0, 96, 26, IDC_BTN_RECSTART);
	Mk(hwnd, "BUTTON", "停止", BS_PUSHBUTTON, 0, 0, 62, 26, IDC_BTN_RECSTOP);
	Mk(hwnd, "BUTTON", "回放", BS_PUSHBUTTON, 0, 0, 62, 26, IDC_BTN_RECPLAY);
	Mk(hwnd, "BUTTON", "保存文件", BS_PUSHBUTTON, 0, 0, 62, 26, IDC_BTN_RECSAVE);
	Mk(hwnd, "BUTTON", "清空", BS_PUSHBUTTON, 0, 0, 62, 24, IDC_BTN_RECCLEAR);
	Mk(hwnd, "STATIC", "状态: 空闲", 0, 0, 0, 100, 18, IDC_REC_STATUS);
	Mk(hwnd, "EDIT", "", WS_BORDER | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
		0, 0, 100, 100, IDC_EDIT_RECOUT);
	/* 录制端 / 回放端 可选(控制端=本机, 被控端=远端) */
	Mk(hwnd, "STATIC", "录制:", 0, 0, 0, 40, 18, IDC_REC_LBL2);
	HWND cbSrc = Mk(hwnd, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0, 130, 200, IDC_COMBO_RECSRC);
	SendMessageA(cbSrc, CB_ADDSTRING, 0, (LPARAM)"本机操作");
	SendMessageA(cbSrc, CB_ADDSTRING, 0, (LPARAM)"远端采样");
	SendMessageA(cbSrc, CB_SETCURSEL, 0, 0);
	Mk(hwnd, "STATIC", "回放:", 0, 0, 0, 40, 18, IDC_REC_LBL3);
	HWND cbDst = Mk(hwnd, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0, 130, 200, IDC_COMBO_RECDST);
	SendMessageA(cbDst, CB_ADDSTRING, 0, (LPARAM)"远端执行");
	SendMessageA(cbDst, CB_ADDSTRING, 0, (LPARAM)"本机执行");
	SendMessageA(cbDst, CB_SETCURSEL, 0, 0);
	Mk(hwnd, "STATIC", "录制和回放可分别选择本机或远端",
		0, 0, 0, 100, 18, IDC_REC_TIP);
}

void CreateToolControls(HWND hwnd)
{
	Mk(hwnd, "BUTTON", "截图并保存", BS_PUSHBUTTON, 0, 0, 90, 26, IDC_BTN_SNAPSAVE);
	Mk(hwnd, "BUTTON", "定位光标", BS_PUSHBUTTON, 0, 0, 90, 26, IDC_BTN_TOOLLOCATE);
	Mk(hwnd, "BUTTON", "系统信息", BS_PUSHBUTTON, 0, 0, 90, 26, IDC_BTN_TOOLSYSINFO);
	Mk(hwnd, "BUTTON", "读剪贴板", BS_PUSHBUTTON, 0, 0, 90, 26, IDC_BTN_TOOLCLIPGET);
	Mk(hwnd, "BUTTON", "清空剪贴板", BS_PUSHBUTTON, 0, 0, 90, 26, IDC_BTN_CLIPCLR);
	Mk(hwnd, "BUTTON", "生成安卓端", BS_PUSHBUTTON, 0, 0, 90, 26, IDC_BTN_GENAPK);
	Mk(hwnd, "STATIC", "剪贴板  ·  可编辑后写入远端", 0, 0, 0, 100, 18, IDC_CLIP_LBL);
	Mk(hwnd, "EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, 0, 0, 100, 56, IDC_EDIT_CLIPTXT);
	Mk(hwnd, "BUTTON", "写入远端剪贴板", BS_PUSHBUTTON, 0, 0, 140, 26, IDC_BTN_CLIPSET);
	Mk(hwnd, "EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
		0, 0, 100, 100, IDC_TOOL_OUT);
	/* 一个开关管全部: 文字/图片/文件 双向自动同步 */
	HWND ckClip = Mk(hwnd, "BUTTON", "双向同步", BS_AUTOCHECKBOX, 0, 0, 250, 20, IDC_CHK_CLIPSYNC);
	SendMessageA(ckClip, BM_SETCHECK, BST_CHECKED, 0);
	/* v10: 画面铺展比例 / 全屏 */
	Mk(hwnd, "BUTTON", "铺满窗口", BS_PUSHBUTTON, 0, 0, 90, 24, IDC_BTN_FITFILL);
	Mk(hwnd, "BUTTON", "适应窗口", BS_PUSHBUTTON, 0, 0, 90, 24, IDC_BTN_FITADAPT);
	Mk(hwnd, "BUTTON", "全屏", BS_PUSHBUTTON, 0, 0, 90, 24, IDC_BTN_FULLSCREEN);
	Mk(hwnd, "BUTTON", "放大 +", BS_PUSHBUTTON, 0, 0, 90, 24, IDC_BTN_ZOOMIN);
	Mk(hwnd, "BUTTON", "缩小 -", BS_PUSHBUTTON, 0, 0, 90, 24, IDC_BTN_ZOOMOUT);
	Mk(hwnd, "BUTTON", "1:1", BS_PUSHBUTTON, 0, 0, 90, 24, IDC_BTN_ZOOM100);
	Mk(hwnd, "STATIC", "画面  ·  等比适应", SS_LEFT, 0, 0, 100, 18, IDC_LBL_VIEWMODE);
	Mk(hwnd, "BUTTON", "收起面板", BS_PUSHBUTTON, 0, 0, 92, 24, IDC_BTN_PANEL);
	Mk(hwnd, "STATIC", "全屏  Ctrl+Alt+F11  ·  Esc 退出",
		0, 0, 0, 100, 18, IDC_TOOL_TIP);
}

void CreateShortcutControls(HWND hwnd)
{
	Mk(hwnd, "BUTTON", "截图", BS_PUSHBUTTON, 0, 0, 96, 24, IDC_BTN_SNAP);
	Mk(hwnd, "BUTTON", "定位光标", BS_PUSHBUTTON, 0, 0, 96, 24, IDC_BTN_LOCATE);
	Mk(hwnd, "BUTTON", "读剪贴板", BS_PUSHBUTTON, 0, 0, 96, 24, IDC_BTN_CLIPGET);
	Mk(hwnd, "BUTTON", "系统信息", BS_PUSHBUTTON, 0, 0, 96, 24, IDC_BTN_SYSINFO);
	Mk(hwnd, "BUTTON", "摄像头", BS_PUSHBUTTON, 0, 0, 96, 24, IDC_BTN_CAM);
}

void CreateAudioControls(HWND hwnd)
{
	Mk(hwnd, "BUTTON", "系统声音 · 关", BS_PUSHBUTTON, 0, 0, 20, 20, IDC_BTN_AUDSYS);
	Mk(hwnd, TRACKBAR_CLASSA, "", TBS_HORZ | TBS_NOTICKS, 0, 0, 20, 20, IDC_SLD_AUDSYS);
	Mk(hwnd, "BUTTON", "麦克风 · 关", BS_PUSHBUTTON, 0, 0, 20, 20, IDC_BTN_AUDMIC);
	Mk(hwnd, TRACKBAR_CLASSA, "", TBS_HORZ | TBS_NOTICKS, 0, 0, 20, 20, IDC_SLD_AUDMIC);
	Mk(hwnd, "STATIC", "音量: 100%", SS_LEFT, 0, 0, 20, 20, IDC_AUD_STATUS);
	SendMessageA(GetDlgItem(hwnd, IDC_SLD_AUDSYS), TBM_SETRANGE, TRUE, MAKELONG(0, 100));
	SendMessageA(GetDlgItem(hwnd, IDC_SLD_AUDMIC), TBM_SETRANGE, TRUE, MAKELONG(0, 100));
}

void ExtAudioBtnText(char* out, int size, SndOut& audio, const char* label)
{
	const LONG on = InterlockedCompareExchange(&audio.on, 0, 0);
	_snprintf_s(out, size, _TRUNCATE, "%s · %s", label, on ? "开" : "关");
}
}

HWND Mk(HWND parent, const char* cls, const char* text, DWORD style,
	int x, int y, int w, int h, int id)
{
	if (_stricmp(cls, "BUTTON") == 0 || _stricmp(cls, "COMBOBOX") == 0 ||
		_stricmp(cls, TRACKBAR_CLASSA) == 0 || (_stricmp(cls, "EDIT") == 0 && !(style & ES_READONLY)))
		style |= WS_TABSTOP;
	if (_stricmp(cls, "STATIC") == 0)
		style |= SS_CENTERIMAGE;

	HWND control = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | style,
		x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleA(nullptr), nullptr);
	if (control)
	{
		const bool emphasized = id == IDC_UI_CONNECTION_STATE || id == IDC_AUD_STATUS ||
			id == IDC_CLIP_LBL || id == IDC_LBL_VIEWMODE || id == IDC_REC_STATUS;
		SendMessageA(control, WM_SETFONT, reinterpret_cast<WPARAM>(ExtUiFont(emphasized)), TRUE);
	}
	return control;
}

int ExtCurrentPage()
{
	return currentPage;
}

void ExtCreateControls(HWND hwnd)
{
	SndInitAll();
	INITCOMMONCONTROLSEX controls = { sizeof(controls), ICC_TAB_CLASSES | ICC_BAR_CLASSES };
	InitCommonControlsEx(&controls);

	CreatePageTabs(hwnd);
	CreateConsoleControls(hwnd);
	CreateRecordControls(hwnd);
	CreateToolControls(hwnd);
	CreateAudioControls(hwnd);
	CreateShortcutControls(hwnd);
	ExtAudioUpdateUI(hwnd);
	ExtConsoleHook(hwnd);
	SendMessageW(GetDlgItem(hwnd, IDC_CMD_IN), EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"输入命令，例如 help"));
	SendMessageW(GetDlgItem(hwnd, IDC_EDIT_NAME), EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"新建或重命名时输入名称"));
	Layout(hwnd);

	ConPrint("控制端已启动。输入 help 查看全部命令。");
	ExtSetPage(hwnd, EXT_PAGE_FILES);
}

void ExtRefreshPanelVisibility(HWND hwnd)
{
	const bool panelVisible = IsPanelVisible();
	ShowControls(hwnd, kIdsFiles, _countof(kIdsFiles), panelVisible && currentPage == EXT_PAGE_FILES);
	ShowControls(hwnd, kIdsCmd, _countof(kIdsCmd), panelVisible && currentPage == EXT_PAGE_CMD);
	ShowControls(hwnd, kIdsRec, _countof(kIdsRec), panelVisible && currentPage == EXT_PAGE_REC);
	ShowControls(hwnd, kIdsTool, _countof(kIdsTool), panelVisible && currentPage == EXT_PAGE_TOOL);
	ShowControls(hwnd, kIdsAud, _countof(kIdsAud), panelVisible && currentPage == EXT_PAGE_TOOL);
	if (const HWND tab = GetDlgItem(hwnd, IDC_TAB))
	{
		ShowWindow(tab, panelVisible ? SW_SHOW : SW_HIDE);
		if (SendMessageA(tab, TCM_GETCURSEL, 0, 0) != currentPage)
			SendMessageA(tab, TCM_SETCURSEL, currentPage, 0);
	}
}

void ExtSetPage(HWND hwnd, int page)
{
	currentPage = page >= EXT_PAGE_FILES && page <= EXT_PAGE_TOOL ? page : EXT_PAGE_FILES;
	const bool visible = IsPanelVisible();
	if (visible)
		ExtLayout(hwnd);
	ExtRefreshPanelVisibility(hwnd);
	if (!visible)
		return;

	if (currentPage == EXT_PAGE_FILES)
		FillFileList();
	else if (currentPage == EXT_PAGE_CMD && GetFocus() != GetDlgItem(hwnd, IDC_TAB))
		SetFocus(GetDlgItem(hwnd, IDC_CMD_IN));
	ExtConsoleRefresh(hwnd);
}

void ExtTogglePanel(HWND hwnd)
{
	const bool collapsed = InterlockedCompareExchange(&g_panel_collapsed, 0, 0) == 0;
	InterlockedExchange(&g_panel_collapsed, collapsed ? 1 : 0);
	SetWindowTextA(GetDlgItem(hwnd, IDC_BTN_PANEL), collapsed ? "展开面板" : "收起面板");
	Layout(hwnd);
	if (collapsed)
		ExtRefreshPanelVisibility(hwnd);
	else
		ExtSetPage(hwnd, currentPage);
}

bool ExtOnNotify(HWND hwnd, LPARAM param)
{
	const auto* notification = reinterpret_cast<const NMHDR*>(param);
	if (!notification || notification->idFrom != IDC_TAB || notification->code != TCN_SELCHANGE)
		return false;
	ExtSetPage(hwnd, static_cast<int>(SendMessageA(notification->hwndFrom, TCM_GETCURSEL, 0, 0)));
	return true;
}

void ExtAudioUpdateUI(HWND hwnd)
{
	if (!GetDlgItem(hwnd, IDC_BTN_AUDSYS))
		return;

	char systemLabel[64], micLabel[64];
	ExtAudioBtnText(systemLabel, sizeof(systemLabel), g_sndSys, "系统声音");
	ExtAudioBtnText(micLabel, sizeof(micLabel), g_sndMic, "麦克风");
	SetWindowTextA(GetDlgItem(hwnd, IDC_BTN_AUDSYS), systemLabel);
	SetWindowTextA(GetDlgItem(hwnd, IDC_BTN_AUDMIC), micLabel);
	SendMessageA(GetDlgItem(hwnd, IDC_SLD_AUDSYS), TBM_SETPOS, TRUE, g_sndSys.vol);
	SendMessageA(GetDlgItem(hwnd, IDC_SLD_AUDMIC), TBM_SETPOS, TRUE, g_sndMic.vol);
	char status[160];
	_snprintf_s(status, _TRUNCATE, "播放音量  ·  系统 %d%%  /  麦克风 %d%%",
		g_sndSys.vol, g_sndMic.vol);
	SetWindowTextA(GetDlgItem(hwnd, IDC_AUD_STATUS), status);
}

void ExtAudioToggle(SndOut* audio, HWND hwnd)
{
	if (InterlockedCompareExchange(&audio->on, 0, 0))
		SndStop(audio);
	else
		SndStart(audio, 0);
	ExtAudioUpdateUI(hwnd);
}
