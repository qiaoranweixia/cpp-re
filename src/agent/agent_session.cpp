#include "agent_common.h"
#include "agent_session.h"
#include "agent_screen.h"
#include "agent_input.h"
#include "agent_recording.h"
#include "agent_fs.h"
#include "agent_paths.h"
#include "agent_transfer.h"
#include "agent_clip.h"
#include "agent_deploy.h"
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

static AgentSessionCtx s_sess;
AgentSessionCtx& Sess() { return s_sess; }

void Log(const char* fmt, ...)
{
	char msg[2000];
	va_list ap;
	va_start(ap, fmt);
	_vsnprintf_s(msg, sizeof(msg) - 1, _TRUNCATE, fmt, ap);
	va_end(ap);

	SYSTEMTIME st;
	GetLocalTime(&st);
	char line[2100];
	_snprintf_s(line, _TRUNCATE,
		"[%04d-%02d-%02d %02d:%02d:%02d.%03d][T%05u] %s\r\n",
		st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
		st.wMilliseconds, GetCurrentThreadId() % 100000, msg);

	EnterCriticalSection(&Sess().logLock);
	if (!Sess().logPath.empty())
	{
		FILE* fp = NULL;
		if (fopen_s(&fp, Sess().logPath.c_str(), "ab") == 0 && fp != NULL)
		{
			fwrite(line, 1, strlen(line), fp);
			fclose(fp);
		}
	}
	if (Sess().console)
		printf("%s", line);
	OutputDebugStringA(line);
	LeaveCriticalSection(&Sess().logLock);
}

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

static bool SendPacket(SOCKET s, Packet* pck, unsigned long long sessionId)
{
	EnterCriticalSection(&Sess().sendLock);
	const bool current = s != INVALID_SOCKET && s == Sess().clientSock &&
		(sessionId == 0 || sessionId == Sess().sessionId.load());
	const bool ok = current && SendAll(s, reinterpret_cast<const char*>(pck), GetPacketLen(pck));
	if (current && !ok)
	{
		InterlockedExchange(&Sess().sessionActive, 0);
		shutdown(s, SD_BOTH);
	}
	LeaveCriticalSection(&Sess().sendLock);
	return ok;
}

bool SendCmd(SOCKET s, int cmd, const char* body, int len)
{
	return SendSessionCmd(s, cmd, body, len, 0);
}

bool SendSessionCmd(SOCKET s, int cmd, const char* body, int len, unsigned long long sessionId)
{
	Packet* p = PackPacket(cmd, body, len);
	if (!p)
		return false;
	bool ok = SendPacket(s, p, sessionId);
	free(p);
	return ok;
}

bool SendText(SOCKET s, int cmd, const std::string& text)
{
	return SendCmd(s, cmd, text.data(), (int)text.size());
}

void EnableKeepAlive(SOCKET s)
{
	BOOL opt = TRUE;
	setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, (char*)&opt, sizeof(opt));
	/* 1 秒接收超时：周期性检查运行状态与空闲超时 */
	int timeout = 1000;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char*)&timeout, sizeof(timeout));
	// Bound a stalled writer so input, teardown, and background transfers can make progress.
	const DWORD sendTimeout = 5000;
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sendTimeout), sizeof(sendTimeout));
	/* 屏幕数据较大，加大发送缓冲 */
	int sndbuf = 1024 * 1024;
	setsockopt(s, SOL_SOCKET, SO_SNDBUF, (char*)&sndbuf, sizeof(sndbuf));
	/* 关闭 Nagle: 鼠标/键盘小包不再被延迟合并(默认最多等 40ms), 输入立刻可见 */
	{
		int nodelay = 1;
		setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char*)&nodelay, sizeof(nodelay));
	}
}

