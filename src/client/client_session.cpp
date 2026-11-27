#include "client_shared.h"
#include "client_file_transfer.h"
#include "client_packets.h"
#include <atomic>
#include <mutex>

namespace
{
	struct Endpoint
	{
		std::string ip;
		int port = 9999;
	};

	std::mutex endpointLock;
	Endpoint reconnectEndpoint;
	std::atomic<bool> manualPending{false};
	std::atomic<bool> reconnectPending{false};

	class ConnectionProgress
	{
	public:
		explicit ConnectionProgress(std::atomic<bool>& flag) : pending(flag) { Set(true); }
		~ConnectionProgress() { Set(false); }
	private:
		void Set(bool value)
		{
			pending.store(value);
			if (g_hwnd) PostMessageA(g_hwnd, WM_APP_STATUS, 0, 0);
		}
		std::atomic<bool>& pending;
	};
}

bool ClientConnectionPending()
{
	return manualPending.load() || reconnectPending.load();
}

static void TryReconnect(ULONGLONG connection);

DWORD WINAPI RecvThread(LPVOID)
{
	PacketStream stream;
	ULONGLONG streamConnection = 0;
	std::vector<char> buf(65536);

	while (g_running)
	{
		ULONGLONG connection;
		const SOCKET s = ClientSocket(&connection);
		if (s == INVALID_SOCKET)
		{
			Sleep(100);
			continue;
		}

		if (streamConnection != connection)
		{
			stream.Reset();
			streamConnection = connection;
		}
		int len = recv(s, buf.data(), (int)buf.size(), 0);
		if (len > 0)
		{
			if (ClientConnection() != connection)
			{
				stream.Reset();
				continue;
			}
			stream.Append(buf.data(), len);
			Packet* p = NULL;
			while (ClientConnection() == connection && (p = stream.Next()) != NULL)
			{
				HandleServerPacket(p, connection);
				free(p);
			}
		}
		else if (len == 0)
		{
			LogLine("被控端关闭了连接");
			stream.Reset();
			TryReconnect(connection);
		}
		else
		{
			int err = WSAGetLastError();
			if (err == WSAETIMEDOUT)
			{
				if (g_connected && GetTickCount64() - g_last_hb > RC_HB_TIMEOUT)
				{
					LogLine("心跳超时，判定掉线");
					stream.Reset();
					TryReconnect(connection);
				}
				continue;
			}
			if (err == WSAEINTR)
				continue;
			LogLine("recv 错误 %d", err);
			stream.Reset();
			TryReconnect(connection);
		}
	}
	return 0;
}

DWORD WINAPI HeartbeatThread(LPVOID)
{
	while (g_running)
	{
		if (g_connected)
			SendCmdPacket(CMD_HEARTBEAT, NULL, 0);
		Sleep(RC_HB_INTERVAL);
	}
	return 0;
}

DWORD WINAPI ScreenThread(LPVOID)
{
	while (g_running)
	{
		if (!g_connected)
		{
			Sleep(200);
			continue;
		}

		/* 乒乓式请求：上一帧没回来就不发下一帧，避免请求堆积导致越来越卡 */
		if (InterlockedCompareExchange(&g_frame_pending, 1, 0) != 0)
		{
			if (g_frame_evt != NULL) WaitForSingleObject(g_frame_evt, 100);
			else Sleep(100);                          /* 事件对象没建好: 别退化成忙轮询 */
			continue;
		}

		int fps = g_fps.load();
		if (fps <= 0) fps = 30;
		if (fps > 60) fps = 60;
		/* v13: 文件上传/下载进行中时把画面刷新降到 5fps —— 带宽和 CPU 优先给文件,
		   传输速度明显提升(传完自动恢复)。 */
		if ((FileTransferActive() || CClipFileActive()) && fps > 5)
			fps = 5;   /* 剪贴板文件接收也让出带宽, 否则画面会抢传输 */
		const auto connection = ClientConnection();
		if (InterlockedExchange(&g_need_full, 0))
			ApplyScreenCtrl(true, connection);
		const auto started = GetTickCount64();
		g_last_req_tick = started;
		if (!SendCmdPacket(CMD_SCREEN, nullptr, 0, connection))
		{
			InterlockedExchange(&g_frame_pending, 0);
			Sleep(50);
			continue;
		}

		// 回帧事件只确认上一帧结束；帧率间隔仍需完整经过。
		const auto nextFrame = started + static_cast<ULONGLONG>((1000 + fps - 1) / fps);
		while (g_running && g_connected && ClientConnection() == connection)
		{
			const auto now = GetTickCount64();
			if (now >= nextFrame) break;
			const auto remaining = nextFrame - now;
			const DWORD wait = static_cast<DWORD>(remaining < 10 ? remaining : 10);
			if (g_frame_evt) WaitForSingleObject(g_frame_evt, wait);
			else Sleep(wait);
		}
	}
	return 0;
}

/* ============================================================
 *  重连 / 连接
 * ============================================================ */
