#include "agent_common.h"
#include "rc_service.h"
#include "agent_session.h"
#include "agent_screen.h"
#include "agent_input.h"
#include "agent_fs.h"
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
#include <shellapi.h>
#include <atlimage.h>
#include <objidl.h>
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")



bool InstallAutostart()
{
	char exe[MAX_PATH] = { 0 };
	GetModuleFileNameA(NULL, exe, MAX_PATH);
	char portArg[32] = { 0 };
	/* v14: Run 键写 --backup —— 兜底实例发现主实例已在跑就安静退出, 绝不抢端口/降级 */
	sprintf_s(portArg, " --port %d --backup", Sess().port);
	std::string val = "\"";
	val += exe;
	val += "\"";
	val += portArg;

	HKEY hKey = NULL;
	if (RegCreateKeyExA(HKEY_CURRENT_USER, RC_RUN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) != ERROR_SUCCESS)
		return false;
	LONG r = RegSetValueExA(hKey, RC_RUN_NAME, 0, REG_SZ, (const BYTE*)val.c_str(), (DWORD)val.size() + 1);
	RegCloseKey(hKey);
	Log("install autostart: %s (%s)", r == ERROR_SUCCESS ? "OK" : "FAIL", val.c_str());
	return r == ERROR_SUCCESS;
}

