// ============================================================
//  Phase 4 音频回传 (服务端):
//    系统声音: 播放设备环回采集 (WASAPI LOOPBACK) -> CMD_AUDIO_FRAME
//    麦克风  : 录音设备直接采集 (WASAPI capture)  -> CMD_MIC_FRAME
//  两者独立线程、可同时运行; 设备/增益/包长由控制端选择
// ============================================================
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmreg.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <vector>
#include <string>
#include <cstdio>
#include "..\common\protocol.h"
#include "agent_session.h"
#include "audio_endpoints.h"
#include "audio_samples.h"

#pragma comment(lib,"ole32.lib")

/* ------------------------------------------------------------------ */
/*  采集源描述: 系统声音 / 麦克风 复用同一套采集代码                    */
/* ------------------------------------------------------------------ */
struct AudioSrc
{
	const char* name;      /* 日志名: audio / mic */
	const char* label;     /* 中文名: 系统声音 / 麦克风 */
	EDataFlow   flow;      /* eRender = 播放设备环回, eCapture = 录音设备 */
	DWORD       sflags;    /* AUDCLNT_STREAMFLAGS_LOOPBACK 或 0 */
	int         cmdFrame;  /* 音频帧命令号 */
	int         cmdRes;    /* 状态文本命令号 */
	volatile LONG want;    /* 1 = 采集线程继续 */
	volatile LONG seq;     /* 已发送帧数 */
	volatile LONG bytes;   /* 已发送字节 */
	volatile LONG running; /* 线程存活标志 */
	int         bufms;     /* 每包时长(ms) */
	int         dev;       /* 0 = 默认设备, N = 设备列表第 N 个 */
	int         gain;      /* 音量百分比, 100 = 原样 */
	HANDLE      thread;
	char        info[192];
	SOCKET      socket = INVALID_SOCKET;
	unsigned long long sessionId = 0;
	SRWLOCK     infoLock = SRWLOCK_INIT;
};

static AudioSrc g_sys =
{ "audio", "系统声音", eRender, AUDCLNT_STREAMFLAGS_LOOPBACK, CMD_AUDIO_FRAME, CMD_AUDIO_RES,
  0, 0, 0, 0, 40, 0, 100, NULL, "not started" };

static AudioSrc g_mic =
{ "mic", "麦克风", eCapture, 0, CMD_MIC_FRAME, CMD_MIC_RES,
  0, 0, 0, 0, 40, 0, 100, NULL, "not started" };

static void SetCaptureInfo(AudioSrc& source, const char* info)
{
	AcquireSRWLockExclusive(&source.infoLock);
	strncpy_s(source.info, info, _TRUNCATE);
	ReleaseSRWLockExclusive(&source.infoLock);
}

/* ---------- 组装并发送一帧 PCM ---------- */
static bool SendFramePack(AudioSrc* S, std::vector<char>& body, int seq, int rate, int ch,
	int bytes, const char* pcm, int flags)
{
	int total = (int)sizeof(AudioFrameHead) + bytes;
	body.resize(static_cast<size_t>(total));
	AudioFrameHead h;
	memset(&h, 0, sizeof(h));
	h.seq = seq; h.rate = rate; h.ch = ch; h.bits = 16; h.bytes = bytes; h.flags = flags;
	memcpy(body.data(), &h, sizeof(h));
	if (bytes > 0 && pcm != NULL)
		memcpy(body.data() + sizeof(h), pcm, (size_t)bytes);
	if (!SendSessionCmd(S->socket, S->cmdFrame, body.data(), total, S->sessionId))
	{
		Log("%s: send frame failed, stop capture", S->name);
		InterlockedExchange(&S->want, 0);
		return false;
	}
	InterlockedIncrement(&S->seq);
	InterlockedExchangeAdd(&S->bytes, (LONG)bytes);
	return true;
}

