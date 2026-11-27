#include "client_shared.h"

int DevProbe(const std::string& ip, int port, int timeout_ms)
{
	if (port < 1 || port > 65535 || timeout_ms < 0) return -1;
	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s == INVALID_SOCKET) return -1;
	SOCKADDR_IN a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons((u_short)port);
	a.sin_addr.S_un.S_addr = inet_addr(ip.c_str());
	if (a.sin_addr.S_un.S_addr == INADDR_NONE) { closesocket(s); return -1; }

	u_long nb = 1;
	if (ioctlsocket(s, FIONBIO, &nb) != 0) { closesocket(s); return -1; }
	ULONGLONG t0 = GetTickCount64();
	int ok = -1;
	if (connect(s, (sockaddr*)&a, sizeof(a)) == 0)
		ok = 0;
	else if (WSAGetLastError() == WSAEWOULDBLOCK)
	{
		fd_set wf, ef;
		FD_ZERO(&wf); FD_ZERO(&ef);
		FD_SET(s, &wf); FD_SET(s, &ef);
		timeval tv;
		tv.tv_sec = timeout_ms / 1000;
		tv.tv_usec = (timeout_ms % 1000) * 1000;
		if (select(0, NULL, &wf, &ef, &tv) > 0 && FD_ISSET(s, &wf))
		{
			int err = 0, elen = sizeof(err);
			if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&err, &elen) == 0 && err == 0) ok = 0;
		}
	}
	int ms = (int)(GetTickCount64() - t0);
	closesocket(s);
	return (ok == 0) ? ms : -1;
}

std::vector<std::string> DevLocalPrefixes()
{
	std::vector<std::string> out;
	char host[256] = { 0 };
	if (gethostname(host, sizeof(host) - 1) != 0) return out;
	struct hostent* he = gethostbyname(host);
	if (!he || he->h_addrtype != AF_INET || he->h_length != static_cast<int>(sizeof(in_addr))) return out;
	for (int i = 0; he->h_addr_list[i] != NULL; ++i)
	{
		struct in_addr in;
		memcpy(&in, he->h_addr_list[i], 4);
		std::string ip = inet_ntoa(in);
		if (ip.rfind("127.", 0) == 0) continue;
		size_t p = ip.rfind('.');
		if (p == std::string::npos) continue;
		std::string pre = ip.substr(0, p);
		bool dup = false;
		for (size_t k = 0; k < out.size(); ++k) if (out[k] == pre) { dup = true; break; }
		if (!dup) out.push_back(pre);
	}
	return out;
}

int DevUdpDiscover(int wait_ms)
{
	if (wait_ms <= 0) return 0;
	int found = 0;
	SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET) return 0;
	BOOL on = TRUE;
	u_long nb = 1;
	if (setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char*)&on, sizeof(on)) != 0 ||
		ioctlsocket(s, FIONBIO, &nb) != 0)
	{
		closesocket(s);
		return 0;
	}

	SOCKADDR_IN d;
	memset(&d, 0, sizeof(d));
	d.sin_family = AF_INET;
	d.sin_port = htons(RC_DISC_PORT);
	d.sin_addr.S_un.S_addr = INADDR_BROADCAST;
	const char* req = RC_DISC_REQ;
	if (sendto(s, req, static_cast<int>(strlen(req)), 0, (sockaddr*)&d, sizeof(d)) == SOCKET_ERROR)
	{
		closesocket(s);
		return 0;
	}

	ULONGLONG t0 = GetTickCount64();
	while ((int)(GetTickCount64() - t0) < wait_ms)
	{
		fd_set rf;
		FD_ZERO(&rf);
		FD_SET(s, &rf);
		timeval tv;
		const int remaining = wait_ms - static_cast<int>(GetTickCount64() - t0);
		if (remaining <= 0) break;
		tv.tv_sec = remaining / 1000;
		tv.tv_usec = (remaining % 1000) * 1000;
		if (select(0, &rf, NULL, NULL, &tv) <= 0)
			break;
		DiscReply r;
		memset(&r, 0, sizeof(r));
		SOCKADDR_IN from;
		int fl = sizeof(from);
		int n = recvfrom(s, (char*)&r, sizeof(r), 0, (sockaddr*)&from, &fl);
		if (n == static_cast<int>(sizeof(r)) && r.magic == RC_DISC_MAGIC)
		{
			std::string ip = inet_ntoa(from.sin_addr);
			int port = r.port ? (int)r.port : 9999;
			std::string host(r.name, strnlen_s(r.name, sizeof(r.name)));
			DevOut("  [嗅探] 发现被控端 %s:%d  主机名=%s  协议=v%d", ip.c_str(), port, host.c_str(), r.proto);
			DevAddOrUpdate(ip, port, host);
			++found;
		}
	}
	closesocket(s);
	return found;
}

namespace
{
struct SweepContext
{
	const std::string& prefix;
	int port;
	int timeoutMs;
	volatile LONG next = 0;
	volatile LONG found = 0;
};

DWORD WINAPI DevSweepWorker(LPVOID argument)
{
	auto& sweep = *static_cast<SweepContext*>(argument);
	for (;;)
	{
		const LONG index = InterlockedIncrement(&sweep.next);
		if (index > 254)
			break;
		const std::string ip = sweep.prefix + '.' + std::to_string(index);
		const int latency = DevProbe(ip, sweep.port, sweep.timeoutMs);
		if (latency >= 0)
		{
			InterlockedIncrement(&sweep.found);
			DevOut("  [扫描] 在线被控端 %s:%d (%dms)", ip.c_str(), sweep.port, latency);
			DevAddOrUpdate(ip, sweep.port, "");
		}
	}
	return 0;
}
}

int DevTcpSweep(const std::string& prefix, int port, int timeout_ms)
{
	SweepContext sweep = { prefix, port, timeout_ms > 0 ? timeout_ms : 200 };
	HANDLE workers[32] = {};
	int started = 0;
	for (HANDLE& worker : workers)
	{
		worker = CreateThread(nullptr, 0, DevSweepWorker, &sweep, 0, nullptr);
		if (worker)
			++started;
	}
	if (started == 0)
		DevSweepWorker(&sweep);

	for (HANDLE worker : workers)
	{
		if (!worker)
			continue;
		WaitForSingleObject(worker, INFINITE);
		CloseHandle(worker);
	}
	return sweep.found;
}
