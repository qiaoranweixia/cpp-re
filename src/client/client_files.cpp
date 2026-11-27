// ============================================================
//  client_files.cpp — 文件页: 目录浏览 / 上传 / 下载 / 拖放上传
//  (由 client.cpp 拆出; 共享声明见 client_shared.h)
// ============================================================
#include "client_shared.h"
#include "client_file_transfer.h"
#include <shellapi.h>
#include <commdlg.h>
#include <mutex>
#include <optional>
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")

namespace
{
	struct BrowseRequest
	{
		ULONGLONG connection;
		std::string directory;
	};

	struct FileListing
	{
		ULONGLONG connection;
		std::string directory;
		std::vector<FileEntry> entries;
	};

	// 网络线程只填充待显示快照。界面线程同时更新行映射和目录。
	std::mutex browseLock;
	std::deque<BrowseRequest> requests;
	std::optional<FileListing> incomingListing;
	FileListing displayedListing{};
}

/* ---------------- 拖放 / 粘贴 上传 (本地文件 -> 被控端当前目录) ---------------- */
static std::string WPathToAnsi(const std::wstring& w)
{
	if (w.empty()) return std::string();
	int n = WideCharToMultiByte(CP_ACP, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
	if (n <= 0) return std::string();
	std::string a((size_t)n, '\0');
	WideCharToMultiByte(CP_ACP, 0, w.c_str(), (int)w.size(), &a[0], n, NULL, NULL);
	return a;
}

#define RC_DROP_MAX 128
static int FilesFromHDROP(HDROP hd, std::wstring* out, int maxN)
{
	int cnt = 0;
	UINT n = DragQueryFileW(hd, 0xFFFFFFFF, NULL, 0);
	for (UINT i = 0; i < n && cnt < maxN; ++i)
	{
		wchar_t buf[MAX_PATH * 2] = { 0 };
		if (DragQueryFileW(hd, i, buf, _countof(buf)) == 0) continue;
		out[cnt++] = buf;
	}
	return cnt;
}

void UploadLocalList(const std::wstring* paths, int cnt)
{
	if (!g_connected) { ConPrint("  未连接被控端, 无法上传"); return; }
	const auto connection = ClientConnection();
	const auto directory = FileBrowseDirectory();
	const auto displayDirectory = directory.empty() ? "(被控端默认目录)" : directory.c_str();
	int ok = 0, skip = 0;
	for (int i = 0; i < cnt; ++i)
	{
		const DWORD attr = GetFileAttributesW(paths[i].c_str());
		if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) { ++skip; continue; }
		const auto separator = paths[i].find_last_of(L"\\/");
		const auto filename = separator == std::wstring::npos ? paths[i] : paths[i].substr(separator + 1);
		const auto source = WPathToAnsi(paths[i]);
		const auto name = WPathToAnsi(filename);
		if (!source.empty() && !name.empty() && StartFileUpload(source, JoinPath(directory, name), connection))
			++ok;
		else
			++skip;
	}
	ConPrint("  已提交 %d 个文件上传到 %s%s", ok, displayDirectory, skip ? " (跳过文件夹、无效路径或提交失败)" : "");
}

void OnFilesDropped(HDROP hd)
{
	std::wstring files[RC_DROP_MAX];
	const int n = FilesFromHDROP(hd, files, RC_DROP_MAX);
	if (!g_connected)
		ConPrint("  拖放上传: 未连接被控端");
	else if (n > 0)
		UploadLocalList(files, n);
	else
		ConPrint("  拖放上传: 未解析到文件(请从资源管理器拖动文件/文件夹里的文件)");
	DragFinish(hd);
}