void ClientSession(SOCKET s)
{
	EnableKeepAlive(s);
	Sess().clientSock = s;
	Sess().lastRecvTick = GetTickCount64();
	InterlockedExchange(&Sess().sessionActive, 1);

	PacketStream stream;
	std::vector<char> buf(65536);

	while (Sess().running && Sess().sessionActive)
	{
		int len = recv(s, buf.data(), (int)buf.size(), 0);
		if (len > 0)
		{
			Sess().lastRecvTick = GetTickCount64();
			stream.Append(buf.data(), len);
			Packet* p = NULL;
			while (Sess().running && Sess().sessionActive && (p = stream.Next()) != NULL)
			{
				HandleCommand(p);
				free(p);
			}
		}
		else if (len == 0)
		{
			Log("client closed connection");
			break;
		}
		else
		{
			int err = WSAGetLastError();
			if (err == WSAETIMEDOUT)
			{
				if (GetTickCount64() - Sess().lastRecvTick > RC_IDLE_TIMEOUT)
				{
					Log("idle timeout (%ds), drop session", RC_IDLE_TIMEOUT / 1000);
					break;
				}
				continue;
			}
			if (err == WSAEINTR)
				continue;
			Log("recv error %d, drop session", err);
			break;
		}
	}

	InterlockedExchange(&Sess().sessionActive, 0);
	// Stop outstanding sends before invalidating this socket under the send lock.
	shutdown(s, SD_BOTH);
	EnterCriticalSection(&Sess().sendLock);
	++Sess().sessionId;
	Sess().clientSock = INVALID_SOCKET;
	closesocket(s);
	LeaveCriticalSection(&Sess().sendLock);

	/* 会话结束: 把注入过的按键补抬起(控制端可能没来得及发抬起就断了) */
	CancelInputRecording();
	ReleaseInjectedInput();
	ResetScreenSession();
	/* 会话结束: 清掉剪贴板接收状态, 免得残留到下一次连接 */
	ClipInReset();

	/* 会话结束: 停止声音/摄像头/麦克风采集线程 */
	HandleAudioStop();
	HandleMicStop();
	HandleCameraStop();

	ResetFileUploads();
	Log("session closed");
}

bool InitListen(int port)
{
	WSADATA wsaData;
	if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
		return false;

	Sess().listenSock = socket(AF_INET, SOCK_STREAM, 0);
	if (Sess().listenSock == INVALID_SOCKET)
	{
		Log("socket() failed: %d", WSAGetLastError());
		return false;
	}
	BOOL reuse = TRUE;
	setsockopt(Sess().listenSock, SOL_SOCKET, SO_REUSEADDR, (char*)&reuse, sizeof(reuse));

	SOCKADDR_IN addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((u_short)port);
	addr.sin_addr.S_un.S_addr = htonl(INADDR_ANY);

	if (bind(Sess().listenSock, (SOCKADDR*)&addr, sizeof(addr)) == SOCKET_ERROR)
	{
		Log("bind port %d failed: %d", port, WSAGetLastError());
		return false;
	}
	if (listen(Sess().listenSock, 5) == SOCKET_ERROR)
	{
		Log("listen failed: %d", WSAGetLastError());
		return false;
	}
	return true;
}

void AcceptLoop(int port)
{
	Log("agent listening on 0.0.0.0:%d, waiting for client...", port);
	while (Sess().running)
	{
		SOCKADDR_IN cli;
		int cliLen = sizeof(cli);
		SOCKET s = accept(Sess().listenSock, (SOCKADDR*)&cli, &cliLen);
		if (s == INVALID_SOCKET)
		{
			if (!Sess().running)
				break;
			int err = WSAGetLastError();
			if (err == WSAEINTR || err == WSAENOTSOCK)
				break;
			Log("accept failed: %d", err);
			Sleep(500);
			continue;
		}
		char ip[64] = { 0 };
		InetNtopA(AF_INET, &cli.sin_addr, ip, sizeof(ip) - 1);
		Log("client connected: %s:%d", ip, ntohs(cli.sin_port));
		ClientSession(s);
		Log("waiting for new connection...");
	}
}

DWORD WINAPI StopWatcherThread(LPVOID)
{
	WaitForSingleObject(Sess().stopEvent, INFINITE);
	Log("stop signal received, shutting down");
	InterlockedExchange(&Sess().running, 0);
	InterlockedExchange(&Sess().sessionActive, 0);
	const SOCKET client = Sess().clientSock;
	if (client != INVALID_SOCKET)
		shutdown(client, SD_BOTH);
	const SOCKET listener = Sess().listenSock.exchange(INVALID_SOCKET);
	if (listener != INVALID_SOCKET)
		closesocket(listener);
	return 0;
}