/* ---------- 采集线程(系统声音 / 麦克风 共用) ---------- */
static DWORD WINAPI AudioThread(LPVOID param)
{
	AudioSrc* S = (AudioSrc*)param;
	const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	IMMDeviceEnumerator* pEnum = NULL;
	IAudioClient*        pCli  = NULL;
	IAudioCaptureClient* pCap  = NULL;
	WAVEFORMATEX*        pwfx  = NULL;
	short*               conv  = NULL;
	size_t               convCap = 0;
	std::vector<char>    pending;
	std::string          devDesc = "默认";
	bool                 ok = false;
	int                  rate = 0, ch = 0;
	size_t               packetBytes = 0;
	int                  candCount = 0;
	SampleKind           kind = SK_UNKNOWN;
	HRESULT hr = S_OK;

	InterlockedExchange(&S->running, 1);

	/* v19: 最多三轮。每轮先确保音频服务在跑; 一轮全失败就启用"已禁用"的音频设备再试。 */
	for (int attempt = 0; attempt < 3 && !ok &&
		InterlockedCompareExchange(&S->want, 1, 1) != 0; ++attempt)
	{
		if (attempt > 0) { Log("%s: retry #%d", S->name, attempt); Sleep(1200); }
		if (InterlockedCompareExchange(&S->want, 1, 1) == 0)
			break;

		EnsureAudioServices();

		if (pEnum == NULL)
		{
			hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL,
				__uuidof(IMMDeviceEnumerator), (void**)&pEnum);
			if (FAILED(hr) || pEnum == NULL)
			{
				Log("%s: CoCreateInstance failed 0x%08x", S->name, (unsigned)hr);
				break;
			}
		}

		std::vector<IMMDevice*> cands;
		CollectCandidates(pEnum, S->flow, S->dev, &cands);
		candCount = (int)cands.size();
		Log("%s: %d candidate endpoint(s), dev=%d", S->name, candCount, S->dev);

		for (size_t ci = 0; ci < cands.size() && !ok &&
			InterlockedCompareExchange(&S->want, 1, 1) != 0; ++ci)
		{
			IMMDevice* pDev = cands[ci];
			std::string nm = DeviceLabel(pDev);
			do
			{
				hr = pDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&pCli);
				if (FAILED(hr) || pCli == NULL)
				{ Log("%s: [%d] Activate failed 0x%08x", S->name, (int)ci, (unsigned)hr); break; }

				hr = pCli->GetMixFormat(&pwfx);
				if (FAILED(hr) || pwfx == NULL)
				{ Log("%s: [%d] GetMixFormat failed 0x%08x", S->name, (int)ci, (unsigned)hr); break; }

				kind = DetectKind(pwfx);
				rate = (int)pwfx->nSamplesPerSec;
				ch   = (int)pwfx->nChannels;
				if (kind == SK_UNKNOWN || rate <= 0 || ch <= 0)
				{ Log("%s: [%d] unsupported format tag=%d bits=%d", S->name, (int)ci,
					(int)pwfx->wFormatTag, (int)pwfx->wBitsPerSample); break; }
				const size_t frameBytes = static_cast<size_t>(ch) * sizeof(short);
				const auto configuredFrames = static_cast<unsigned long long>(rate) * S->bufms / 1000;
				const size_t minimumFrames = (1024 + frameBytes - 1) / frameBytes;
				const auto framesPerPacket = configuredFrames < minimumFrames ? minimumFrames : configuredFrames;
				if (framesPerPacket > (RC_MAX_BODY - sizeof(AudioFrameHead)) / frameBytes)
				{ Log("%s: [%d] audio packet exceeds protocol limit", S->name, (int)ci); break; }
				packetBytes = static_cast<size_t>(framesPerPacket) * frameBytes;

				/* 系统声音: 播放设备 + LOOPBACK(不需要用户开"立体声混音", 也不需要插喇叭);
				   麦克风: 录音设备 + 普通采集 */
				hr = pCli->Initialize(AUDCLNT_SHAREMODE_SHARED, S->sflags, 500000, 0, pwfx, NULL);
				if (FAILED(hr))
				{ Log("%s: [%d] Initialize(loopback=%d) failed 0x%08x, try next endpoint",
					S->name, (int)ci, (S->sflags != 0) ? 1 : 0, (unsigned)hr); break; }

				hr = pCli->GetService(__uuidof(IAudioCaptureClient), (void**)&pCap);
				if (FAILED(hr) || pCap == NULL)
				{ Log("%s: [%d] GetService(IAudioCaptureClient) failed 0x%08x", S->name, (int)ci, (unsigned)hr); break; }

				hr = pCli->Start();
				if (FAILED(hr))
				{ Log("%s: [%d] Start failed 0x%08x", S->name, (int)ci, (unsigned)hr); break; }

				devDesc = nm.empty() ? "未知设备" : nm;
				ok = true;
			} while (0);

			if (!ok)
			{
				if (pCap) { pCap->Release(); pCap = NULL; }
				if (pCli) { pCli->Release(); pCli = NULL; }
				if (pwfx) { CoTaskMemFree(pwfx); pwfx = NULL; }
			}
		}

		for (size_t ci = 0; ci < cands.size(); ++ci) cands[ci]->Release();

		if (!ok && attempt == 0 && InterlockedCompareExchange(&S->want, 1, 1) != 0)
		{
			int en = EnableDisabledAudioEndpoints();
			Log("%s: first round failed; re-enabled %d disabled audio device(s)", S->name, en);
		}
	}

	if (ok)
	{
		char info[192];
		_snprintf_s(info, _TRUNCATE, "%s %dHz %dch %dbit dev=%s gain=%d%%",
			S->label, rate, ch, (int)(pwfx ? pwfx->wBitsPerSample : 16), devDesc.c_str(), S->gain);
		SetCaptureInfo(*S, info);
		Log("%s: %s", S->name, info);

		int seq = 0;
		const size_t need = packetBytes;
		std::vector<char> packet;
		bool first = true;
		DWORD lastData = GetTickCount();

		while (InterlockedCompareExchange(&S->want, 1, 1) != 0)
		{
			Sleep(5);
			UINT32 pkt = 0;
			if (FAILED(pCap->GetNextPacketSize(&pkt))) break;

			while (pkt != 0)
			{
				BYTE* data = NULL;
				UINT32 frames = 0;
				DWORD flags = 0;
				hr = pCap->GetBuffer(&data, &frames, &flags, NULL, NULL);
				if (hr != S_OK) break;

				if (frames > 0)
				{
					size_t n = (size_t)frames * ch;
					if (n > convCap)
					{
						free(conv);
						convCap = n * 2;
						conv = (short*)malloc(convCap * sizeof(short));
					}
					int got = 0;
					if (conv == NULL)
					{
						pCap->ReleaseBuffer(frames);
						break;
					}
					if (flags & AUDCLNT_BUFFERFLAGS_SILENT)
					{
						memset(conv, 0, n * sizeof(short));
						got = (int)n;
					}
					else
					{
						got = ConvertToS16(data, frames, ch, kind, conv);
						ApplyGain(conv, got, S->gain);
					}
					const char* p = (const char*)conv;
					pending.insert(pending.end(), p, p + (size_t)got * 2);
					lastData = GetTickCount();
				}
				pCap->ReleaseBuffer(frames);
				if (FAILED(pCap->GetNextPacketSize(&pkt))) break;
			}

			/* v19: 当前系统没有任何音频流在播放时, LOOPBACK 不会送包。
			   这里主动补静音, 保持控制端播放缓冲连续(避免"没声音时看起来卡住")。 */
			if (pending.empty() && (GetTickCount() - lastData) >= 400)
			{
				pending.insert(pending.end(), (size_t)need, (char)0);
				lastData = GetTickCount();
			}

			size_t sent = 0;
			while (pending.size() - sent >= need)
			{
				if (!SendFramePack(S, packet, seq++, rate, ch, static_cast<int>(need),
					pending.data() + sent, first ? RC_AF_FIRST : 0))
					break;
				first = false;
				sent += need;
			}
			if (sent > 0)
				pending.erase(pending.begin(), pending.begin() + sent);
			if (Sess().sessionId.load() != S->sessionId) break;
		}

		pCli->Stop();
	}
	else if (InterlockedCompareExchange(&S->want, 1, 1) != 0)
	{
		char b[360];
		sprintf_s(b, sizeof(b),
			"fail:%s 没有可用的音频设备(已尝试 %d 个候选, 含被禁用/未插入)。"
			"若被控端确实无声卡, 请安装虚拟声卡(如 VB-Cable / ToDesk虚拟声卡)后重试。",
			S->label, candCount);
		SetCaptureInfo(*S, b);
		Log("%s: %s", S->name, b);
		SendSessionCmd(S->socket, S->cmdRes, b, static_cast<int>(strlen(b)), S->sessionId);
	}

	if (pCap) pCap->Release();
	if (pCli) pCli->Release();
	if (pwfx) CoTaskMemFree(pwfx);
	if (pEnum) pEnum->Release();
	free(conv);
	if (SUCCEEDED(comResult)) CoUninitialize();
	InterlockedExchange(&S->want, 0);
	InterlockedExchange(&S->running, 0);
	Log("%s: capture thread exit (ok=%d)", S->name, ok ? 1 : 0);
	return 0;
}

