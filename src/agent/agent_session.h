#pragma once
#include "agent_common.h"
#include <atomic>
/* 会话/发送/日志 */
struct AgentSessionCtx {
    std::atomic<SOCKET> listenSock{ INVALID_SOCKET };
    std::atomic<SOCKET> clientSock{ INVALID_SOCKET };
    std::atomic<unsigned long long> sessionId{ 1 };
    CRITICAL_SECTION sendLock, logLock;
    volatile LONG running = 1, sessionActive = 1;
    volatile ULONGLONG lastRecvTick = 0;
    std::string logPath;
    bool console = false;
    HANDLE stopEvent = NULL;
    int port = 9999, discPort = 9999;
};
AgentSessionCtx& Sess();
void Log(const char* fmt, ...);
bool SendCmd(SOCKET s, int cmd, const char* body, int len);
bool SendSessionCmd(SOCKET s, int cmd, const char* body, int len, unsigned long long sessionId);
bool SendText(SOCKET s, int cmd, const std::string& text);
void HandleCommand(Packet* packet);
void ClientSession(SOCKET s);
bool InitListen(int port);
void AcceptLoop(int port);
DWORD WINAPI StopWatcherThread(LPVOID);
std::string DefaultLogPath();
DWORD WINAPI DiscThread(LPVOID);
void HandleSysInfo(Packet* p);
/* 其他模块的实现 */
void HandleAudioPacket(Packet* p); void HandleAudioStop();
void HandleCameraPacket(Packet* p); void HandleCameraStop();
void HandleMicPacket(Packet* p); void HandleMicStop();
