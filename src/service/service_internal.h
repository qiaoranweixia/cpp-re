#pragma once

#define _WIN32_WINNT 0x0600
#include <windows.h>
#include <string>

constexpr wchar_t kServiceName[] = L"RemoteControlWatchdog";
constexpr wchar_t kAgentArguments[] = L"--port 9999 --backup";

struct ServicePaths
{
	std::wstring executable;
	std::wstring directory;
	std::wstring agent;
	std::wstring log;
};

DWORD ReadServicePaths(ServicePaths& paths);
bool InstallService(const ServicePaths& paths);
bool UninstallService();
DWORD RunWatchdog(const ServicePaths& paths, HANDLE stopEvent);
bool StartWatchdogService();
