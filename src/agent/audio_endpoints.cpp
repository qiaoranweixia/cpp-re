#include <winsock2.h>
#include "audio_endpoints.h"
#include "agent_session.h"
#include <cfgmgr32.h>
#include <setupapi.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>
#include <algorithm>
#include <cctype>
#include <cstdio>

#pragma comment(lib, "cfgmgr32.lib")
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
class ScopedComInitialization
{
public:
	ScopedComInitialization() : result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
	~ScopedComInitialization() { if (SUCCEEDED(result)) CoUninitialize(); }

private:
	HRESULT result;
};
}

static std::string W2U(const wchar_t* w)
{
	if (w == NULL) return std::string();
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
	if (n <= 1) return std::string();
	std::string s((size_t)n, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, NULL, NULL);
	s.resize((size_t)n - 1);
	return s;
}

std::string DeviceLabel(IMMDevice* pDev)
{
	std::string r;
	IPropertyStore* ps = NULL;
	if (SUCCEEDED(pDev->OpenPropertyStore(STGM_READ, &ps)) && ps != NULL)
	{
		PROPVARIANT pv;
		PropVariantInit(&pv);
		if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR)
			r = W2U(pv.pwszVal);
		PropVariantClear(&pv);
		ps->Release();
	}
	return r;
}

/* 列出 flow 方向的设备(含未插入/已禁用), 返回多行文本; 序号与指定设备时的枚举顺序一致 */
std::string ListEndpoints(EDataFlow flow)
{
	std::string out;
	IMMDeviceEnumerator* pEnum = NULL;
	const ScopedComInitialization com;
	IMMDeviceCollection* pc = NULL;
	IMMDevice*           pDef = NULL;
	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL,
		__uuidof(IMMDeviceEnumerator), (void**)&pEnum);
	if (FAILED(hr) || pEnum == NULL) return std::string("err:无法创建音频设备枚举器\n");
	pEnum->GetDefaultAudioEndpoint(flow, eConsole, &pDef);
	std::string defId;
	if (pDef != NULL)
	{
		LPWSTR id = NULL;
		if (SUCCEEDED(pDef->GetId(&id)) && id != NULL) { defId = W2U(id); CoTaskMemFree(id); }
	}
	UINT n = 0;
	hr = pEnum->EnumAudioEndpoints(flow, DEVICE_STATEMASK_ALL, &pc);
	if (FAILED(hr) || pc == NULL)
	{
		if (pDef) pDef->Release();
		pEnum->Release();
		return std::string("err:枚举音频设备失败\n");
	}
	pc->GetCount(&n);
	char line[640];
	for (UINT i = 0; i < n; ++i)
	{
		IMMDevice* pDev = NULL;
		if (FAILED(pc->Item(i, &pDev)) || pDev == NULL) continue;
		std::string nm = DeviceLabel(pDev);
		std::string sid;
		LPWSTR id = NULL;
		if (SUCCEEDED(pDev->GetId(&id)) && id != NULL) { sid = W2U(id); CoTaskMemFree(id); }
		bool isDef = (!defId.empty() && sid == defId);
		DWORD st = 0;
		if (FAILED(pDev->GetState(&st))) st = 0;
		const char* stag = (st & DEVICE_STATE_ACTIVE) ? "可用"
			: (st & DEVICE_STATE_UNPLUGGED) ? "未插入"
			: (st & DEVICE_STATE_DISABLED) ? "已禁用" : "不存在";
		sprintf_s(line, sizeof(line), "[%u] %s[%s]%s",
			(unsigned)(i + 1), isDef ? "(默认)" : "", stag,
			nm.empty() ? " (未知设备)" : nm.c_str());
		out += line;
		out += "\n";
		pDev->Release();
	}
	if (n == 0)
		out += "(没有任何音频设备。被控端若无声卡/未装驱动, 请安装虚拟声卡如 VB-Cable)\n";
	pc->Release();
	if (pDef) pDef->Release();
	pEnum->Release();
	return out;
}

