// ============================================================
//  RemoteControl 控制端 (Client) — 公共核心
//  只保留: 日志 / 网络发送 / 连接状态 / client.ini 记忆
//  其余模块: client_main.cpp(入口+主窗口) client_ui.cpp(面板) client_view.cpp(画面)
//            client_session.cpp(连接/线程/回包) client_files.cpp(文件页)
//            client_console.cpp(命令行) client_locals.cpp(共享状态) +
//            client_clip/device/replay/camera/audio.cpp
// ============================================================
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include "client_shared.h"
#include "client_file_transfer.h"
#include <atomic>

/* 链接库统一在这里声明(各 obj 的 #pragma comment(lib) 会合并) */
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "imm32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")

/* ---------------- 日志/状态 (线程安全) ---------------- */
void LogLine(const char* fmt, ...)
{
	char msg[1200];
	va_list ap;
	va_start(ap, fmt);
	_vsnprintf_s(msg, sizeof(msg) - 1, _TRUNCATE, fmt, ap);
	va_end(ap);

	SYSTEMTIME st;
	GetLocalTime(&st);
	char line[1300];
	_snprintf_s(line, _TRUNCATE, "[%02d:%02d:%02d] %s", st.wHour, st.wMinute, st.wSecond, msg);

	EnterCriticalSection(&g_state_lock);
	g_logs.push_back(line);
	if (g_logs.size() > 500)
		g_logs.pop_front();
	LeaveCriticalSection(&g_state_lock);

	if (g_hwnd != NULL)
		PostMessageA(g_hwnd, WM_APP_LOG, 0, 0);
	OutputDebugStringA(line);
}

/* ---------------- 网络发送 ---------------- */
bool SendAll(SOCKET s, const char* data, int len)
{
	int sent = 0;
	while (sent < len)
	{
		int n = send(s, data + sent, len - sent, 0);
		if (n <= 0)
			return false;
		sent += n;
	}
	return true;
}

/* 套接字和连接编号在发送锁内一起更新；键盘钩子只读取原子编号。 */
static SOCKET clientSocket = INVALID_SOCKET;
static std::atomic<ULONGLONG> clientConnection{1};
static std::atomic<ULONGLONG> connectionIntent{1};

ULONGLONG ClientConnectionIntent()
{
	return connectionIntent.load();
}

void CancelPendingConnection()
{
	EnterCriticalSection(&g_send_lock);
	++connectionIntent;
	LeaveCriticalSection(&g_send_lock);
}

ULONGLONG ClientConnection()
{
	return clientConnection.load();
}

SOCKET ClientSocket(ULONGLONG* connection)
{
	EnterCriticalSection(&g_send_lock);
	const SOCKET socket = clientSocket;
	if (connection)
		*connection = ClientConnection();
	LeaveCriticalSection(&g_send_lock);
	return socket;
}

bool SetClientSocket(SOCKET socket, ULONGLONG expectedConnection, ULONGLONG expectedIntent)
{
	EnterCriticalSection(&g_send_lock);
	const SOCKET old = clientSocket;
	const bool stale = (expectedConnection && expectedConnection != ClientConnection()) ||
		(expectedIntent && expectedIntent != ClientConnectionIntent());
	const bool occupied = socket != INVALID_SOCKET && (old != INVALID_SOCKET || !g_running);
	if (stale || occupied)
	{
		LeaveCriticalSection(&g_send_lock);
		return false;
	}
	if (old != socket)
	{
		clientSocket = socket;
		++clientConnection;
	}
	LeaveCriticalSection(&g_send_lock);
	if (old != INVALID_SOCKET && old != socket)
		closesocket(old);
	return true;
}

bool SendCmdPacket(int cmd, const char* body, int len, ULONGLONG connection)
{
	Packet* p = PackPacket(cmd, body, len);
	if (!p)
		return false;
	EnterCriticalSection(&g_send_lock);
	const bool current = clientSocket != INVALID_SOCKET && (!connection || connection == ClientConnection());
	const bool ok = current && SendAll(clientSocket, reinterpret_cast<const char*>(&p->header.magic), GetPacketLen(p));
	if (current && !ok)
		shutdown(clientSocket, SD_BOTH);   /* 半包发送失败后必须重新建立 TCP 流。 */
	LeaveCriticalSection(&g_send_lock);
	free(p);
	return ok;
}

bool SendText(int cmd, const std::string& text)
{
	return SendCmdPacket(cmd, text.data(), (int)text.size());
}

/* ---------------- 连接管理 ---------------- */
bool SetConnected(bool on, ULONGLONG expectedConnection)
{
	// Publish status and clipboard setup before another thread can replace the socket.
	EnterCriticalSection(&g_send_lock);
	if (expectedConnection && (expectedConnection != ClientConnection() || (on && clientSocket == INVALID_SOCKET)))
	{
		LeaveCriticalSection(&g_send_lock);
		return false;
	}
	if (!on)
	{
		CancelFileDownload();
		ViewReleaseKeys();   /* 断线: 清掉按下未抬起的记账, 重连后不会把旧键当长按 */
		ExtCamConnectionChanged();
	}
	InterlockedExchange(&g_connected, on ? 1 : 0);
	CClipConnectionChanged(on);
	if (on)
	{
		InterlockedExchange(&g_need_full, 1);   /* 新连接：先要一帧整屏建立基准 */
		InterlockedExchange(&g_frame_pending, 0);
		g_stat_frames = 0;
		g_stat_bytes = 0;
		g_stat_base = GetTickCount64();
	}
	if (g_hwnd)
	{
		PostMessageA(g_hwnd, WM_APP_FILLLIST, 0, 0);
		PostMessageA(g_hwnd, WM_APP_STATUS, 0, 0);
	}
	LeaveCriticalSection(&g_send_lock);
	return true;
}