static void HandleFileListPacket(Packet* packet, ULONGLONG connection)
{
	const std::lock_guard lock(browseLock);
	if (requests.empty() || requests.front().connection != connection)
		return;
	auto directory = std::move(requests.front().directory);
	requests.pop_front();
	if (!requests.empty() || ClientConnection() != connection)
		return;

	std::string text(packet->body, static_cast<size_t>(packet->header.body_len));
	if (text.compare(0, 6, "@path\t") == 0)
	{
		const auto end = text.find('\n');
		directory = text.substr(6, end == std::string::npos ? std::string::npos : end - 6);
		if (!directory.empty() && directory.back() == '\r')
			directory.pop_back();
		text.erase(0, end == std::string::npos ? text.size() : end + 1);
	}
	if (text.compare(0, 4, "err:") == 0)
	{
		LogLine("目录读取失败: %s", text.c_str() + 4);
		return;
	}
	if (directory.size() >= sizeof(g_cur_path) || directory.find('\0') != std::string::npos)
	{
		LogLine("无法显示目录：路径超过控制端支持的长度");
		return;
	}

	FileListing listing{connection, std::move(directory), {}};
	size_t pos = 0;
	while (pos < text.size())
	{
		const auto end = text.find('\n', pos);
		auto line = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
		pos = end == std::string::npos ? text.size() : end + 1;
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (line.size() < 6 || (line[0] != 'D' && line[0] != 'F') || line[1] != '\t')
			continue;
		const auto nameEnd = line.find('\t', 2);
		if (nameEnd == std::string::npos || nameEnd == 2) continue;
		const auto sizeEnd = line.find('\t', nameEnd + 1);
		if (sizeEnd == std::string::npos) continue;
		listing.entries.push_back({line[0], line.substr(2, nameEnd - 2),
			_strtoui64(line.c_str() + nameEnd + 1, nullptr, 10), line.substr(sizeEnd + 1)});
	}
	incomingListing = std::move(listing);
	if (g_hwnd)
		PostMessageA(g_hwnd, WM_APP_FILLLIST, 0, 0);
}

/* ============================================================
 *  文件浏览 / 传输
 * ============================================================ */
std::string JoinPath(const std::string& dir, const std::string& name)
{
	std::string d = dir;
	if (!d.empty() && d.back() != '\\' && d.back() != '/')
		d += '\\';
	return d + name;
}

void GetPathEdit(std::string& out)
{
	char buf[512] = { 0 };
	GetWindowTextA(GetDlgItem(g_hwnd, IDC_EDIT_PATH), buf, sizeof(buf) - 1);
	out = buf;   /* 允许空：空路径由被控端解析为起始目录(--root 沙箱根) */
}

void GetNameEdit(std::string& out)
{
	char buf[260] = { 0 };
	GetWindowTextA(GetDlgItem(g_hwnd, IDC_EDIT_NAME), buf, sizeof(buf) - 1);
	out = buf;
}

bool GetSelectedFile(FileSelection& selection)
{
	const HWND listbox = GetDlgItem(g_hwnd, IDC_LIST_FILES);
	const auto selected = SendMessageA(listbox, LB_GETCURSEL, 0, 0);
	if (!displayedListing.connection || displayedListing.connection != ClientConnection() || selected == LB_ERR)
		return false;
	const auto item = SendMessageA(listbox, LB_GETITEMDATA, selected, 0);
	if (item <= 0 || static_cast<size_t>(item) > displayedListing.entries.size())
		return false;
	selection = {displayedListing.entries[static_cast<size_t>(item - 1)],
		displayedListing.directory, displayedListing.connection};
	return true;
}

std::string FileBrowseDirectory()
{
	return displayedListing.connection == ClientConnection() ? displayedListing.directory : std::string{};
}

void FillFileList()
{
	const auto connection = ClientConnection();
	const bool stale = displayedListing.connection && displayedListing.connection != connection;
	std::optional<FileListing> update;
	{
		const std::lock_guard lock(browseLock);
		if (incomingListing && incomingListing->connection == connection && requests.empty())
			update = std::move(incomingListing);
		incomingListing.reset();
	}
	if (!update && !stale) return;

	displayedListing = update ? std::move(*update) : FileListing{};
	strcpy_s(g_cur_path, displayedListing.directory.c_str());
	SetWindowTextA(GetDlgItem(g_hwnd, IDC_EDIT_PATH), g_cur_path);
	const HWND listbox = GetDlgItem(g_hwnd, IDC_LIST_FILES);
	if (!listbox) return;
	SendMessageA(listbox, WM_SETREDRAW, FALSE, 0);
	SendMessageA(listbox, LB_RESETCONTENT, 0, 0);
	for (size_t i = 0; i < displayedListing.entries.size(); ++i)
	{
		const auto& entry = displayedListing.entries[i];
		char line[700];
		if (entry.kind == 'D')
			_snprintf_s(line, _TRUNCATE, "[目录]  %s", entry.name.c_str());
		else
			_snprintf_s(line, _TRUNCATE, "%-32s %12llu  %s", entry.name.c_str(), entry.size, entry.time.c_str());
		const auto item = SendMessageA(listbox, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line));
		if (item >= 0 && SendMessageA(listbox, LB_SETITEMDATA, item, static_cast<LPARAM>(i + 1)) == LB_ERR)
			SendMessageA(listbox, LB_DELETESTRING, item, 0);
	}
	SendMessageA(listbox, WM_SETREDRAW, TRUE, 0);
	InvalidateRect(listbox, nullptr, TRUE);
}

