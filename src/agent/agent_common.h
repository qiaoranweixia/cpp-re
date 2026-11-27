#pragma once
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
/* agent_common: 类型/宏/跨模块原型(拆分时自动生成) */
#include "..\common\protocol.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <string>
#include <vector>
#include <map>

#pragma comment(lib,"ws2_32.lib")
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"shell32.lib")
#pragma comment(lib,"gdiplus.lib")
#pragma comment(lib,"advapi32.lib")
#pragma comment(lib,"wtsapi32.lib")
#pragma comment(lib,"userenv.lib")

#define _WINSOCK_DEPRECATED_NO_WARNINGS

#define WIN32_LEAN_AND_MEAN

void HandleAudioPacket(Packet* p);

void HandleAudioStop();

void HandleCameraPacket(Packet* p);

void HandleCameraStop();

void HandleMicPacket(Packet* p);

void HandleMicStop();

struct Options
{
	int  port = 9999;
	bool console = false;
	bool install = false;
	bool uninstall = false;
	bool stop = false;
	bool keepOld = false;
	bool backup = false;      /* v14: 由 HKCU\\Run 兜底拉起的实例(不抢端口) */
	bool svc = false;         /* v17: 以 Windows 服务身份运行守护 */
	bool deploy = false;      /* v17: 已提权的部署实例(装齐三层后继续常驻) */

	std::string log;
	std::string root;
};

#define RC_RUN_KEY  "Software\\Microsoft\\Windows\\CurrentVersion\\Run"

#define RC_RUN_NAME "RemoteControlAgent"

#define RC_TASK_NAME "RemoteControlAgent"

#define RC_CLIP_CHUNK   (64 * 1024)

#define RC_CLIP_MAXMEM  (16 * 1024 * 1024)   /* 文本/位图单次上限 */

struct RcDropFiles
{
	DWORD pFiles;
	POINT pt;
	BOOL  fNC;
	BOOL  fWide;
};

struct RcDeployResult { bool svc; bool task; bool run; };