/* ---------- 启停 / 命令处理 ---------- */
static bool SrcStop(AudioSrc* S)
{
	InterlockedExchange(&S->want, 0);
	if (S->thread != NULL)
	{
		if (WaitForSingleObject(S->thread, 3000) != WAIT_OBJECT_0)
			return false;
		CloseHandle(S->thread);
		S->thread = NULL;
	}
	InterlockedExchange(&S->running, 0);
	return true;
}

static bool SrcStart(AudioSrc* S)
{
	DWORD tid = 0;
	S->socket = Sess().clientSock;
	S->sessionId = Sess().sessionId.load();
	InterlockedExchange(&S->want, 1);
	InterlockedExchange(&S->seq, 0);
	InterlockedExchange(&S->bytes, 0);
	InterlockedExchange(&S->running, 1);
	S->thread = CreateThread(NULL, 0, AudioThread, S, 0, &tid);
	if (S->thread == NULL)
	{
		InterlockedExchange(&S->want, 0);
		InterlockedExchange(&S->running, 0);
		Log("%s: CreateThread failed %d", S->name, GetLastError());
		return false;
	}
	return true;
}

void HandleAudioStop() { SrcStop(&g_sys); }
void HandleMicStop()   { SrcStop(&g_mic); }

static void SrcHandle(AudioSrc* S, Packet* p)
{
	AudioReq req;
	memset(&req, 0, sizeof(req));
	int n = p->header.body_len < (int)sizeof(req) ? p->header.body_len : (int)sizeof(req);
	if (n > 0) memcpy(&req, p->body, n);
	char b[512];

	if (req.op == RC_AUD_START)
	{
		if (!SrcStop(S))
		{
			SendText(Sess().clientSock, S->cmdRes, "err:上一次音频采集仍在停止，请稍后重试");
			return;
		}
		if (req.buf_ms >= 10 && req.buf_ms <= 500) S->bufms = req.buf_ms;
		if (req.gain >= 10 && req.gain <= 800)     S->gain  = req.gain;
		if (req.dev >= 0)                          S->dev   = req.dev;
		if (!SrcStart(S))
		{
			SendText(Sess().clientSock, S->cmdRes, "err:无法启动音频采集线程");
			return;
		}
		sprintf_s(b, sizeof(b), "ok:%s starting (%s packet=%dms dev=%d gain=%d%%)",
			S->name, S->label, S->bufms, S->dev, S->gain);
		SendText(Sess().clientSock, S->cmdRes, b);
	}
	else if (req.op == RC_AUD_STOP)
	{
		const bool stopped = SrcStop(S);
		sprintf_s(b, sizeof(b), stopped ? "ok:%s stopped" : "warn:%s stopping", S->name);
		SendText(Sess().clientSock, S->cmdRes, b);
	}
	else if (req.op == RC_AUD_LIST)
	{
		std::string list = ListEndpoints(S->flow);
		sprintf_s(b, sizeof(b), "ok:%s %s 设备列表:\n", S->name, S->label);
		SendText(Sess().clientSock, S->cmdRes, std::string(b) + list);
	}
	else
	{
		char info[sizeof(S->info)];
		AcquireSRWLockShared(&S->infoLock);
		strcpy_s(info, S->info);
		ReleaseSRWLockShared(&S->infoLock);
		sprintf_s(b, sizeof(b), "ok:%s running=%d frames=%d bytes=%d dev=%d gain=%d%% %s",
			S->name, (int)InterlockedCompareExchange(&S->want, 1, 1) ? 1 : 0,
			(int)InterlockedCompareExchange(&S->seq, 0, 0),
			(int)InterlockedCompareExchange(&S->bytes, 0, 0),
			S->dev, S->gain, info);
		SendText(Sess().clientSock, S->cmdRes, b);
	}
}

void HandleAudioPacket(Packet* p) { SrcHandle(&g_sys, p); }
void HandleMicPacket(Packet* p)   { SrcHandle(&g_mic, p); }