/* ==================================================================
   v19: 音频可用性自愈
   目标: 无论被控端有没有物理音响 / 设备是否被禁用 / 音频服务是否在跑,
         都尽量把"系统声音"抓出来。
   手段(按顺序):
     1. 确保 AudioEndpointBuilder + Audiosrv 服务处于运行状态(停了就拉起)
     2. 端点候选不再只取"默认设备", 而是 默认(console/multimedia/communications)
        -> 全部端点(含 未插入/已禁用/不存在), 按 可用性 + 虚拟声卡优先 排序
     3. 逐个候选尝试 LOOPBACK, 第一个成功的就用
     4. 全都失败 -> 尝试启用被禁用的音频设备(SetupAPI DICS_ENABLE), 再重试
   ================================================================== */

/* Media 设备类 GUID (直接写常量, 避免 devguid.h 的 GUID 链接方式差异) */
static const GUID RC_GUID_DEVCLASS_MEDIA =
{ 0x4d36e96c, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };

/* 确保 Windows 音频服务在运行: 被停止/禁用时自动拉起
   (被控端以 LocalSystem 服务身份运行时具备该权限; 普通用户下失败也不致命) */
void EnsureAudioServices()
{
	static const char* names[2] = { "AudioEndpointBuilder", "Audiosrv" };
	SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT);
	if (scm == NULL) return;
	for (int i = 0; i < 2; ++i)
	{
		SC_HANDLE s = OpenServiceA(scm, names[i], SERVICE_QUERY_STATUS | SERVICE_START);
		if (s == NULL)
		{
			Log("audio: OpenService(%s) failed %lu", names[i], GetLastError());
			continue;
		}
		SERVICE_STATUS st;
		memset(&st, 0, sizeof(st));
		if (QueryServiceStatus(s, &st) && st.dwCurrentState == SERVICE_RUNNING)
		{
			CloseServiceHandle(s);
			continue;
		}
		if (StartServiceA(s, 0, NULL))
		{
			Log("audio: started service %s (was %lu)", names[i], st.dwCurrentState);
			for (int k = 0; k < 25; ++k)
			{
				Sleep(200);
				if (QueryServiceStatus(s, &st) && st.dwCurrentState == SERVICE_RUNNING) break;
			}
		}
		else
			Log("audio: StartService(%s) failed %lu", names[i], GetLastError());
		CloseServiceHandle(s);
	}
	CloseServiceHandle(scm);
}

/* 把所有处于"已禁用"状态的音频设备重新启用(需要管理员/LocalSystem)
   返回本次启用的设备数量 */
int EnableDisabledAudioEndpoints()
{
	int changed = 0;
	HDEVINFO h = SetupDiGetClassDevsA(&RC_GUID_DEVCLASS_MEDIA, NULL, NULL,
		DIGCF_PRESENT | DIGCF_ALLCLASSES);
	if (h == INVALID_HANDLE_VALUE) return 0;
	SP_DEVINFO_DATA dd;
	memset(&dd, 0, sizeof(dd));
	dd.cbSize = sizeof(dd);
	for (DWORD i = 0; SetupDiEnumDeviceInfo(h, i, &dd); ++i)
	{
		ULONG status = 0, problem = 0;
		if (CM_Get_DevNode_Status(&status, &problem, dd.DevInst, 0) != CR_SUCCESS) continue;
		if (problem != CM_PROB_DISABLED && problem != CM_PROB_HARDWARE_DISABLED) continue;
		SP_PROPCHANGE_PARAMS pp;
		memset(&pp, 0, sizeof(pp));
		pp.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
		pp.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
		pp.StateChange = DICS_ENABLE;
		pp.Scope = DICS_FLAG_GLOBAL;
		pp.HwProfile = 0;
		if (!SetupDiSetClassInstallParamsA(h, &dd, &pp.ClassInstallHeader, sizeof(pp))) continue;
		if (!SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, h, &dd)) continue;
		pp.Scope = DICS_FLAG_CONFIGSPECIFIC;
		SetupDiSetClassInstallParamsA(h, &dd, &pp.ClassInstallHeader, sizeof(pp));
		SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, h, &dd);
		++changed;
		Log("audio: re-enabled disabled audio device (index %lu, problem %lu)", i, problem);
	}
	SetupDiDestroyDeviceInfoList(h);
	return changed;
}

/* 设备可用性排名: 越小越优先 */
static int StateRank(DWORD st)
{
	if (st & DEVICE_STATE_ACTIVE)    return 0;
	if (st & DEVICE_STATE_UNPLUGGED) return 1;
	if (st & DEVICE_STATE_DISABLED)  return 2;
	return 3;
}

