#pragma once

#include "agent_common.h"
#include <atomic>

struct ClipCtx
{
	CRITICAL_SECTION lock;
	std::atomic<DWORD> lastSeq{ 0 };
};

ClipCtx& Clip();
void HandleClipboard(Packet* packet);
void HandleClipChannel(Packet* packet);
DWORD WINAPI ClipWatchThread(LPVOID);
void ClipInReset();
