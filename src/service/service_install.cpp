#include "service_internal.h"
#include <cstdio>

namespace
{
constexpr wchar_t kServiceDisplayName[] = L"RemoteControl Agent Watchdog";
constexpr DWORD kStopWaitMs = 5000;

bool ReportError(const char* action, DWORD error)
{
	std::fprintf(stderr, "%s failed: %lu\n", action, error);
	return false;
}

bool StopServiceAndWait(SC_HANDLE service)
{
	SERVICE_STATUS status = {};
	if (!ControlService(service, SERVICE_CONTROL_STOP, &status))
	{
		const DWORD error = GetLastError();
		if (error == ERROR_SERVICE_NOT_ACTIVE)
			return true;
		if (error != ERROR_SERVICE_CANNOT_ACCEPT_CTRL)
			return ReportError("ControlService", error);
	}

	const ULONGLONG deadline = GetTickCount64() + kStopWaitMs;
	for (;;)
	{
		if (!QueryServiceStatus(service, &status))
			return ReportError("QueryServiceStatus", GetLastError());
		if (status.dwCurrentState == SERVICE_STOPPED)
			return true;
		if (GetTickCount64() >= deadline)
			return ReportError("Wait for service to stop", ERROR_TIMEOUT);
		Sleep(100);
	}
}

bool ConfigureAndStartService(SC_HANDLE service, const wchar_t* commandLine, bool exists)
{
	if (exists && !ChangeServiceConfigW(service, SERVICE_NO_CHANGE, SERVICE_AUTO_START,
		SERVICE_NO_CHANGE, commandLine, nullptr, nullptr, nullptr, nullptr, nullptr,
		kServiceDisplayName))
		return ReportError("ChangeServiceConfigW", GetLastError());

	std::puts(exists ? "[OK] 服务配置已更新" : "[OK] 服务已创建（自动启动 / LocalSystem）");

	wchar_t descriptionText[] = L"RemoteControl 被控端守护，每 5 秒检查活动会话并按需启动备用实例。";
	SERVICE_DESCRIPTIONW description = { descriptionText };
	if (!ChangeServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, &description))
		std::fprintf(stderr, "ChangeServiceConfig2W: %lu\n", GetLastError());

	if (StartServiceW(service, 0, nullptr))
	{
		std::puts("[OK] 已请求启动服务");
		return true;
	}

	const DWORD error = GetLastError();
	if (error == ERROR_SERVICE_ALREADY_RUNNING)
	{
		std::puts("[OK] 服务已在运行");
		return true;
	}
	return ReportError("StartServiceW", error);
}
}

bool InstallService(const ServicePaths& paths)
{
	const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
	if (!manager)
		return ReportError("OpenSCManagerW", GetLastError());

	const std::wstring commandLine = L"\"" + paths.executable + L"\"";
	constexpr DWORD access = SERVICE_CHANGE_CONFIG | SERVICE_START;
	SC_HANDLE service = CreateServiceW(manager, kServiceName, kServiceDisplayName, access,
		SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
		commandLine.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
	const bool exists = !service && GetLastError() == ERROR_SERVICE_EXISTS;
	if (exists)
		service = OpenServiceW(manager, kServiceName, access);
	const DWORD error = service ? NO_ERROR : GetLastError();
	CloseServiceHandle(manager);
	if (!service)
		return ReportError(exists ? "OpenServiceW" : "CreateServiceW", error);

	const bool ok = ConfigureAndStartService(service, commandLine.c_str(), exists);
	CloseServiceHandle(service);
	return ok;
}

bool UninstallService()
{
	const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
	if (!manager)
		return ReportError("OpenSCManagerW", GetLastError());

	const SC_HANDLE service = OpenServiceW(manager, kServiceName, SERVICE_STOP | DELETE | SERVICE_QUERY_STATUS);
	const DWORD openError = service ? NO_ERROR : GetLastError();
	CloseServiceHandle(manager);
	if (!service)
		return ReportError("OpenServiceW", openError);

	bool ok = StopServiceAndWait(service);
	if (ok)
	{
		if (!DeleteService(service))
		{
			const DWORD error = GetLastError();
			if (error != ERROR_SERVICE_MARKED_FOR_DELETE)
				ok = ReportError("DeleteService", error);
		}
		if (ok)
			std::puts("[OK] 已停止服务并请求删除");
	}
	CloseServiceHandle(service);
	return ok;
}