bool UninstallAutostart()
{
	HKEY hKey = NULL;
	if (RegOpenKeyExA(HKEY_CURRENT_USER, RC_RUN_KEY, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
		return false;
	LONG r = RegDeleteValueA(hKey, RC_RUN_NAME);
	RegCloseKey(hKey);
	Log("uninstall autostart: %s", r == ERROR_SUCCESS ? "OK" : "FAIL(not found)");
	return true;
}

bool RunHiddenWait(const char* cmdline, DWORD timeoutMs)
{
	STARTUPINFOA si;
	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESHOWWINDOW;
	si.wShowWindow = SW_HIDE;
	PROCESS_INFORMATION pi;
	memset(&pi, 0, sizeof(pi));
	std::string cl(cmdline);
	if (!CreateProcessA(NULL, &cl[0], NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
		return false;
	WaitForSingleObject(pi.hProcess, timeoutMs);
	DWORD code = 1;
	GetExitCodeProcess(pi.hProcess, &code);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return code == 0;
}

bool BuildAutostartCmd(char* taskTarget, size_t cap)
{
	char exe[MAX_PATH] = { 0 };
	GetModuleFileNameA(NULL, exe, MAX_PATH);
	sprintf_s(taskTarget, cap, "\"%s\" --port %d", exe, Sess().port);
	return true;
}

bool InstallAutostartTask()
{
	char tr[MAX_PATH + 64] = { 0 };
	BuildAutostartCmd(tr, sizeof(tr));
	char exe[MAX_PATH] = { 0 };
	GetModuleFileNameA(NULL, exe, MAX_PATH);
	char cmd[1200] = { 0 };
	/* /TR 的值本身要带引号: 必须写成 \"...\", 直接写 ""..."" 会被 cmd 解析坏, schtasks 就 FAIL */
	sprintf_s(cmd, "schtasks.exe /Create /TN \"%s\" /TR \"\\\"%s\\\" --port %d\" /SC ONLOGON /RL HIGHEST /F",
		RC_TASK_NAME, exe, Sess().port);
	bool ok = RunHiddenWait(cmd, 20000);
	Log("install autostart task: %s (%s)", ok ? "OK" : "FAIL", tr);
	return ok;
}

bool UninstallAutostartTask()
{
	char cmd[512] = { 0 };
	sprintf_s(cmd, "schtasks.exe /Delete /TN \"%s\" /F", RC_TASK_NAME);
	bool ok = RunHiddenWait(cmd, 20000);
	Log("uninstall autostart task: %s", ok ? "OK" : "FAIL(not found)");
	return ok;
}

bool AutostartTaskExists()
{
	char cmd[512] = { 0 };
	sprintf_s(cmd, "schtasks.exe /Query /TN \"%s\"", RC_TASK_NAME);
	return RunHiddenWait(cmd, 20000);
}

bool RunValueExists()
{
	HKEY hKey = NULL;
	if (RegOpenKeyExA(HKEY_CURRENT_USER, RC_RUN_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
		return false;
	DWORD sz = 0, type = 0;
	bool found = (RegQueryValueExA(hKey, RC_RUN_NAME, NULL, &type, NULL, &sz) == ERROR_SUCCESS);
	RegCloseKey(hKey);
	return found;
}

void StopRunningInstance(int port)
{
	char name[128];
	sprintf_s(name, "Global\\RemoteControlAgentStop_%d", port);
	HANDLE ev = OpenEventA(EVENT_MODIFY_STATE, FALSE, name);
	if (ev == NULL)
	{
		/* 兼容 v2.0 早期版本的无端口命名 */
		ev = OpenEventA(EVENT_MODIFY_STATE, FALSE, "Global\\RemoteControlAgentStop");
	}
	if (ev != NULL)
	{
		SetEvent(ev);
		CloseHandle(ev);
		Log("stop signal sent to running agent (port=%d)", port);
	}
	else
	{
		Log("no running agent found (port=%d)", port);
	}
}

int KillOtherAgentProcesses()

{

	DWORD me = GetCurrentProcessId();

	int killed = 0;

	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);

	if (snap == INVALID_HANDLE_VALUE)

	{

		Log("takeover: snapshot failed (%u)", GetLastError());

		return 0;

	}

	PROCESSENTRY32W pe;

	memset(&pe, 0, sizeof(pe));

	pe.dwSize = sizeof(pe);

	BOOL ok = Process32FirstW(snap, &pe);

	while (ok)

	{

		if (pe.th32ProcessID != 0 && pe.th32ProcessID != me && pe.th32ProcessID != 4)

		{

			wchar_t low[MAX_PATH] = { 0 };

			wcsncpy_s(low, pe.szExeFile, _TRUNCATE);

			CharLowerW(low);

			if (wcsstr(low, L"remotecontrol") != NULL || wcsstr(low, L"被控端") != NULL)

			{

				HANDLE hp = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);

				if (hp != NULL)

				{

					if (TerminateProcess(hp, 0))

					{

						WaitForSingleObject(hp, 2000);

						Log("takeover: terminated old agent pid=%u", pe.th32ProcessID);

						++killed;

					}

					CloseHandle(hp);

				}

			}

		}

		ok = Process32NextW(snap, &pe);

	}

	CloseHandle(snap);

	return killed;



}

void RefreshAutostartIfPresent(int port)
{
	Sess().port = port;
	/* v8: 自启项若是计划任务形式, 同步刷新其中的 exe 路径与端口(否则开机还启动旧版本) */
	if (AutostartTaskExists())
	{
		char tr[MAX_PATH + 64] = { 0 };
		BuildAutostartCmd(tr, sizeof(tr));
		/* v14 修复: schtasks /Change 不支持 /TR(实测报「拒绝访问」, 任务里的路径根本没变),
		   所以开机仍然拉起旧目录里的 exe —— 表现就是「换了新版本, 重启后新功能全没了」。
		   正确做法: 用 /Create ... /F 重建同名任务, 它会覆盖并更新 /TR 指向当前 exe。 */
		bool refreshOk = InstallAutostartTask();
		Log("autostart task refresh: %s (port %d, target %s)",
			refreshOk ? "OK" : "FAIL(需要管理员权限, 任务可能仍指向旧 exe)", port, tr);
	}
	/* v14: 双保险 —— 计划任务被安全软件拦截/被误删时, HKCU\\Run 仍能拉起诉一个 --backup
	   兜底实例(普通权限: 能连上/能看屏幕/能传文件), 保证「至少连得上」。 */
	InstallAutostart();

	HKEY hKey = NULL;

	if (RegOpenKeyExA(HKEY_CURRENT_USER, RC_RUN_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)

		return;

	char cur[MAX_PATH * 2] = { 0 };

	DWORD sz = sizeof(cur);

	DWORD type = 0;

	if (RegQueryValueExA(hKey, RC_RUN_NAME, NULL, &type, (BYTE*)cur, &sz) != ERROR_SUCCESS)

	{

		RegCloseKey(hKey);

		return;

	}

	char exe[MAX_PATH] = { 0 };

	GetModuleFileNameA(NULL, exe, MAX_PATH);

	char want[MAX_PATH * 2] = { 0 };

	/* 必须和 InstallAutostart() 写的内容一致(带 --backup), 否则这里会把 --backup 抹掉 */
	sprintf_s(want, "\"%s\" --port %d --backup", exe, port);

	if (_stricmp(cur, want) != 0)

	{

		LONG r = RegSetValueExA(hKey, RC_RUN_NAME, 0, REG_SZ, (const BYTE*)want, (DWORD)strlen(want) + 1);

		Log("autostart refreshed: %s (rc=%d)", want, (int)r);

	}

	RegCloseKey(hKey);

}

void EnsureFirewallRule()
{
	char exe[MAX_PATH] = { 0 };
	if (!GetModuleFileNameA(NULL, exe, MAX_PATH))
		return;
	char cmd[1400];
	snprintf(cmd, sizeof(cmd),
		"cmd /c netsh advfirewall firewall delete rule name=\"RemoteControlAgent\" >nul 2>&1"
		" & netsh advfirewall firewall add rule name=\"RemoteControlAgent\" dir=in action=allow program=\"%s\" enable=yes profile=any",
		exe);
	RunHiddenWait(cmd);
	Log("firewall: inbound rule ensured for %s", exe);
}

const char* PrivState()
{
	static char s[64] = { 0 };
	HANDLE tok = NULL;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
		return "unknown";
	DWORD cb = 0;
	TOKEN_ELEVATION te;
	memset(&te, 0, sizeof(te));
	bool elev = GetTokenInformation(tok, TokenElevation, &te, sizeof(te), &cb) && te.TokenIsElevated;
	const char* il = "unknown";
	DWORD need = 0;
	GetTokenInformation(tok, TokenIntegrityLevel, NULL, 0, &need);
	if (need > 0 && need < 4096)
	{
		char buf[4096];
		if (GetTokenInformation(tok, TokenIntegrityLevel, buf, need, &need))
		{
			TOKEN_MANDATORY_LABEL* ml = (TOKEN_MANDATORY_LABEL*)buf;
			DWORD cnt = *GetSidSubAuthorityCount(ml->Label.Sid);
			DWORD rc = *GetSidSubAuthority(ml->Label.Sid, cnt - 1);
			if (rc >= SECURITY_MANDATORY_SYSTEM_RID)       il = "SYSTEM";
			else if (rc >= SECURITY_MANDATORY_HIGH_RID)    il = "HIGH";
			else if (rc >= SECURITY_MANDATORY_MEDIUM_RID)  il = "MEDIUM";
			else                                           il = "LOW";
		}
	}
	CloseHandle(tok);
	sprintf_s(s, "%s/%s", elev ? "elevated" : "NOT-elevated", il);
	return s;
}

bool InstallAutostartAll()
{
	if (InstallAutostartTask())
		return true;
	return InstallAutostart();   /* 回退: HKCU\...\Run */
}

void UninstallAutostartAll()
{
	UninstallAutostartTask();
	UninstallAutostart();
}

void HandleAutostart(Packet* p)
{
	int op = 2;
	if (p->header.body_len >= (int)sizeof(int))
		memcpy(&op, p->body, sizeof(int));

	std::string msg;
	if (!FileRoot().empty() && (op == 0 || op == 1))
	{
		msg = "err: --root 模式下不可修改开机自启\r\n";
	}
	else if (op == 1)
	{
		if (InstallAutostartTask())
			msg = "ok: 开机自启已开启【计划任务: 登录后以管理员权限运行, 不弹 UAC】\r\n";
		else if (InstallAutostart())
			msg = "warn: 计划任务创建失败, 已回退为注册表自启(普通权限; 建议以管理员运行被控端后重试)\r\n";
		else
			msg = "err: 开启失败(计划任务与注册表均写入失败, 是否以管理员运行?)\r\n";
	}
	else if (op == 0)
	{
		bool t = UninstallAutostartTask();
		bool u = UninstallAutostart();
		msg = (t || u) ? "ok: 开机自启已关闭(计划任务与注册表项已清理)\r\n"
		               : "warn: 未发现已注册的自启项\r\n";
	}
	else
	{
		bool t = AutostartTaskExists();
		bool u = RunValueExists();
		if (t)      msg = "status: 开机自启 = 已开启【计划任务 / 最高权限】\r\n";
		else if (u) msg = "status: 开机自启 = 已开启【注册表 Run / 普通权限】\r\n";
		else        msg = "status: 开机自启 = 未开启\r\n";
		char tr[MAX_PATH + 64] = { 0 };
		BuildAutostartCmd(tr, sizeof(tr));
		msg += std::string("        自启命令: ") + tr + "\r\n";
	}
	SendText(Sess().clientSock, CMD_AUTOSTART_RES, msg);
	Log("autostart op=%d", op);
}

bool RcIsElevatedNow()
{
	HANDLE tok = NULL;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
	TOKEN_ELEVATION te; DWORD sz = sizeof(te); bool ok = false;
	if (GetTokenInformation(tok, TokenElevation, &te, sz, &sz)) ok = (te.TokenIsElevated != 0);
	CloseHandle(tok);
	return ok;
}

bool RcStrHasNoCase(const char* hay, const char* needle)
{
	if (hay == NULL || needle == NULL || needle[0] == 0) return false;
	size_t nl = strlen(needle);
	for (const char* q = hay; *q; ++q)
		if (_strnicmp(q, needle, nl) == 0) return true;
	return false;
}

bool RcRunKeyPointsTo(const char* exe)
{
	HKEY h = NULL;
	if (RegOpenKeyExA(HKEY_CURRENT_USER, RC_RUN_KEY, 0, KEY_QUERY_VALUE, &h) != ERROR_SUCCESS) return false;
	char buf[1024] = { 0 }; DWORD sz = sizeof(buf) - 1, type = 0;
	LONG r = RegQueryValueExA(h, RC_RUN_NAME, NULL, &type, (BYTE*)buf, &sz);
	RegCloseKey(h);
	if (r != ERROR_SUCCESS) return false;
	return RcStrHasNoCase(buf, exe);
}

bool RcTaskExists()
{
	char cmd[512] = { 0 };
	sprintf_s(cmd, "schtasks.exe /Query /TN \"%s\"", RC_TASK_NAME);
	return RunHiddenWait(cmd, 15000);
}

bool RcAllCurrent()
{
	char exe[MAX_PATH] = { 0 };
	GetModuleFileNameA(NULL, exe, MAX_PATH);
	bool svc = RCService_PointsTo(exe);
	bool run = RcRunKeyPointsTo(exe);
	Log("v18 selfcheck: service->this=%d run->this=%d", svc ? 1 : 0, run ? 1 : 0);
	return svc && run;
}

RcDeployResult RcDoDeploy()
{
	RcDeployResult r; r.svc = false; r.task = false; r.run = false;
	char exe[MAX_PATH] = { 0 };
	GetModuleFileNameA(NULL, exe, MAX_PATH);
	Log("v18 deploy: start (exe=%s, port=%d)", exe, Sess().port);
	r.svc  = RCService_Install(exe, Sess().port);
	r.task = InstallAutostartTask();
	InstallAutostart();
	/* 复验: 以"配置里到底指向谁"为准, 而不是以 API 返回值 */
	r.svc = RCService_PointsTo(exe);
	r.run = RcRunKeyPointsTo(exe);
	Log("v18 deploy result: service=%d task=%d run=%d", r.svc ? 1 : 0, r.task ? 1 : 0, r.run ? 1 : 0);
	return r;
}

void RcNotify(const RcDeployResult& r)
{
	if (r.svc && r.run)
	{
		MessageBoxA(NULL,
			"开机自启已装好 —— 以后每次开机都会自动启动, 不用再点任何东西。\n\n"
			"三层保险:\n"
			"  1. Windows 服务 (开机即起, 进程被结束 5 秒内自动恢复)\n"
			"  2. 计划任务 (登录时以管理员权限启动)\n"
			"  3. 注册表 Run (兜底)\n\n"
			"被控端现在已经在运行了, 可以直接连接。",
			"RemoteControl 被控端 — 自启安装成功", MB_OK | MB_ICONINFORMATION);
	}
	else
	{
		char msg[640] = { 0 };
		sprintf_s(msg,
			"开机自启只装上了一部分(可能被安全软件拦了):\n\n"
			"  服务: %s\n  计划任务: %s\n  注册表 Run: %s\n\n"
			"被控端现在可以正常使用, 但重启后可能不会自动启动。\n"
			"详细日志: %%ProgramData%%\\RemoteControl\\agent.log",
			r.svc ? "OK" : "失败", r.task ? "OK" : "失败", r.run ? "OK" : "失败");
		MessageBoxA(NULL, msg, "RemoteControl 被控端", MB_OK | MB_ICONWARNING);
	}
}

bool RcSelfElevate()
{
	char exe[MAX_PATH] = { 0 };
	GetModuleFileNameA(NULL, exe, MAX_PATH);
	char args[128] = { 0 };
	sprintf_s(args, "--deploy --port %d", Sess().port);
	HINSTANCE h = ShellExecuteA(NULL, "runas", exe, args, NULL, SW_SHOWNORMAL);
	if ((INT_PTR)h > 32)
	{
		Log("v17 deploy: elevated setup instance launched (one-time UAC), this instance exits");
		return true;
	}
	Log("v17 deploy: elevation denied (%d), continue WITHOUT service", (int)(INT_PTR)h);
	return false;
}


/* 单参数重载: 命令行模式(无超时) */
void RunHiddenWait(const char* cmdline)
{
	char buf[2048];
	snprintf(buf, sizeof(buf), "%s", cmdline);
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	memset(&pi, 0, sizeof(pi));
	if (!CreateProcessA(NULL, buf, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
		return;
	WaitForSingleObject(pi.hProcess, 8000);
	CloseHandle(pi.hProcess);
	CloseHandle(pi.hThread);
}
