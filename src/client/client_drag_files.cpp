#include "client_shared.h"
#include "client_file_transfer.h"
#include <ole2.h>
#include <shlobj.h>
#include <windowsx.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

static constexpr DWORD kDragDownloadTimeoutMs = 5 * 60 * 1000;

/* 等待传输时抽取消息，避免拖放操作冻结文件页。 */
template <typename Pending>
static bool WaitForDownload(Pending pending, DWORD timeoutMs)
{
	const ULONGLONG started = GetTickCount64();
	while (pending())
	{
		if (GetTickCount64() - started >= timeoutMs)
			return false;
		MSG msg;
		while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))
		{
			if (msg.message == WM_QUIT)
			{
				PostQuitMessage(static_cast<int>(msg.wParam));
				return false;
			}
			TranslateMessage(&msg);
			DispatchMessageA(&msg);
		}
		Sleep(10);
	}
	return true;
}

/* 本次拖拽的落地目录: %TEMP%\RemoteControlDrop\<yyyyMMdd_HHmmss[_n]> */
static std::string MakeDropDir()
{
	char tmp[MAX_PATH] = { 0 };
	const DWORD length = GetTempPathA(MAX_PATH, tmp);
	if (!length || length >= MAX_PATH)
		return std::string();
	SYSTEMTIME st;
	GetLocalTime(&st);
	std::string base = std::string(tmp) + "RemoteControlDrop";
	CreateDirectoryA(base.c_str(), NULL);
	for (int i = 0; i < 100; ++i)
	{
		char name[128];
		if (i == 0)   /* 同一秒内多次拖拽: 依次加 _2/_3... 后缀区分 */
			_snprintf_s(name, _TRUNCATE, "\\%04d%02d%02d_%02d%02d%02d",
				st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		else
			_snprintf_s(name, _TRUNCATE, "\\%04d%02d%02d_%02d%02d%02d_%d",
				st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, i + 1);
		std::string dir = base + name;
		if (CreateDirectoryA(dir.c_str(), NULL))
			return dir;
		if (GetLastError() != ERROR_ALREADY_EXISTS)
			break;
	}
	return std::string();
}

/* 用 Shell 的"文件夹 + 子项 PIDL"构造 IDataObject(等价于 CF_HDROP 拖放数据) */
static IDataObject* MakeDropDataObject(const std::vector<std::wstring>& paths)
{
	if (paths.empty())
		return NULL;
	const size_t cut = paths[0].find_last_of(L'\\');
	if (cut == std::wstring::npos)
		return NULL;
	const std::wstring dir = paths[0].substr(0, cut);

	PIDLIST_ABSOLUTE folder = NULL;
	if (FAILED(SHParseDisplayName(dir.c_str(), NULL, &folder, 0, NULL)))
		return NULL;

	IDataObject* obj = NULL;
	std::vector<PIDLIST_RELATIVE> kids;
	std::vector<PIDLIST_ABSOLUTE> items;
	for (size_t i = 0; i < paths.size(); ++i)
	{
		PIDLIST_ABSOLUTE item = NULL;
		if (FAILED(SHParseDisplayName(paths[i].c_str(), NULL, &item, 0, NULL)))
			continue;
		IShellFolder* psf = NULL;
		PCUITEMID_CHILD child = NULL;
		if (SUCCEEDED(SHBindToParent(item, IID_IShellFolder, (void**)&psf, &child)))
		{
			if (child != NULL)
			{
				if (auto* copy = ILClone(child))
					kids.push_back(copy);
			}
			if (psf != NULL)
				psf->Release();
		}
		items.push_back(item);
	}
	if (!kids.empty())
		SHCreateDataObject(folder, (UINT)kids.size(), (PCUITEMID_CHILD_ARRAY)kids.data(),
			NULL, IID_IDataObject, (void**)&obj);
	for (size_t i = 0; i < kids.size(); ++i) ILFree(kids[i]);
	for (size_t i = 0; i < items.size(); ++i) ILFree(items[i]);
	ILFree(folder);
	return obj;
}

/* 拖出一项: 下载到临时目录 → 校验大小 → DoDragDrop */
static void DragOutEntry(const FileSelection& selected)
{
	const auto& e = selected.entry;
	const auto remotePath = JoinPath(selected.directory, e.name);
	if (e.kind == 'D')
	{
		ConPrint("  拖拽下载: 目录不支持, 双击进入后再拖");
		return;
	}
	if (!g_connected)
	{
		ConPrint("  拖拽下载: 未连接被控端");
		return;
	}
	if (e.name.empty() || e.name == "." || e.name == ".." ||
		e.name.find_first_of("\\/:*?\"<>|") != std::string::npos)
	{
		ConPrint("  拖拽下载: 远端文件名无效");
		return;
	}
	if (!WaitForDownload(FileDownloadActive, 15000))
	{
		ConPrint("  拖拽下载: 上一个文件还在传输, 稍后再试");
		return;
	}

	const std::string dir = MakeDropDir();
	if (dir.empty())
	{
		ConPrint("  拖拽下载: 无法创建临时目录");
		return;
	}
	const std::string local = JoinPath(dir, e.name);

	const auto download = StartFileDownload(remotePath, local, selected.connection);
	if (!download)
		return;
	const auto pending = [&] { return GetDownloadStatus(download) == DownloadStatus::Pending; };
	if (!WaitForDownload(pending, kDragDownloadTimeoutMs))
	{
		CancelFileDownload(download);
		ConPrint("  拖拽下载: 等待结束，已放弃本次拖拽");
		return;
	}
	if (GetDownloadStatus(download) != DownloadStatus::Complete)
	{
		ConPrint("  拖拽下载: 文件传输失败");
		return;
	}

	WIN32_FILE_ATTRIBUTE_DATA fad;
	if (!GetFileAttributesExA(local.c_str(), GetFileExInfoStandard, &fad))
	{
		ConPrint("  拖拽下载: 本地文件未生成, 放弃拖拽");
		return;
	}
	const unsigned long long got = ((unsigned long long)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
	if (got != e.size)
		ConPrint("  提示: 下载大小 %llu 与列表 %llu 不一致(远端可能已变化)", got, e.size);

	std::vector<std::wstring> paths;
	paths.push_back(ExtA2W(local));
	IDataObject* obj = MakeDropDataObject(paths);
	if (obj == NULL)
	{
		ConPrint("  拖拽下载: 构造拖放数据失败");
		return;
	}
	ConPrint("  拖拽下载: 已下载到 %s, 请拖到目标文件夹", local.c_str());
	DWORD effect = 0;
	SHDoDragDrop(g_hwnd, obj, NULL, DROPEFFECT_COPY, &effect);   /* NULL = 用系统默认拖源 */
	obj->Release();
	if (effect == DROPEFFECT_NONE)
		ConPrint("  拖拽下载: 拖放已取消(临时文件保留在 %s)", dir.c_str());
}

/* ---- 文件列表子类化: 按住左键拖出 = 拖拽下载 ---- */
static WNDPROC s_lb_old = NULL;
static POINT   s_lb_down = { 0, 0 };
static bool    s_lb_arm = false;    /* 左键已按下, 等移动超过阈值 */
static bool    s_lb_busy = false;   /* 正在下载/拖放: 防重入 */

static LRESULT CALLBACK FilesListProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
	case WM_LBUTTONDOWN:
		/* 只有点在某一项上才准备拖拽(点空白处不拖) */
		s_lb_arm = (HIWORD((DWORD)SendMessageA(hwnd, LB_ITEMFROMPOINT, 0, lp)) == 0);
		s_lb_down.x = GET_X_LPARAM(lp);
		s_lb_down.y = GET_Y_LPARAM(lp);
		break;

	case WM_MOUSEMOVE:
		if (s_lb_arm && !s_lb_busy && (GetKeyState(VK_LBUTTON) & 0x8000) &&
			(abs(GET_X_LPARAM(lp) - s_lb_down.x) > GetSystemMetrics(SM_CXDRAG) ||
			 abs(GET_Y_LPARAM(lp) - s_lb_down.y) > GetSystemMetrics(SM_CYDRAG)))
		{
			s_lb_arm = false;
			FileSelection selected;
			if (g_connected && GetSelectedFile(selected))
			{
				s_lb_busy = true;
				DragOutEntry(selected);
				s_lb_busy = false;
			}
			return 0;
		}
		break;

	case WM_LBUTTONUP:
	case WM_CAPTURECHANGED:
		s_lb_arm = false;
		break;
	}
	return s_lb_old ? CallWindowProcA(s_lb_old, hwnd, msg, wp, lp)
	                : DefWindowProcA(hwnd, msg, wp, lp);
}

void FilesInitListDrag(HWND hwnd)
{
	HWND lb = GetDlgItem(hwnd, IDC_LIST_FILES);
	if (lb == NULL || s_lb_old != NULL)
		return;
	s_lb_old = (WNDPROC)SetWindowLongPtrA(lb, GWLP_WNDPROC, (LONG_PTR)FilesListProc);
}
