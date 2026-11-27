#include "client_shared.h"
#include "client_ui_internal.h"

/* 菜单和面板命令分发。 */
bool ExtOnCommand(HWND hwnd, int id, int code)
{
	switch (id)

	{

	case IDC_COMBO_RECSRC:   /* 录制端: 控制端(本机操作) / 被控端(远端采样) */
		if (code == CBN_SELCHANGE)
		{
			const int sel = (int)SendMessageA(GetDlgItem(hwnd, IDC_COMBO_RECSRC), CB_GETCURSEL, 0, 0);
			ExtRecSetSource(sel == 1 ? 1 : 0);
			ConPrint("  录制端: %s", sel == 1 ? "被控端(远端采样)" : "控制端(本机操作)");
		}
		return true;

	case IDC_COMBO_RECDST:   /* 回放端: 被控端(远端执行) / 控制端(本机执行) */
		if (code == CBN_SELCHANGE)
		{
			const int sel = (int)SendMessageA(GetDlgItem(hwnd, IDC_COMBO_RECDST), CB_GETCURSEL, 0, 0);
			ExtRecSetPlayTarget(sel == 1 ? 1 : 0);
			ConPrint("  回放端: %s", sel == 1 ? "控制端(本机执行)" : "被控端(远端执行)");
		}
		return true;

	default: break;
	}

	if (code != BN_CLICKED)
		return false;
	switch (id)
	{
	case IDC_BTN_AUDSYS:  ExtAudioToggle(&g_sndSys, hwnd); return true;
	case IDC_BTN_AUDMIC:  ExtAudioToggle(&g_sndMic, hwnd); return true;
	case IDC_BTN_SNAP:    ExtRunCommand("shot");     return true;
	case IDC_BTN_LOCATE:  ExtRunCommand("locate");   return true;
	case IDC_BTN_CLIPGET: ExtRunCommand("clip get"); return true;
	case IDC_BTN_SYSINFO: ExtRunCommand("sysinfo");  return true;
	case IDC_BTN_CAM:     ExtCamToggle(hwnd);        return true;
	case IDC_BTN_GENAPK:  ExtGenerateAndroidApk(hwnd); return true;

	case IDC_BTN_RUN:
	{
		HWND ed = GetDlgItem(hwnd, IDC_CMD_IN);
		char buf[2048] = { 0 };
		if (ed != NULL)
			GetWindowTextA(ed, buf, sizeof(buf) - 1);
		SetWindowTextA(ed, "");
		std::string line = ExtTrim(std::string(buf));
		if (!line.empty())
			ExtRunCommand(line);
		SetFocus(ed);
		return true;
	}
	case IDC_BTN_HELP:
		ExtRunCommand("help");
		return true;
	case IDC_BTN_CLEAR:
		ConClear();
		return true;

	case IDC_BTN_SNAPSAVE:
		ExtSaveShot("");
		return true;
	case IDC_BTN_TOOLLOCATE:
		ExtRunCommand("locate");
		return true;
	case IDC_BTN_TOOLSYSINFO:
		ExtRunCommand("sysinfo");
		return true;
	case IDC_BTN_TOOLCLIPGET:
		ExtRunCommand("clip get");
		return true;
	case IDC_BTN_CLIPSET:
	{
		HWND ed = GetDlgItem(hwnd, IDC_EDIT_CLIPTXT);
		if (ed == NULL)
			return true;
		int len = GetWindowTextLengthA(ed);
		if (len < 0) len = 0;
		std::vector<char> v((size_t)len + 1, 0);
		GetWindowTextA(ed, &v[0], len + 1);
		if (!SendClipboard(1, std::string(&v[0])))
			ConPrint("  写入剪贴板失败: 未连接被控端");
		else
			ConPrint("  已写入被控端剪贴板: %d 字符", len);
		return true;
	}
	case IDC_BTN_FITFILL:      /* v10: 画面铺满窗口(拉伸) */
		ExtSetFitMode(hwnd, 1, 0);
		return true;
	case IDC_BTN_FITADAPT:     /* v10: 画面适应窗口(等比) */
		ExtSetFitMode(hwnd, 0, 0);
		return true;
	case IDC_BTN_ZOOMIN:       /* v10: 画面放大 +10% */
		ExtSetFitMode(hwnd, -1, +10);
		return true;
	case IDC_BTN_ZOOMOUT:      /* v10: 画面缩小 -10% */
		ExtSetFitMode(hwnd, -1, -10);
		return true;
	case IDC_BTN_ZOOM100:      /* v10: 原始尺寸 1:1 */
		ExtSetFitMode(hwnd, 2, 0);
		return true;
	case IDC_BTN_FULLSCREEN:   /* v10: 全屏切换 */
		ExtSetFullScreen(hwnd, InterlockedCompareExchange(&g_fullscreen, 0, 0) == 0);
		return true;
	case IDC_BTN_PANEL:        /* v14: 收起/展开右侧面板 */
		ExtTogglePanel(hwnd);
		return true;
	case IDC_CHK_CLIPSYNC:   /* 剪贴板同步总开关(文字/图片/文件) */
	{
		const BOOL on = (SendMessageA(GetDlgItem(hwnd, IDC_CHK_CLIPSYNC), BM_GETCHECK, 0, 0) == BST_CHECKED);
		CClipSetEnabled(on != FALSE);
		ConPrint("  剪贴板同步(文字/图片/文件): %s", on ? "开" : "关");
		return true;
	}
	case IDC_BTN_CLIPCLR:
		SendClipboard(2, "");
		ConPrint("  已请求清空被控端剪贴板");
		return true;

	case IDC_BTN_RECSTART:
	{
		char sb[32] = { 0 };
		GetWindowTextA(GetDlgItem(hwnd, IDC_EDIT_RECSEC), sb, sizeof(sb) - 1);
		const int sec = static_cast<int>(strtol(sb, nullptr, 10));
		int flags = 0;
		if (SendMessageA(GetDlgItem(hwnd, IDC_CHK_MOUSE), BM_GETCHECK, 0, 0) == BST_CHECKED)
			flags |= RC_REC_MOUSE;
		if (SendMessageA(GetDlgItem(hwnd, IDC_CHK_KEY), BM_GETCHECK, 0, 0) == BST_CHECKED)
			flags |= RC_REC_KEY;
		if (flags == 0)
		{
			ConPrint("  请至少勾选“鼠标”或“键盘”");
			return true;
		}
		ExtStartRecord(sec, flags);
		if (g_view != NULL)
			SetFocus(g_view);   /* 把键盘焦点还给画面: 录制期间敲键才会被记上 */
		return true;
	}
	case IDC_BTN_RECSTOP:
		ExtStopRecord();
		return true;
	case IDC_BTN_RECPLAY:
		ExtReplayStart();
		return true;
	case IDC_BTN_RECSAVE:
	{
		if (g_rec_text.empty())
		{
			ConPrint("  没有可保存的录制数据");
			return true;
		}
		char dir[MAX_PATH] = { 0 };
		GetModuleFileNameA(NULL, dir, MAX_PATH - 1);
		std::string path(dir);
		size_t k = path.find_last_of("\\/");
		if (k != std::string::npos)
			path = path.substr(0, k + 1);
		SYSTEMTIME st;
		GetLocalTime(&st);
		char nm[128];
		_snprintf_s(nm, _TRUNCATE, "rc_rec_%04d%02d%02d_%02d%02d%02d.txt",
			st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		path += nm;
		if (ExtWriteFile(path, g_rec_text))
			ConPrint("  录制已保存: %s", path.c_str());
		else
			ConPrint("  保存失败: %s", path.c_str());
		return true;
	}
	case IDC_BTN_RECCLEAR:
		g_rec_text.clear();
		SetWindowTextA(GetDlgItem(hwnd, IDC_EDIT_RECOUT), "");
		SetWindowTextA(GetDlgItem(hwnd, IDC_REC_STATUS), "状态: 空闲");
		ConPrint("  录制数据已清空");
		return true;
	}
	return false;
}

/* ---------------- 连接成功后的欢迎信息 ---------------- */
static bool g_ext_greeted = false;
void ExtOnConnected(void)
{
	if (!g_connected)
	{
		g_ext_greeted = false;
		return;
	}
	if (g_ext_greeted)
		return;
	g_ext_greeted = true;
	DevTouch(g_ip, g_port);          /* 记录到设备列表(历史设备 + 最后连接时间) */
	ExtConsoleRefresh(g_hwnd);
	ConPrint("================ 已连接到被控端 ================");
	ConPrint("  已记录设备 %s:%d  (输入 dev 查看设备列表/在线状态)", g_ip, g_port);
	ConPrint("右侧“命令行”页可直接输入命令，回车或点“执行”运行；");
	ConPrint("输入 help 查看全部命令（截图/定位/剪贴板/系统信息/录制/文件传输）。");
}
