#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <string>

void LogLine(const char* fmt, ...);
SOCKET ClientSocket(ULONGLONG* connection = nullptr);
ULONGLONG ClientConnection();
bool SetClientSocket(SOCKET socket, ULONGLONG expectedConnection = 0, ULONGLONG expectedIntent = 0);
ULONGLONG ClientConnectionIntent();
void CancelPendingConnection();
bool ClientConnectionPending();
bool SendCmdPacket(int cmd, const char* body, int len, ULONGLONG connection = 0);
bool SendText(int cmd, const std::string& text);
