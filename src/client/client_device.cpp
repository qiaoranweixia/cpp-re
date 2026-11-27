#include "client_shared.h"
#include <ctime>

/* ---- 设备列表状态(由 client.cpp 移来; 声明见 client_shared.h) ---- */
std::vector<DeviceInfo> g_devs;
CRITICAL_SECTION g_dev_lock;
volatile LONG g_dev_lock_ready = 0;
volatile LONG g_dev_headless = 0;     /* --dev 无头模式 */

void DevEnsureLock()
{
	if (InterlockedCompareExchange(&g_dev_lock_ready, 1, 0) == 0)
		InitializeCriticalSection(&g_dev_lock);
}

void DevOut(const char* fmt, ...)
{
	char msg[1024];
	va_list ap;
	va_start(ap, fmt);
	_vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, ap);
	va_end(ap);
	if (g_dev_headless)
	{
		EnterCriticalSection(&g_dev_lock);
		printf("%s\n", msg);
		fflush(stdout);
		LeaveCriticalSection(&g_dev_lock);
	}
	else
		ConPrint("%s", msg);
}

static std::string DevStorePath()
{
	char buf[MAX_PATH] = { 0 };
	DWORD n = GetEnvironmentVariableA("APPDATA", buf, MAX_PATH);
	std::string dir = (n > 0 && n < MAX_PATH) ? std::string(buf) : ExtExeDir();
	if (!dir.empty() && dir.back() == '\\') dir.pop_back();
	dir += "\\RemoteControl";
	CreateDirectoryA(dir.c_str(), NULL);
	return dir + "\\devices.txt";
}

static void DevSaveRaw()
{
	FILE* fp = NULL;
	if (fopen_s(&fp, DevStorePath().c_str(), "wb") != 0 || fp == NULL) return;
	for (size_t i = 0; i < g_devs.size(); ++i)
		fprintf(fp, "%s|%d|%llu|%s\n", g_devs[i].ip.c_str(), g_devs[i].port,
			(unsigned long long)g_devs[i].last, g_devs[i].name.c_str());
	fclose(fp);
}

static void DevLoad()
{
	DevEnsureLock();
	EnterCriticalSection(&g_dev_lock);
	g_devs.clear();
	FILE* fp = NULL;
	if (fopen_s(&fp, DevStorePath().c_str(), "rb") == 0 && fp != NULL)
	{
		char line[512];
		while (fgets(line, sizeof(line), fp) != NULL)
		{
			std::string s = ExtTrim(line);
			if (s.empty() || s[0] == '#') continue;
			size_t p1 = s.find('|');
			if (p1 == std::string::npos) continue;
			size_t p2 = s.find('|', p1 + 1);
			size_t p3 = (p2 == std::string::npos) ? std::string::npos : s.find('|', p2 + 1);
			DeviceInfo d;
			d.ip = ExtTrim(s.substr(0, p1));
			std::string ps = s.substr(p1 + 1, (p2 == std::string::npos ? s.size() : p2) - p1 - 1);
			d.port = atoi(ps.c_str());
			if (d.port <= 0 || d.port > 65535) d.port = 9999;
			if (p2 != std::string::npos)
			{
				size_t le = (p3 == std::string::npos) ? s.size() : p3;
				d.last = _strtoui64(s.substr(p2 + 1, le - p2 - 1).c_str(), NULL, 10);
			}
			if (p3 != std::string::npos) d.name = ExtTrim(s.substr(p3 + 1));
			if (!d.ip.empty()) g_devs.push_back(d);
		}
		fclose(fp);
	}
	LeaveCriticalSection(&g_dev_lock);
}

int DevFindIndex(const std::string& ip, int port)
{
	for (size_t i = 0; i < g_devs.size(); ++i)
		if (g_devs[i].ip == ip && g_devs[i].port == port) return (int)i;
	return -1;
}

void DevAddOrUpdate(const std::string& ip, int port, const std::string& name)
{
	DevEnsureLock();
	EnterCriticalSection(&g_dev_lock);
	int idx = DevFindIndex(ip, port);
	if (idx < 0)
	{
		DeviceInfo d;
		d.ip = ip; d.port = port; d.name = name; d.online = 1; d.rtt = 0;
		g_devs.push_back(d);
	}
	else
	{
		g_devs[idx].online = 1;
		if (!name.empty()) g_devs[idx].name = name;
	}
	DevSaveRaw();
	LeaveCriticalSection(&g_dev_lock);
}

