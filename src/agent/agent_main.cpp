#include "agent_common.h"
#include "agent_session.h"
#include "agent_screen.h"
#include "agent_input.h"
#include "agent_paths.h"
#include "agent_clip.h"
#include "agent_deploy.h"
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <vector>
#include <map>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <tlhelp32.h>
#include "rc_service.h"
#include <shellapi.h>
#include <atlimage.h>
#include <objidl.h>
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")


std::vector<std::string> SplitArgs(LPSTR cmdline)
{
	std::vector<std::string> out;
	std::string cur;
	bool inQuote = false;
	for (char* p = cmdline; *p; ++p)
	{
		if (*p == '"') { inQuote = !inQuote; continue; }
		if ((*p == ' ' || *p == '\t') && !inQuote)
		{
			if (!cur.empty()) { out.push_back(cur); cur.clear(); }
			continue;
		}
		cur.push_back(*p);
	}
	if (!cur.empty())
		out.push_back(cur);
	return out;
}

bool ParseArgs(LPSTR cmdline, Options& o)
{
	std::vector<std::string> a = SplitArgs(cmdline);
	for (size_t i = 0; i < a.size(); ++i)
	{
		const std::string& s = a[i];
		if (s == "--port" && i + 1 < a.size())      o.port = atoi(a[++i].c_str());
		else if (s == "--console")                  o.console = true;
		else if (s == "--install")                  o.install = true;
		else if (s == "--uninstall")                o.uninstall = true;
		else if (s == "--stop")                     o.stop = true;
		else if (s == "--keep-old")                 o.keepOld = true;
		else if (s == "--backup")                   o.backup = true;
		else if (s == "--svc")                      o.svc = true;
		else if (s == "--deploy")                   o.deploy = true;

		else if (s == "--log" && i + 1 < a.size())  o.log = a[++i];
		else if (s == "--root")
		{
			if (i + 1 == a.size() || a[i + 1].rfind("--", 0) == 0)
				return false;
			o.root = a[++i];
		}
	}
	return true;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLineW, int nCmdShow)
{
	/* DPI 感知必须在任何 GetSystemMetrics / 输入注入之前设置好:
	   否则鼠标坐标会被系统 DPI 虚拟化缩放, 出现"点不准/右键菜单跑偏"。 */
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	InitializeCriticalSection(&Sess().sendLock);
	InitializeCriticalSection(&Sess().logLock);
	InitializeCriticalSection(&Clip().lock);      /* v9: 剪贴板通道 */
	Clip().lastSeq = GetClipboardSequenceNumber();
	Log("=== agent start (dpi aware) ===");

	/* 宽字符命令行 -> ANSI，便于统一解析 */
	char cmdlineA[2048] = { 0 };
	if (lpCmdLineW != NULL)
		WideCharToMultiByte(CP_ACP, 0, lpCmdLineW, -1, cmdlineA, sizeof(cmdlineA) - 1, NULL, NULL);

	Options opt;
	if (!ParseArgs(cmdlineA, opt))
		return 2;
	Sess().console = opt.console;
	SetFileRoot(opt.root);
	Sess().logPath = opt.log.empty() ? DefaultLogPath() : opt.log;
	const bool scopedFiles = !opt.root.empty();
	if (scopedFiles && (opt.install || opt.deploy || opt.svc))
	{
		Log("--root is incompatible with service or autostart installation");
		return 2;
	}

	/* v17: --svc —— 由 SCM 启动的守护模式。它只负责把被控端投递到交互式会话;
	   session 0 里没有桌面, 所以守护本身不抓屏、不注入键鼠。 */
	if (opt.svc)
	{
		char self[MAX_PATH] = { 0 };
		GetModuleFileNameA(NULL, self, MAX_PATH);
		char sdir[MAX_PATH] = { 0 };
		strcpy_s(sdir, self);
		char* sp = strrchr(sdir, '\\');
		if (sp) *sp = 0;
		RCService_SetLogDir(sdir);
		bool okSvc = RCService_Entry(self, opt.port);
		return okSvc ? 0 : 1;
	}

	if (Sess().console)
	{
		if (!AttachConsole(ATTACH_PARENT_PROCESS))
			AllocConsole();
		FILE* dummy = NULL;
		freopen_s(&dummy, "CONOUT$", "w", stdout);
		printf("RemoteControl Agent v2.0 (console mode)\n");
	}

	Log("===== RemoteControl Agent v2.0 =====");
	Log("log=%s port=%d root=%s", Sess().logPath.c_str(), opt.port, FileRoot().empty() ? "(full disk)" : FileRoot().c_str());
	Log("privilege: %s (elevated/HIGH 才能操作任务管理器等提权窗口)", PrivState());
	EnsureFirewallRule();   /* v11-fix: 跨机连接需放行防火墙入站 */

	Sess().port = opt.port;

	/* v17: 双击即用 —— 缺哪层补哪层; 需要时自举一次管理员授权(仅第一次)。
	   之后这台机器就再也不用管了: 服务开机即起, 进程被杀 5 秒内自愈。 */
	if (!scopedFiles && !opt.install && !opt.uninstall && !opt.stop && !opt.backup && !opt.svc)
	{
		if (opt.deploy)
		{
			/* 已提权的部署实例: 装齐三层 -> 告知结果 -> 继续作为主实例常驻 */
			RcDeployResult res = RcDoDeploy();
			RcNotify(res);
		}
		else if (!RcAllCurrent())
		{
			if (RcIsElevatedNow())
			{
				RcDeployResult res = RcDoDeploy();
				RcNotify(res);
			}
			else if (RcSelfElevate())
			{
				return 0;   /* 交给提权实例完成部署并常驻 */
			}
			else
			{
				/* UAC 被拒也不能什么都不做: Run 键无需管理员, 先保证用户级自启 */
				InstallAutostart();
				Log("v18: elevation denied -> user-level autostart (HKCU Run) written as fallback");
			}
		}
	}

	if (opt.install)
	{
		RcDoDeploy();
		return 0;
	}
	if (opt.uninstall) { UninstallAutostartTask(); UninstallAutostart(); RCService_Remove(); return 0; }
	if (opt.stop)      { StopRunningInstance(opt.port); return 0; }

	/* 单实例: 同一端口已有实例在运行 → 默认自动结束旧实例并接管(方便直接用新版本替换);

	   加 --keep-old 保持旧行为(直接退出); 不同端口可并存。 */

	char mutexName[128];

	sprintf_s(mutexName, "Global\\RemoteControlAgent_Mutex_%d", opt.port);

	HANDLE mutex = CreateMutexA(NULL, FALSE, mutexName);
	const DWORD mutexErr = GetLastError();

	/* Global\\ 对象由高权限实例创建时, 普通用户 CreateMutex 会 ACCESS_DENIED ——
	   这同样说明"已有实例", 绝不能当成"没人在跑"去抢端口。 */
	bool tookOver = (mutex != NULL && mutexErr != ERROR_ALREADY_EXISTS);

	if (!tookOver)

	{

		if (opt.backup)
		{
			/* v14: Run 键兜底实例 —— 主实例(计划任务/提权)已在跑, 本实例安静退出 */
			Log("backup instance: primary agent already running on port %d, exit", opt.port);
			return 0;
		}
		if (opt.keepOld)

		{

			Log("another instance is running on port %d, exit (--keep-old)", opt.port);

			return 0;

		}

		/* v17: 非提权实例绝不"接管"已在跑的实例 —— 否则双击一下就把
		   管理员权限的被控端换成普通权限的, 任务管理器点不动。 */
		if (!RcIsElevatedNow())
		{
			Log("another instance already running on port %d; this non-elevated instance exits", opt.port);
			if (!opt.console)
				MessageBoxA(NULL, "被控端已经在运行了(端口 9999),无需重复启动。\n"
					"本机每次开机都会自动启动它。", "RemoteControl 被控端", MB_OK | MB_ICONINFORMATION);
			return 0;
		}
		Log("another instance on port %d detected, taking over", opt.port);

		StopRunningInstance(opt.port);

		for (int i = 0; i < 40 && !tookOver; ++i)

		{

			Sleep(100);

			if (mutex != NULL)

				CloseHandle(mutex);

			mutex = CreateMutexA(NULL, FALSE, mutexName);

			tookOver = (mutex != NULL && GetLastError() != ERROR_ALREADY_EXISTS);

		}

		if (!tookOver)

		{

			int n = KillOtherAgentProcesses();

			Log("takeover: force killed %d process(es)", n);

			Sleep(500);

			if (mutex != NULL)

				CloseHandle(mutex);

			mutex = CreateMutexA(NULL, FALSE, mutexName);

			tookOver = (mutex != NULL && GetLastError() != ERROR_ALREADY_EXISTS);

		}

		if (!tookOver)

		{

			Log("takeover failed: another instance still holds port %d, exit", opt.port);

			return 0;

		}

		Log("takeover done: old agent replaced (port %d)", opt.port);

	}

	if (!scopedFiles)
		RefreshAutostartIfPresent(opt.port);

	char stopName[128];
	sprintf_s(stopName, "Global\\RemoteControlAgentStop_%d", opt.port);
	Sess().stopEvent = CreateEventA(NULL, TRUE, FALSE, stopName);
	if (Sess().stopEvent != NULL)
	{
		HANDLE h = CreateThread(NULL, 0, StopWatcherThread, NULL, 0, NULL);
		if (h != NULL)
			CloseHandle(h);
	}

	if (!InitListen(opt.port))
	{
		Log("init network failed, exit");
		return -1;
	}

	/* 局域网发现: UDP 监听线程 (供控制端广播嗅探) */
	Sess().discPort = opt.port;
	{
		HANDLE hd = CreateThread(NULL, 0, DiscThread, NULL, 0, NULL);
		if (hd != NULL) CloseHandle(hd);
		else Log("discover: create thread failed");
	}

	/* v9: 剪贴板同步监听(轮询 GetClipboardSequenceNumber) */
	{
		HANDLE hc = CreateThread(NULL, 0, ClipWatchThread, NULL, 0, NULL);
		if (hc != NULL) CloseHandle(hc);
		else Log("clip: create watch thread failed");
	}

	AcceptLoop(opt.port);

	WSACleanup();
	Log("agent exited");
	return 0;
}