void DoDownload(const FileSelection& selected)
{
	OPENFILENAMEA ofn;
	memset(&ofn, 0, sizeof(ofn));
	char file[MAX_PATH] = { 0 };
	strncpy_s(file, selected.entry.name.c_str(), _TRUNCATE);
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = g_hwnd;
	ofn.lpstrFile = file;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = "所有文件\0*.*\0";
	ofn.lpstrTitle = "选择保存位置";
	ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
	if (!GetSaveFileNameA(&ofn))
		return;

	StartFileDownload(JoinPath(selected.directory, selected.entry.name), file, selected.connection);
}

void StartUpload()
{
	const auto connection = ClientConnection();
	const std::string directory = displayedListing.connection == connection ? displayedListing.directory : "";
	OPENFILENAMEA ofn;
	memset(&ofn, 0, sizeof(ofn));
	char file[MAX_PATH] = { 0 };
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = g_hwnd;
	ofn.lpstrFile = file;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = "所有文件\0*.*\0";
	ofn.lpstrTitle = "选择要上传的文件";
	ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
	if (!GetOpenFileNameA(&ofn))
		return;

	const char* base = strrchr(file, '\\');
	base = (base != NULL) ? base + 1 : file;

	StartFileUpload(file, JoinPath(directory, base), connection);
}

bool SendFileOp(int op, const std::string& p1, const std::string& p2, ULONGLONG connection)
{
	FileOp request{};
	if (p1.size() >= sizeof(request.path1) || p2.size() >= sizeof(request.path2))
	{
		LogLine("文件操作失败：路径过长");
		return false;
	}
	request.op = op;
	strcpy_s(request.path1, p1.c_str());
	strcpy_s(request.path2, p2.c_str());
	if (SendCmdPacket(CMD_FILE_OP, reinterpret_cast<const char*>(&request), sizeof(request), connection))
		return true;
	LogLine("文件操作未发送：连接已断开或变更");
	return false;
}

bool ExtReqListPath(const std::string& path, ULONGLONG expectedConnection)
{
	if (path.size() >= sizeof(g_cur_path))
	{
		LogLine("无法读取目录：路径过长");
		return false;
	}
	ULONGLONG connection;
	if (ClientSocket(&connection) == INVALID_SOCKET || (expectedConnection && connection != expectedConnection))
	{
		LogLine("无法读取目录：连接已断开或变更");
		return false;
	}
	const std::lock_guard lock(browseLock);
	if (!requests.empty() && requests.front().connection != connection)
		requests.clear();
	if (requests.size() >= 32)
	{
		LogLine("目录请求过多，请等待当前请求完成");
		return false;
	}
	requests.push_back({connection, path});
	if (!SendCmdPacket(CMD_FILE_LIST, path.data(), static_cast<int>(path.size()), connection))
	{
		requests.pop_back();
		LogLine("目录请求发送失败");
		return false;
	}
	incomingListing.reset();
	return true;
}
void ExtStartDownload(const std::string& remote, const std::string& localIn)
{
	std::string local = ExtTrim(localIn);
	if (local.empty())
	{
		const char* base = remote.c_str();
		const char* s1 = strrchr(remote.c_str(), '\\');
		const char* s2 = strrchr(remote.c_str(), '/');
		if (s1 != NULL && s1 + 1 > base) base = s1 + 1;
		if (s2 != NULL && s2 + 1 > base) base = s2 + 1;
		local = std::string(base);
	}
	if (StartFileDownload(remote, local))
		ConPrint("  开始下载 %s -> %s", remote.c_str(), local.c_str());
	else
		ConPrint("  下载未启动，详情见日志");
}
bool ExtStartUpload(const std::string& local, const std::string& remoteIn)
{
	std::string remote = ExtTrim(remoteIn);
	if (remote.empty())
	{
		const char* base = local.c_str();
		const char* s1 = strrchr(local.c_str(), '\\');
		const char* s2 = strrchr(local.c_str(), '/');
		if (s1 != NULL && s1 + 1 > base) base = s1 + 1;
		if (s2 != NULL && s2 + 1 > base) base = s2 + 1;
		remote = JoinPath(FileBrowseDirectory(), std::string(base));
	}
	return StartFileUpload(local, remote);
}

/* ============================================================
 *  文件页 / 传输相关回包 (由 HandleServerPacket 调用; true = 已处理)
 * ============================================================ */
bool FilesOnPacket(Packet* p, ULONGLONG connection)
{
	switch (p->header.cmd)
	{
	case CMD_FILE_LIST_RES:
		HandleFileListPacket(p, connection);
		return true;

	case CMD_FILE_OP_RES:
		LogLine("文件操作: %s", std::string(p->body, (size_t)p->header.body_len).c_str());
		return true;
	}
	return FileTransferOnPacket(p);
}