void DevTouch(const std::string& ip, int port)
{
	DevEnsureLock();
	EnterCriticalSection(&g_dev_lock);
	int idx = DevFindIndex(ip, port);
	if (idx < 0)
	{
		DeviceInfo d; d.ip = ip; d.port = port; d.online = 1;
		g_devs.push_back(d);
		idx = (int)g_devs.size() - 1;
	}
	g_devs[idx].last = (unsigned long long)time(NULL);
	g_devs[idx].online = 1;
	DevSaveRaw();
	LeaveCriticalSection(&g_dev_lock);
}

bool DevResolveTarget(const std::vector<std::string>& a, size_t idx, std::string& ip, int& port)
{
	port = 9999;
	if (idx >= a.size() || a[idx].empty()) return false;
	std::string spec = ExtTrim(a[idx]);
	bool numeric = true;
	for (size_t i = 0; i < spec.size(); ++i)
		if (spec[i] < '0' || spec[i] > '9') { numeric = false; break; }
	if (numeric)   /* 纯数字 = 列表序号 */
	{
		int n = atoi(spec.c_str());
		EnterCriticalSection(&g_dev_lock);
		bool ok = (n >= 1 && n <= (int)g_devs.size());
		if (ok) { ip = g_devs[n - 1].ip; port = g_devs[n - 1].port; }
		LeaveCriticalSection(&g_dev_lock);
		return ok;
	}
	ip = spec;
	size_t c = spec.find(':');
	if (c != std::string::npos)
	{
		ip = spec.substr(0, c);
		int p = atoi(spec.substr(c + 1).c_str());
		if (p > 0 && p < 65536) port = p;
	}
	return !ip.empty();
}

void DevPrintList(bool probe)
{
	DevEnsureLock();
	std::vector<DeviceInfo> list;
	EnterCriticalSection(&g_dev_lock);
	list = g_devs;
	LeaveCriticalSection(&g_dev_lock);

	if (probe)
	{
		for (size_t i = 0; i < list.size(); ++i)
		{
			list[i].rtt = DevProbe(list[i].ip, list[i].port, 400);
			list[i].online = (list[i].rtt >= 0) ? 1 : 0;
			EnterCriticalSection(&g_dev_lock);
			int idx = DevFindIndex(list[i].ip, list[i].port);
			if (idx >= 0) { g_devs[idx].rtt = list[i].rtt; g_devs[idx].online = list[i].online; }
			LeaveCriticalSection(&g_dev_lock);
		}
	}

	DevOut("");
	if (list.empty())
	{
		DevOut("  (设备列表为空) 可用 dev add <ip[:port]> [名称] 添加, 或 dev sniff 自动发现局域网被控端");
		return;
	}
	DevOut("  序号 设备地址                 状态      延迟     最后连接             备注");
	DevOut("  --------------------------------------------------------------------------------");
	for (size_t i = 0; i < list.size(); ++i)
	{
		std::string st;
		if (list[i].rtt >= 0) st = "在线";
		else if (list[i].online == 0) st = "离线";
		else if (list[i].online == 1) st = probe ? "离线" : "在线";
		else st = "未知";
		char rttb[24] = "-";
		if (list[i].rtt >= 0) sprintf_s(rttb, "%dms", list[i].rtt);
		char lastb[40] = "-";
		if (list[i].last != 0)
		{
			time_t t = (time_t)list[i].last;
			struct tm tmv;
			if (localtime_s(&tmv, &t) == 0)
				strftime(lastb, sizeof(lastb), "%Y-%m-%d %H:%M:%S", &tmv);
		}
		bool cur = (g_connected != 0) && (strcmp(g_ip, list[i].ip.c_str()) == 0) && (g_port == list[i].port);
		char addr[96];
		sprintf_s(addr, "%s:%d", list[i].ip.c_str(), list[i].port);
		DevOut("  %-4d %-22s %-8s %-8s %-20s %s%s", (int)i + 1,
			addr, st.c_str(), rttb, lastb, list[i].name.c_str(), cur ? "  <== 当前连接" : "");
	}
}