/* v12: 记住上次成功连接的地址(同目录 client.ini) -> 下次打开自动填 */
static char g_ini_path[MAX_PATH] = { 0 };
static void IniPath()
{
	if (g_ini_path[0]) return;
	GetModuleFileNameA(NULL, g_ini_path, MAX_PATH);
	char* p = strrchr(g_ini_path, '\\');
	if (p) *(p + 1) = 0;
	strncat_s(g_ini_path, "client.ini", _TRUNCATE);
}
void LoadSettings()
{
	IniPath();
	char buf[128] = { 0 };
	GetPrivateProfileStringA("conn", "ip", g_ip, buf, sizeof(buf) - 1, g_ini_path);
	if (buf[0]) strncpy_s(g_ip, buf, _TRUNCATE);
	int port = GetPrivateProfileIntA("conn", "port", g_port, g_ini_path);
	if (port > 0 && port < 65536) g_port = port;
}
void SaveSettings()
{
	IniPath();
	WritePrivateProfileStringA("conn", "ip", g_ip, g_ini_path);
	char pb[16] = { 0 };
	sprintf_s(pb, "%d", g_port);
	WritePrivateProfileStringA("conn", "port", pb, g_ini_path);
}

SOCKET ConnectTo(const char* ip, int port, ULONGLONG expectedIntent)
{
	SOCKADDR_IN address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(static_cast<u_short>(port));
	address.sin_addr.S_un.S_addr = inet_addr(ip);
	if (address.sin_addr.S_un.S_addr == INADDR_NONE || port <= 0 || port > 65535)
	{
		WSASetLastError(WSAEINVAL);
		return INVALID_SOCKET;
	}

	const auto canceled = [&] {
		return !g_running || (expectedIntent && ClientConnectionIntent() != expectedIntent);
	};
	if (canceled())
	{
		WSASetLastError(WSAEINTR);
		return INVALID_SOCKET;
	}
	const SOCKET socketHandle = socket(AF_INET, SOCK_STREAM, 0);
	if (socketHandle == INVALID_SOCKET) return INVALID_SOCKET;
	const auto fail = [&](int error) {
		closesocket(socketHandle);
		WSASetLastError(error);
		return INVALID_SOCKET;
	};

	u_long nonBlocking = 1;
	if (ioctlsocket(socketHandle, FIONBIO, &nonBlocking) == SOCKET_ERROR)
		return fail(WSAGetLastError());
	const int result = connect(socketHandle, reinterpret_cast<SOCKADDR*>(&address), sizeof(address));
	if (result == SOCKET_ERROR)
	{
		const int error = WSAGetLastError();
		if (error != WSAEWOULDBLOCK) return fail(error);

		const bool pump = g_hwnd && GetWindowThreadProcessId(g_hwnd, nullptr) == GetCurrentThreadId();
		const auto deadline = GetTickCount64() + 3000;
		for (;;)
		{
			if (canceled()) return fail(WSAEINTR);
			const auto now = GetTickCount64();
			if (now >= deadline) return fail(WSAETIMEDOUT);
			const auto remaining = deadline - now;
			fd_set writable, failed;
			FD_ZERO(&writable);
			FD_ZERO(&failed);
			FD_SET(socketHandle, &writable);
			FD_SET(socketHandle, &failed);
			timeval wait{0, static_cast<long>((remaining < 50 ? remaining : 50) * 1000)};
			const int ready = select(0, nullptr, &writable, &failed, &wait);
			if (ready == SOCKET_ERROR) return fail(WSAGetLastError());
			if (ready > 0)
			{
				int connectError = 0;
				int length = sizeof(connectError);
				if (getsockopt(socketHandle, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&connectError), &length) == SOCKET_ERROR)
					return fail(WSAGetLastError());
				if (connectError) return fail(connectError);
				break;
			}
			if (pump)
			{
				MSG message;
				while (!canceled() && PeekMessage(&message, nullptr, 0, 0, PM_REMOVE))
				{
					if (message.message == WM_QUIT)
					{
						PostQuitMessage(static_cast<int>(message.wParam));
						return fail(WSAEINTR);
					}
					TranslateMessage(&message);
					DispatchMessage(&message);
					if (GetTickCount64() >= deadline) break;
				}
			}
		}
	}
	if (canceled()) return fail(WSAEINTR);
	nonBlocking = 0;
	if (ioctlsocket(socketHandle, FIONBIO, &nonBlocking) == SOCKET_ERROR)
		return fail(WSAGetLastError());

	const int sendTimeout = 3000, receiveTimeout = 1000, noDelay = 1;
	const BOOL keepAlive = TRUE;
	setsockopt(socketHandle, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sendTimeout), sizeof(sendTimeout));
	setsockopt(socketHandle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&receiveTimeout), sizeof(receiveTimeout));
	setsockopt(socketHandle, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&keepAlive), sizeof(keepAlive));
	setsockopt(socketHandle, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
	return socketHandle;
}