std::string DefaultLogPath()
{
	char dir[MAX_PATH] = { 0 };
	if (GetEnvironmentVariableA("ProgramData", dir, MAX_PATH) > 0)
	{
		std::string d = std::string(dir) + "\\RemoteControl";
		CreateDirectoryA(d.c_str(), NULL);
		return d + "\\agent.log";
	}
	char tmp[MAX_PATH] = { 0 };
	if (GetTempPathA(MAX_PATH, tmp) > 0)
		return std::string(tmp) + "rc_agent.log";
	return "rc_agent.log";
}

DWORD WINAPI DiscThread(LPVOID)
{
	SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET) { Log("discover: socket() failed (%d)", WSAGetLastError()); return 0; }
	BOOL on = TRUE;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char*)&on, sizeof(on));
	int rcvto = 1000;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char*)&rcvto, sizeof(rcvto));

	sockaddr_in a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons(RC_DISC_PORT);
	a.sin_addr.s_addr = INADDR_ANY;
	if (bind(s, (sockaddr*)&a, sizeof(a)) != 0)
	{
		Log("discover: bind udp %d failed (%d)", RC_DISC_PORT, WSAGetLastError());
		closesocket(s);
		return 0;
	}

	char host[64] = { 0 };
	DWORD hn = (DWORD)sizeof(host) - 1;
	if (!GetComputerNameA(host, &hn)) strncpy_s(host, "agent", _TRUNCATE);
	Log("discover: udp %d ready, name=%s tcp_port=%d", RC_DISC_PORT, host, Sess().discPort);

	while (Sess().running)
	{
		char buf[128] = { 0 };
		sockaddr_in from;
		int fl = (int)sizeof(from);
		int n = recvfrom(s, buf, sizeof(buf) - 1, 0, (sockaddr*)&from, &fl);
		if (n <= 0) continue;
		if (strncmp(buf, RC_DISC_REQ, strlen(RC_DISC_REQ)) != 0) continue;

		DiscReply r;
		memset(&r, 0, sizeof(r));
		r.magic = RC_DISC_MAGIC;
		r.proto = RC_PROTO_VERSION;
		r.port = (unsigned short)Sess().discPort;
		strncpy_s(r.name, host, _TRUNCATE);
		sendto(s, (char*)&r, sizeof(r), 0, (sockaddr*)&from, fl);
		Log("discover: reply -> %s:%d", inet_ntoa(from.sin_addr), ntohs(from.sin_port));
	}
	closesocket(s);
	return 0;
}

void HandleSysInfo(Packet* p)
{
	(void)p;
	char comp[128] = { 0 }, user[128] = { 0 };
	DWORD n = 127;
	GetComputerNameA(comp, &n);
	n = 127;
	GetUserNameA(user, &n);

	OSVERSIONINFOEXA os;
	memset(&os, 0, sizeof(os));
	os.dwOSVersionInfoSize = sizeof(os);
#pragma warning(push)
#pragma warning(disable:4996)
	GetVersionExA((OSVERSIONINFOA*)&os);
#pragma warning(pop)

	MEMORYSTATUSEX ms;
	memset(&ms, 0, sizeof(ms));
	ms.dwLength = sizeof(ms);
	GlobalMemoryStatusEx(&ms);

	SYSTEM_INFO si;
	memset(&si, 0, sizeof(si));
	GetNativeSystemInfo(&si);

	ULONGLONG upSec = GetTickCount64() / 1000;
	char line[512];
	std::string out;
	out += "# 被控端系统信息\r\n";
	_snprintf_s(line, _TRUNCATE, "计算机名   : %s\r\n", comp);            out += line;
	_snprintf_s(line, _TRUNCATE, "登录用户   : %s\r\n", user[0] ? user : "(未知)"); out += line;
	_snprintf_s(line, _TRUNCATE, "系统版本   : %lu.%lu build %lu %s\r\n",
		os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber, os.szCSDVersion);  out += line;
	_snprintf_s(line, _TRUNCATE, "处理器     : %u 核 (架构 %u)\r\n",
		si.dwNumberOfProcessors, si.wProcessorArchitecture); out += line;
	_snprintf_s(line, _TRUNCATE, "物理内存   : 共 %llu MB / 可用 %llu MB (占用 %lu%%)\r\n",
		ms.ullTotalPhys / 1048576ULL, ms.ullAvailPhys / 1048576ULL, ms.dwMemoryLoad); out += line;
	_snprintf_s(line, _TRUNCATE, "屏幕       : %d x %d (主显示器)\r\n",
		GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)); out += line;
	_snprintf_s(line, _TRUNCATE, "进程运行   : %llu 秒\r\n", upSec);      out += line;
	_snprintf_s(line, _TRUNCATE, "沙箱根目录 : %s\r\n", FileRoot().empty() ? "(未限制,全盘可访问)" : FileRoot().c_str()); out += line;
	_snprintf_s(line, _TRUNCATE, "日志文件   : %s\r\n", Sess().logPath.empty() ? "(无)" : Sess().logPath.c_str()); out += line;
	SendText(Sess().clientSock, CMD_SYSINFO_RES, out);
}