void DevConnectTo(const std::string& ip, int port)
{
	if (g_connected || ClientConnectionPending())
		DisconnectClient();
	strncpy_s(g_ip, ip.c_str(), _TRUNCATE);
	g_port = port;
	if (g_hwnd != NULL)
	{
		SetWindowTextA(GetDlgItem(g_hwnd, IDC_EDIT_IP), g_ip);
		char pb[16];
		sprintf_s(pb, "%d", port);
		SetWindowTextA(GetDlgItem(g_hwnd, IDC_EDIT_PORT), pb);
		DoConnect();          /* 读取上面刚写入的 IP/端口 并连接 */
	}
	else
	{
		SOCKET s = ConnectTo(g_ip, g_port);
		if (s != INVALID_SOCKET && SetClientSocket(s))
		{
			g_last_hb = GetTickCount64();
			SetConnected(true);
			SendCmdPacket(CMD_TESTCONNECT, NULL, 0);
			RequestServerHello();
		}
		else if (s != INVALID_SOCKET)
			closesocket(s);
	}
	if (g_connected)
	{
		DevOut("  已连接: %s:%d", g_ip, g_port);
		DevTouch(ip, port);
	}
	else
		DevOut("  连接失败: %s:%d (被控端是否在运行? 用 dev probe 检查)", ip.c_str(), port);
}

void DevHelp()
{
	DevOut("设备列表命令:");
	DevOut("  dev | dev list            列出历史设备并实时探测在线状态");
	DevOut("  dev fast                  只列历史设备(不探测, 快)");
	DevOut("  dev add <ip[:port]> [名]  添加/更新设备(端口默认 9999)");
	DevOut("  dev del <序号|ip[:port]>  删除设备");
	DevOut("  dev probe <序号|ip[:port]> 探测指定设备在线状态");
	DevOut("  dev sniff [秒]            广播嗅探局域网被控端(默认 2 秒)");
	DevOut("  dev scan [网段前缀] [端口] 扫描网段(默认本机网段/9999)");
	DevOut("  dev connect <序号|地址>   切换到该设备(自动断开重连)");
	DevOut("  dev clear                 清空设备列表");
	DevOut("  提示: 无头用法 client.exe --dev \"list|sniff|scan 192.168.1|connect 1\"");
}

