#include "service_internal.h"
#include <wtsapi32.h>
#include <userenv.h>
#include <tlhelp32.h>
#include <cstdarg>
#include <cstdio>
#include <cwchar>

#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "advapi32.lib")

namespace
{
constexpr DWORD kPollMs = 5000;
constexpr DWORD kNoConsoleSession = 0xFFFFFFFF;

void SvcLog(const ServicePaths& paths, const char* format, ...)
{
	FILE* log = nullptr;
	if (_wfopen_s(&log, paths.log.c_str(), L"ab") != 0 || !log)
		return;

	SYSTEMTIME time;
	GetLocalTime(&time);
	std::fprintf(log, "[%04u-%02u-%02u %02u:%02u:%02u] ",
		static_cast<unsigned>(time.wYear), static_cast<unsigned>(time.wMonth),
		static_cast<unsigned>(time.wDay), static_cast<unsigned>(time.wHour),
		static_cast<unsigned>(time.wMinute), static_cast<unsigned>(time.wSecond));
	va_list args;
	va_start(args, format);
	std::vfprintf(log, format, args);
	va_end(args);
	std::fputs("\r\n", log);
	std::fclose(log);
}

bool AgentRunningInSession(DWORD session)
{
	const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
		return false;

	PROCESSENTRY32W entry = {};
	entry.dwSize = sizeof(entry);
	bool found = false;
	if (Process32FirstW(snapshot, &entry))
	{
		do
		{
			DWORD processSession = 0;
			if (_wcsicmp(entry.szExeFile, L"RemoteControl.exe") == 0 &&
				ProcessIdToSessionId(entry.th32ProcessID, &processSession) &&
				processSession == session)
			{
				found = true;
				break;
			}
		} while (Process32NextW(snapshot, &entry));
	}
	CloseHandle(snapshot);
	return found;
}

void EnsureAgent(const ServicePaths& paths, DWORD& lastTokenError)
{
	const DWORD session = WTSGetActiveConsoleSessionId();
	if (session == kNoConsoleSession || AgentRunningInSession(session))
		return;

	HANDLE token = nullptr;
	if (!WTSQueryUserToken(session, &token))
	{
		const DWORD error = GetLastError();
		if (error != lastTokenError)
			SvcLog(paths, "WTSQueryUserToken failed: %lu (session=%lu)", error, session);
		lastTokenError = error;
		return;
	}
	lastTokenError = NO_ERROR;

	void* environment = nullptr;
	if (!CreateEnvironmentBlock(&environment, token, FALSE))
	{
		const DWORD error = GetLastError();
		CloseHandle(token);
		SvcLog(paths, "CreateEnvironmentBlock failed: %lu (session=%lu)", error, session);
		return;
	}

	std::wstring commandLine = L"\"" + paths.agent + L"\" " + kAgentArguments;
	wchar_t desktop[] = L"winsta0\\default";
	STARTUPINFOW startup = {};
	startup.cb = sizeof(startup);
	startup.lpDesktop = desktop;
	PROCESS_INFORMATION process = {};
	const BOOL launched = CreateProcessAsUserW(token, paths.agent.c_str(), &commandLine[0],
		nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | CREATE_NEW_CONSOLE,
		environment, paths.directory.c_str(), &startup, &process);
	const DWORD error = launched ? NO_ERROR : GetLastError();

	DestroyEnvironmentBlock(environment);
	CloseHandle(token);
	if (!launched)
	{
		SvcLog(paths, "CreateProcessAsUserW failed: %lu (session=%lu)", error, session);
		return;
	}

	SvcLog(paths, "agent launched in session %lu (pid=%lu)", session, process.dwProcessId);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
}

struct ServiceControl
{
	SERVICE_STATUS_HANDLE statusHandle = nullptr;
	HANDLE stopEvent = nullptr;
};

void ReportStatus(const ServiceControl& control, DWORD state, DWORD error, DWORD waitHint = 0)
{
	SERVICE_STATUS status = {};
	status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
	status.dwCurrentState = state;
	status.dwWin32ExitCode = error;
	status.dwWaitHint = waitHint;
	status.dwCheckPoint = waitHint > 0 ? 1 : 0;
	if (state == SERVICE_RUNNING)
		status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
	SetServiceStatus(control.statusHandle, &status);
}

DWORD WINAPI CtrlHandler(DWORD command, DWORD, LPVOID, LPVOID context)
{
	if (command == SERVICE_CONTROL_INTERROGATE)
		return NO_ERROR;
	if (command != SERVICE_CONTROL_STOP && command != SERVICE_CONTROL_SHUTDOWN)
		return ERROR_CALL_NOT_IMPLEMENTED;

	const auto& control = *static_cast<const ServiceControl*>(context);
	ReportStatus(control, SERVICE_STOP_PENDING, NO_ERROR, kPollMs);
	return SetEvent(control.stopEvent) ? NO_ERROR : GetLastError();
}

void WINAPI ServiceMain(DWORD, LPWSTR*)
{
	ServiceControl control;
	control.statusHandle = RegisterServiceCtrlHandlerExW(kServiceName, CtrlHandler, &control);
	if (!control.statusHandle)
		return;

	ReportStatus(control, SERVICE_START_PENDING, NO_ERROR, kPollMs);
	ServicePaths paths;
	DWORD error = ReadServicePaths(paths);
	if (error == NO_ERROR)
	{
		control.stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (!control.stopEvent)
			error = GetLastError();
	}
	if (error == NO_ERROR)
	{
		ReportStatus(control, SERVICE_RUNNING, NO_ERROR);
		error = RunWatchdog(paths, control.stopEvent);
		CloseHandle(control.stopEvent);
	}
	ReportStatus(control, SERVICE_STOPPED, error);
}
}

DWORD RunWatchdog(const ServicePaths& paths, HANDLE stopEvent)
{
	SvcLog(paths, "watchdog started (poll=%lums, --port 9999 --backup)", kPollMs);
	DWORD lastTokenError = NO_ERROR;
	DWORD result = stopEvent ? WaitForSingleObject(stopEvent, 0) : WAIT_TIMEOUT;
	while (result == WAIT_TIMEOUT)
	{
		EnsureAgent(paths, lastTokenError);
		if (stopEvent)
			result = WaitForSingleObject(stopEvent, kPollMs);
		else
			Sleep(kPollMs);
	}

	if (result != WAIT_OBJECT_0)
	{
		const DWORD error = GetLastError();
		SvcLog(paths, "stop event wait failed: %lu", error);
		return error;
	}

	SvcLog(paths, "watchdog stopped");
	return NO_ERROR;
}

bool StartWatchdogService()
{
	SERVICE_TABLE_ENTRYW table[] = {
		{ const_cast<LPWSTR>(kServiceName), ServiceMain },
		{ nullptr, nullptr }
	};
	return StartServiceCtrlDispatcherW(table) != FALSE;
}