/* 名称里带这些字的通常是虚拟声卡(ToDesk/NoMachine/VB-Cable/远程桌面等),
   它们一定存在, 且不依赖物理喇叭插没插 */
static bool LooksVirtual(const std::string& n)
{
	static const char* kws[] = { "virtual", "cable", "voicemeeter", "todesk",
		"nomachine", "sunlogin", "parsec", "streaming", "remote audio", "wave out" };
	std::string s;
	s.reserve(n.size());
	for (size_t i = 0; i < n.size(); ++i) s += (char)tolower((unsigned char)n[i]);
	for (int i = 0; i < 10; ++i)
		if (s.find(kws[i]) != std::string::npos) return true;
	return false;
}

struct AudioCand { IMMDevice* dev; int rank; int virt; };

/* 收集候选端点(调用方负责 Release 每个返回的 IMMDevice)
   dev >= 1: 用户从设备列表里选的第 dev 个(与 ListEndpoints 同序, 不做优选)
   dev <= 0: 默认设备优先, 然后按 可用性/虚拟声卡 排序的全部端点 */
void CollectCandidates(IMMDeviceEnumerator* pEnum, EDataFlow flow, int dev,
	std::vector<IMMDevice*>* out)
{
	if (out == NULL) return;
	IMMDeviceCollection* pc = NULL;
	UINT n = 0;
	if (dev >= 1)
	{
		if (SUCCEEDED(pEnum->EnumAudioEndpoints(flow, DEVICE_STATEMASK_ALL, &pc)) && pc != NULL)
		{
			pc->GetCount(&n);
			if ((UINT)dev <= n)
			{
				IMMDevice* d = NULL;
				if (SUCCEEDED(pc->Item((UINT)dev - 1, &d)) && d != NULL) out->push_back(d);
			}
			pc->Release();
		}
		return;
	}

	std::vector<std::string> seen;

	/* 1) 三个角色的默认设备(console / multimedia / communications) */
	const ERole roles[3] = { eConsole, eMultimedia, eCommunications };
	for (int r = 0; r < 3; ++r)
	{
		IMMDevice* d = NULL;
		if (FAILED(pEnum->GetDefaultAudioEndpoint(flow, roles[r], &d)) || d == NULL) continue;
		LPWSTR id = NULL;
		std::string sid;
		if (SUCCEEDED(d->GetId(&id)) && id != NULL) { sid = W2U(id); CoTaskMemFree(id); }
		const bool dup = !sid.empty() && std::find(seen.begin(), seen.end(), sid) != seen.end();

		if (dup) { d->Release(); continue; }
		if (!sid.empty()) seen.push_back(sid);
		out->push_back(d);
	}

	/* 2) 全部端点(含 未插入/已禁用/不存在), 排序后追加 */
	if (SUCCEEDED(pEnum->EnumAudioEndpoints(flow, DEVICE_STATEMASK_ALL, &pc)) && pc != NULL)
	{
		pc->GetCount(&n);
		std::vector<AudioCand> cs;
		for (UINT i = 0; i < n; ++i)
		{
			IMMDevice* d = NULL;
			if (FAILED(pc->Item(i, &d)) || d == NULL) continue;
			DWORD st = 0;
			if (FAILED(d->GetState(&st))) st = 0;
			AudioCand c;
			c.dev = d;
			c.rank = StateRank(st);
			c.virt = LooksVirtual(DeviceLabel(d)) ? 1 : 0;
			cs.push_back(c);
		}
		std::stable_sort(cs.begin(), cs.end(), [](const AudioCand& left, const AudioCand& right) {
			return left.rank != right.rank ? left.rank < right.rank : left.virt > right.virt;
		});
		for (size_t a = 0; a < cs.size(); ++a)
		{
			LPWSTR id = NULL;
			std::string sid;
			if (SUCCEEDED(cs[a].dev->GetId(&id)) && id != NULL) { sid = W2U(id); CoTaskMemFree(id); }
			const bool dup = !sid.empty() && std::find(seen.begin(), seen.end(), sid) != seen.end();

			if (dup) { cs[a].dev->Release(); continue; }
			if (!sid.empty()) seen.push_back(sid);
			out->push_back(cs[a].dev);
		}
		pc->Release();
	}
}