void DevCommand(std::vector<std::string>& a)
{
	DevEnsureLock();
	std::string sub = (a.size() > 1) ? ExtLower(a[1]) : std::string("list");
	DevLoad();

	if (sub == "help" || sub == "?" || sub == "-h")
	{
		DevHelp();
		return;
	}
	if (sub == "list" || sub == "ls" || sub == "show" || sub == "stat" || sub == "status")
	{
		DevOut("  正在探测 %d 个历史设备...", (int)g_devs.size());
		DevPrintList(true);
		return;
	}
	if (sub == "fast" || sub == "cached")
	{
		DevPrintList(false);
		return;
	}
	if (sub == "clear")
	{
		EnterCriticalSection(&g_dev_lock);
		g_devs.clear();
		DevSaveRaw();
		LeaveCriticalSection(&g_dev_lock);
		DevOut("  设备列表已清空");
		return;
	}
	if (sub == "add")
	{
		if (a.size() < 3) { DevOut("  用法: dev add <ip[:port]> [备注名]"); return; }
		std::string ip;
		int port = 9999;
		std::string spec = ExtTrim(a[2]);
		ip = spec;
		size_t c = spec.find(':');
		if (c != std::string::npos)
		{
			ip = spec.substr(0, c);
			int p = atoi(spec.substr(c + 1).c_str());
			if (p > 0 && p < 65536) port = p;
		}
		if (ip.empty()) { DevOut("  非法地址"); return; }
		std::string nm = (a.size() > 3) ? a[3] : std::string();
		DevAddOrUpdate(ip, port, nm);
		DevOut("  已添加: %s:%d %s", ip.c_str(), port, nm.c_str());
		DevPrintList(false);
		return;
	}
	if (sub == "del" || sub == "rm" || sub == "remove" || sub == "delete")
	{
		std::string ip;
		int port = 9999;
		if (!DevResolveTarget(a, 2, ip, port)) { DevOut("  用法: dev del <序号|ip[:port]>"); return; }
		EnterCriticalSection(&g_dev_lock);
		int idx = DevFindIndex(ip, port);
		if (idx >= 0)
		{
			g_devs.erase(g_devs.begin() + idx);
			DevSaveRaw();
		}
		LeaveCriticalSection(&g_dev_lock);
		if (idx >= 0) DevOut("  已删除: %s:%d", ip.c_str(), port);
		else DevOut("  未找到: %s:%d", ip.c_str(), port);
		DevPrintList(false);
		return;
	}
	if (sub == "probe" || sub == "ping")
	{
		if (a.size() < 3 || ExtLower(a[2]) == "all")
		{
			DevOut("  正在探测全部历史设备...");
			DevPrintList(true);
			return;
		}
		std::string ip;
		int port = 9999;
		if (!DevResolveTarget(a, 2, ip, port)) { DevOut("  用法: dev probe <序号|ip[:port]>"); return; }
		int ms = DevProbe(ip, port, 800);
		EnterCriticalSection(&g_dev_lock);
		int idx = DevFindIndex(ip, port);
		if (idx >= 0) { g_devs[idx].rtt = ms; g_devs[idx].online = (ms >= 0) ? 1 : 0; }
		LeaveCriticalSection(&g_dev_lock);
		if (ms >= 0) DevOut("  %s:%d 在线 (延迟 %dms)", ip.c_str(), port, ms);
		else DevOut("  %s:%d 离线/不可达", ip.c_str(), port);
		return;
	}
	if (sub == "sniff" || sub == "discover" || sub == "udp")
	{
		int sec = (a.size() > 2) ? atoi(a[2].c_str()) : 2;
		if (sec <= 0 || sec > 30) sec = 2;
		DevOut("  正在广播嗅探局域网被控端 (%d 秒)...", sec);
		int f = DevUdpDiscover(sec * 1000);
		DevOut("  嗅探完成: 发现 %d 个被控端", f);
		DevPrintList(false);
		return;
	}
	if (sub == "scan" || sub == "sweep")
	{
		std::vector<std::string> pres;
		int port = 9999;
		if (a.size() > 2) pres.push_back(ExtTrim(a[2]));
		if (a.size() > 3)
		{
			int p = atoi(a[3].c_str());
			if (p > 0 && p < 65536) port = p;
		}
		if (pres.empty())
		{
			pres = DevLocalPrefixes();
			if (pres.empty())
			{
				DevOut("  无法自动获取本机网段, 请手动指定: dev scan 192.168.1 [端口]");
				return;
			}
		}
		int total = 0;
		for (size_t i = 0; i < pres.size(); ++i)
		{
			DevOut("  正在扫描网段 %s.1-254 (端口 %d, 32 线程)...", pres[i].c_str(), port);
			int f = DevTcpSweep(pres[i], port, 300);
			DevOut("  网段 %s.* 扫描完成: 发现 %d 个在线被控端", pres[i].c_str(), f);
			total += f;
		}
		DevOut("  扫描合计: %d 个", total);
		DevPrintList(false);
		return;
	}
	if (sub == "connect" || sub == "conn" || sub == "use" || sub == "open")
	{
		std::string ip;
		int port = 9999;
		if (!DevResolveTarget(a, 2, ip, port)) { DevOut("  用法: dev connect <序号|ip[:port]>"); return; }
		DevConnectTo(ip, port);
		return;
	}
	DevOut("  未知设备子命令: %s  (dev help 查看用法)", sub.c_str());
}

int DevHeadlessMain(const std::string& argsIn)
{
	std::string args;
	for (size_t i = 0; i < argsIn.size(); ++i)
		if (argsIn[i] != '"') args += argsIn[i];
	std::vector<std::string> a;
	a.push_back("dev");
	std::vector<std::string> rest = ExtSplit(args);
	for (size_t i = 0; i < rest.size(); ++i) a.push_back(rest[i]);
	DevCommand(a);
	return 0;
}

