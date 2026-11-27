#pragma once
#include "agent_common.h"
/* 自启/计划任务/服务/防火墙/接管/提权 */
bool RcIsElevatedNow();
bool InstallAutostart();
bool UninstallAutostart();
bool InstallAutostartAll();
void UninstallAutostartAll();
bool InstallAutostartTask();
bool UninstallAutostartTask();
bool BuildAutostartCmd(char* taskTarget, size_t cap);
void StopRunningInstance(int port);
int  KillOtherAgentProcesses();
void RefreshAutostartIfPresent(int port);
void EnsureFirewallRule();
const char* PrivState();
void HandleAutostart(Packet* p);
RcDeployResult RcDoDeploy();
bool RcTaskExists();
bool RcAllCurrent();
bool RcSelfElevate();
void RcNotify(const RcDeployResult& r);
void RunHiddenWait(const char* cmdline);
bool RunHiddenWait(const char* cmdline, DWORD timeoutMs);
bool UninstallAutostartTask();
bool AutostartTaskExists();
bool RunValueExists();
std::string DefaultLogPath();
