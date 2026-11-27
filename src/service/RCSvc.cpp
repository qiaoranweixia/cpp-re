#include "service_internal.h"
#include <cstdio>
#include <cwchar>

DWORD ReadServicePaths(ServicePaths& paths)
{
	wchar_t executable[MAX_PATH];
	const DWORD length = GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
	if (length == 0)
		return GetLastError();
	if (length == ARRAYSIZE(executable))
		return ERROR_INSUFFICIENT_BUFFER;

	paths.executable.assign(executable, length);
	const auto separator = paths.executable.find_last_of(L"\\/");
	if (separator == std::wstring::npos)
		return ERROR_BAD_PATHNAME;

	paths.directory = paths.executable.substr(0, separator + 1);
	paths.agent = paths.directory + L"RemoteControl.exe";
	paths.log = paths.directory + L"service.log";
	return NO_ERROR;
}

int wmain(int argc, wchar_t** argv)
{
	bool install = false;
	bool uninstall = false;
	bool run = false;
	for (int i = 1; i < argc; ++i)
	{
		if (_wcsicmp(argv[i], L"--install") == 0)
			install = true;
		else if (_wcsicmp(argv[i], L"--uninstall") == 0)
			uninstall = true;
		else if (_wcsicmp(argv[i], L"--run") == 0)
			run = true;
	}

	if (uninstall)
		return UninstallService() ? 0 : 1;

	if (install || run)
	{
		ServicePaths paths;
		const DWORD error = ReadServicePaths(paths);
		if (error != NO_ERROR)
		{
			std::fprintf(stderr, "GetModuleFileNameW/path resolution failed: %lu\n", error);
			return 1;
		}

		if (install)
			return InstallService(paths) ? 0 : 1;

		std::puts("前台运行守护循环，按 Ctrl+C 退出");
		return RunWatchdog(paths, nullptr) == NO_ERROR ? 0 : 1;
	}

	if (StartWatchdogService())
		return 0;

	std::fprintf(stderr, "StartServiceCtrlDispatcherW failed: %lu\n", GetLastError());
	std::puts("请用 --install 安装后由系统启动，或用 --run 前台调试。");
	return 1;
}