/* 版本握手: 询问被控端协议版本/能力。
   旧版被控端不认识 CMD_HELLO(201)，不会回包 —— WM_TIMER 里会据此明确提示"被控端版本过旧"，
   避免出现"命令已发送但永远没有回包"却无从判断原因的情况。 */
void RequestServerHello()
{
	InterlockedExchange(&g_server_hello, 0);
	InterlockedExchange(&g_hello_warned, 0);
	SendCmdPacket(CMD_HELLO, NULL, 0);
	g_hello_tick = GetTickCount64();
}

static void TryReconnect(ULONGLONG connection)
{
	const auto intent = ClientConnectionIntent();
	if (!SetClientSocket(INVALID_SOCKET, connection, intent))
		return;
	const auto disconnected = ClientConnection();
	SetConnected(false);

	const auto canRetry = [&] {
		return g_running && g_auto_reconnect && !g_manual_disconnect && !g_connected &&
			ClientConnectionIntent() == intent;
	};
	if (!canRetry())
		return;

	Endpoint endpoint;
	{
		const std::lock_guard lock(endpointLock);
		endpoint = reconnectEndpoint;
	}
	if (endpoint.ip.empty())
		return;
	const ConnectionProgress progress(reconnectPending);
	while (canRetry())
	{
		LogLine("尝试重连 %s:%d ...", endpoint.ip.c_str(), endpoint.port);
		const SOCKET socket = ConnectTo(endpoint.ip.c_str(), endpoint.port, intent);
		if (socket != INVALID_SOCKET)
		{
			if (!canRetry() || !SetClientSocket(socket, disconnected, intent))
			{
				closesocket(socket);
				return;
			}
			const auto connected = ClientConnection();
			g_last_hb = GetTickCount64();
			if (!SetConnected(true, connected)) return;
			LogLine("重连成功");
			SendCmdPacket(CMD_TESTCONNECT, nullptr, 0, connected);
			RequestServerHello();
			ApplyScreenCtrl(true, connected);
			ExtReqListPath("", connected);
			return;
		}
		const auto retryAt = GetTickCount64() + 3000;
		while (canRetry() && GetTickCount64() < retryAt)
			Sleep(100);
	}
}

void ApplyScreenCtrl(bool forceFull, ULONGLONG connection)
{
	ScreenCtrl sc;
	memset(&sc, 0, sizeof(sc));
	sc.fps = g_fps.load();
	sc.quality = g_quality;
	sc.encode = g_encoder;
	sc.monitor = 1;
	sc.force_full = forceFull ? 1 : 0;
	SendCmdPacket(CMD_SCREEN_CTRL, reinterpret_cast<const char*>(&sc), sizeof(sc), connection);
}

void DisconnectClient()
{
	InterlockedExchange(&g_manual_disconnect, 1);
	CancelPendingConnection();
	ULONGLONG connection;
	if (ClientSocket(&connection) != INVALID_SOCKET)
		SendCmdPacket(CMD_DISCONNECT, nullptr, 0, connection);
	SetClientSocket(INVALID_SOCKET);
	SetConnected(false);
}

void DoConnect()
{
	if (g_connected)
	{
		LogLine("已经处于连接状态");
		return;
	}
	if (manualPending.load())
		return;
	CancelPendingConnection();
	const auto intent = ClientConnectionIntent();
	const auto disconnected = ClientConnection();
	InterlockedExchange(&g_manual_disconnect, 0);
	const ConnectionProgress progress(manualPending);

	char ip[sizeof(g_ip)]{};
	char portText[16]{};
	GetWindowTextA(GetDlgItem(g_hwnd, IDC_EDIT_IP), ip, sizeof(ip));
	GetWindowTextA(GetDlgItem(g_hwnd, IDC_EDIT_PORT), portText, sizeof(portText));
	int port = atoi(portText);
	if (port <= 0 || port > 65535)
		port = 9999;
	{
		const std::lock_guard lock(endpointLock);
		reconnectEndpoint = {ip, port};
	}

	LogLine("正在连接 %s:%d ...", ip, port);
	const SOCKET socket = ConnectTo(ip, port, intent);
	if (socket == INVALID_SOCKET)
	{
		const int error = WSAGetLastError();
		if (error != WSAEINTR)
			LogLine("连接失败: %d（检查被控端是否运行、IP/端口是否正确）", error);
		return;
	}
	if (g_manual_disconnect || !SetClientSocket(socket, disconnected, intent))
	{
		closesocket(socket);
		return;
	}
	const auto connected = ClientConnection();
	strncpy_s(g_ip, ip, _TRUNCATE);
	g_port = port;
	g_last_hb = GetTickCount64();
	if (!SetConnected(true, connected)) return;
	SaveSettings();
	LogLine("连接成功");
	SendCmdPacket(CMD_TESTCONNECT, nullptr, 0, connected);
	RequestServerHello();
	ApplyScreenCtrl(true, connected);
	ExtReqListPath("", connected);
}