void HandleCommand(Packet* packet)
{
	switch (packet->header.cmd)
	{
	case CMD_SCREEN:      HandleScreen(packet); break;
	case CMD_MOUSE:       HandleMouse(packet); break;
	case CMD_KEYBOARD:    HandleKeyBoard(packet); break;
	case CMD_KEYTEXT:     HandleKeyText(packet); break;
	case CMD_HEARTBEAT:   SendCmd(Sess().clientSock, CMD_HEARTBEAT, NULL, 0); break;
	case CMD_SCREEN_CTRL:  ApplyScreenControls(packet); break;
	case CMD_FILE_LIST:         HandleFileList(packet); break;
	case CMD_FILE_DOWNLOAD:     HandleFileDownload(packet); break;
	case CMD_FILE_UPLOAD_BEGIN: HandleFileUploadBegin(packet); break;
	case CMD_FILE_DATA:         HandleFileData(packet); break;
	case CMD_FILE_END:          HandleFileEnd(packet); break;
	case CMD_FILE_OP:           HandleFileOp(packet); break;
	case CMD_CURSOR:            HandleCursor(packet); break;
	case CMD_INPUT_REC:         HandleInputRec(packet); break;
	case CMD_AUDIO:              HandleAudioPacket(packet); break;
	case CMD_MIC:                HandleMicPacket(packet); break;
	case CMD_CAMERA:             HandleCameraPacket(packet); break;
	case CMD_CLIPBOARD:         HandleClipboard(packet); break;
	case CMD_CLIP_CHANNEL:      HandleClipChannel(packet); break;   /* v9: 剪贴板同步虚拟通道 */
	case CMD_SYSINFO:           HandleSysInfo(packet); break;
	case CMD_AUTOSTART:         HandleAutostart(packet); break;
	case CMD_TESTCONNECT:       SendCmd(Sess().clientSock, CMD_TESTCONNECT, NULL, 0); break;
	case CMD_HELLO:             /* 版本握手: 让控制端知道本端协议版本/能力 */
		{
			HelloInfo hi;
			memset(&hi, 0, sizeof(hi));
			hi.proto_version = RC_PROTO_VERSION;
			hi.caps = RC_CAP_SCREEN | RC_CAP_FILE | RC_CAP_SYSINFO |
				RC_CAP_CURSOR | RC_CAP_INPUTREC | RC_CAP_CLIPBOARD |
				RC_CAP_AUDIO | RC_CAP_CAMERA | RC_CAP_MIC;
			_snprintf_s(hi.build, sizeof(hi.build), _TRUNCATE,
				"被控端 v%d.0 [%s] (build %s %s)", RC_PROTO_VERSION,
				RcIsElevatedNow() ? "管理员" : "普通权限", __DATE__, __TIME__);
			SendCmd(Sess().clientSock, CMD_HELLO_RES, (const char*)&hi, (int)sizeof(hi));
			Log("hello: proto=%d caps=0x%x", hi.proto_version, hi.caps);
		}
		break;
	case CMD_DISCONNECT:
		Log("client requested disconnect");
		InterlockedExchange(&Sess().sessionActive, 0);
		break;
	default:
		Log("unknown cmd %d (len=%d)", packet->header.cmd, packet->header.body_len);
		break;
	}
}

