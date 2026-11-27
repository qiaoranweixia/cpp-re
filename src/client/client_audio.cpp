#include "client_shared.h"

SndOut g_sndSys;
SndOut g_sndMic;

SndOut* SndSys() { return &g_sndSys; }

SndOut* SndMic() { return &g_sndMic; }

void SndInit(SndOut* P, const char* name, const char* label, int cmd, int cmdRes)
{
	if (P->lockInit) return;
	P->name = name; P->label = label; P->cmd = cmd; P->cmdRes = cmdRes;
	P->vol = 100; P->gain = 100; P->dev = 0; P->bufms = 40;
	P->rate = 0; P->ch = 0; P->w = NULL;
	strcpy_s(P->fmt, sizeof(P->fmt), "-");
	InitializeCriticalSection(&P->lock);
	P->lockInit = true;
}

static void SndLock(SndOut* P)   { if (P->lockInit) EnterCriticalSection(&P->lock); }

static void SndUnlock(SndOut* P) { if (P->lockInit) LeaveCriticalSection(&P->lock); }

static void SndApplyVolume(SndOut* P)
{
	if (P->w == NULL) return;
	DWORD v = (DWORD)((P->vol * 0xFFFF) / 100);
	waveOutSetVolume(P->w, (v & 0xFFFF) | (v << 16));
}

static void SndClose(SndOut* P)
{
	SndLock(P);
	if (P->w != NULL)
	{
		waveOutReset(P->w);
		for (int i = 0; i < RC_AUD_BUFS; ++i)
		{
			if (P->hdr[i].lpData != NULL)
			{
				waveOutUnprepareHeader(P->w, &P->hdr[i], sizeof(WAVEHDR));
				P->hdr[i].lpData = NULL;
			}
		}
		waveOutClose(P->w);
		P->w = NULL;
	}
	P->rate = 0;
	P->ch = 0;
	SndUnlock(P);
}

bool SndOpen(SndOut* P, int rate, int ch)
{
	SndLock(P);
	if (P->w != NULL && P->rate == rate && P->ch == ch)
	{
		SndUnlock(P);
		return true;
	}
	if (P->w != NULL)
	{
		waveOutReset(P->w);
		for (int i = 0; i < RC_AUD_BUFS; ++i)
		{
			if (P->hdr[i].lpData != NULL)
			{
				waveOutUnprepareHeader(P->w, &P->hdr[i], sizeof(WAVEHDR));
				P->hdr[i].lpData = NULL;
			}
		}
		waveOutClose(P->w);
		P->w = NULL;
	}

	WAVEFORMATEX wf;
	memset(&wf, 0, sizeof(wf));
	wf.wFormatTag = WAVE_FORMAT_PCM;
	wf.nChannels = (WORD)ch;
	wf.nSamplesPerSec = (DWORD)rate;
	wf.wBitsPerSample = 16;
	wf.nBlockAlign = (WORD)(wf.nChannels * wf.wBitsPerSample / 8);
	wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;

	if (waveOutOpen(&P->w, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
	{
		P->w = NULL;
		SndUnlock(P);
		ConPrint("  打开音频播放设备失败(%s)", P->label);
		return false;
	}
	for (int i = 0; i < RC_AUD_BUFS; ++i)
	{
		memset(&P->hdr[i], 0, sizeof(WAVEHDR));
		P->hdr[i].lpData = NULL;
	}
	P->rate = rate;
	P->ch = ch;
	_snprintf_s(P->fmt, _TRUNCATE, "%d Hz / %d ch", rate, ch);
	SndApplyVolume(P);
	SndUnlock(P);
	return true;
}

void SndPlay(SndOut* P, const char* pcm, int bytes, int rate, int ch)
{
	if (pcm == NULL || bytes <= 0) return;
	if (rate <= 0 || ch <= 0) return;
	if (!SndOpen(P, rate, ch)) return;

	SndLock(P);
	HWAVEOUT w = P->w;
	if (w == NULL) { SndUnlock(P); return; }

	for (int i = 0; i < RC_AUD_BUFS; ++i)
	{
		bool free_ = false;
		if (P->hdr[i].lpData == NULL) free_ = true;
		else if (P->hdr[i].dwFlags & WHDR_DONE)
		{
			waveOutUnprepareHeader(w, &P->hdr[i], sizeof(WAVEHDR));
			P->hdr[i].lpData = NULL;
			free_ = true;
		}
		if (!free_) continue;

		P->buf[i].assign(pcm, pcm + bytes);
		memset(&P->hdr[i], 0, sizeof(WAVEHDR));
		P->hdr[i].lpData = P->buf[i].data();
		P->hdr[i].dwBufferLength = (DWORD)bytes;
		if (waveOutPrepareHeader(w, &P->hdr[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR &&
			waveOutWrite(w, &P->hdr[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR)
		{
			InterlockedIncrement(&P->frames);
			InterlockedExchangeAdd(&P->bytes, bytes);
		}
		else
		{
			InterlockedIncrement(&P->lost);
		}
		SndUnlock(P);
		return;
	}
	InterlockedIncrement(&P->lost);   /* 12 块都占用: 丢弃 */
	SndUnlock(P);
}

bool SndReq(SndOut* P, int op, int bufms)
{
	if (ClientSocket() == INVALID_SOCKET)
	{
		ConPrint("  未连接, 无法操作%s", P->label);
		return false;
	}
	AudioReq req;
	memset(&req, 0, sizeof(req));
	req.op = op;
	req.buf_ms = (bufms > 0) ? bufms : P->bufms;
	req.dev = P->dev;
	req.gain = P->gain;
	return SendCmdPacket(P->cmd, (const char*)&req, (int)sizeof(req));
}

void SndInitAll()
{
	/* UI 按钮 / "连上自动开声音" 都会在没调过 SndInit 时直接 SndStart, 此时 P->cmd 还是 0,
	   发出去就是 cmd 0 的野包(被控端忽略)。启动时统一初始化两个播放器的元数据。 */
	SndInit(&g_sndSys, "audio", "系统声音", CMD_AUDIO, CMD_AUDIO_RES);
	SndInit(&g_sndMic, "mic", "麦克风(环境声)", CMD_MIC, CMD_MIC_RES);
}

void SndStart(SndOut* P, int bufms)
{
	if (bufms >= 10 && bufms <= 500) P->bufms = bufms;
	if (!SndReq(P, RC_AUD_START, P->bufms)) return;
	InterlockedExchange(&P->frames, 0);
	InterlockedExchange(&P->lost, 0);
	InterlockedExchange(&P->bytes, 0);
	InterlockedExchange(&P->on, 1);
	ConPrint("  已请求被控端回传%s (每包 %d ms, 设备 %s, 增益 %d%%)",
		P->label, P->bufms, P->dev > 0 ? "指定" : "默认", P->gain);
	if (P->dev > 0)
	{
		char b[96];
		_snprintf_s(b, _TRUNCATE, "  (设备序号 %d, 可用 '%s list' 查看)", P->dev, P->name);
		ConPush(b);
	}
}

bool ExtIsLoopbackTarget()
{
	if (strncmp(g_ip, "127.", 4) == 0 || strcmp(g_ip, "localhost") == 0) return true;
	char host[256] = { 0 };
	if (gethostname(host, sizeof(host)) != 0) return false;
	struct hostent* he = gethostbyname(host);
	if (he == NULL) return false;
	for (int i = 0; he->h_addr_list[i] != NULL; ++i)
	{
		struct in_addr a; memcpy(&a, he->h_addr_list[i], 4);
		if (strcmp(inet_ntoa(a), g_ip) == 0) return true;
	}
	return false;
}

void SndStop(SndOut* P)
{
	if (ClientSocket() != INVALID_SOCKET) SndReq(P, RC_AUD_STOP, 0);
	InterlockedExchange(&P->on, 0);
	SndClose(P);
	ConPrint("  已停止%s回传", P->label);
}

void SndStat(SndOut* P)
{
	char buf[360];
	_snprintf_s(buf, _TRUNCATE,
		"  %s: %s   格式 %s   帧 %d   丢弃 %d   接收 %d KB   音量 %d%%   采集增益 %d%%   设备 %d",
		P->label,
		InterlockedCompareExchange(&P->on, 1, 1) ? "回传中" : "已停止",
		P->fmt,
		(int)InterlockedCompareExchange(&P->frames, 0, 0),
		(int)InterlockedCompareExchange(&P->lost, 0, 0),
		(int)InterlockedCompareExchange(&P->bytes, 0, 0) / 1024,
		P->vol, P->gain, P->dev);
	ConPush(buf);
}

void SndSetVolume(SndOut* P, int v)
{
	if (v < 0) v = 0;
	if (v > 100) v = 100;
	P->vol = v;
	SndApplyVolume(P);
	char buf[96];
	_snprintf_s(buf, _TRUNCATE, "  %s播放音量: %d%%", P->label, v);
	ConPush(buf);
}

void SndList(SndOut* P)
{
	if (SndReq(P, RC_AUD_LIST, 0))
		ConPrint("  已请求被控端%s设备列表(回复打印在下方)", P->label);
}

void SndSetDev(SndOut* P, int dev)
{
	if (dev < 0) dev = 0;
	P->dev = dev;
	char buf[128];
	_snprintf_s(buf, _TRUNCATE, "  %s使用设备: %s (下次 start 生效, 0=系统默认)", P->label,
		dev == 0 ? "默认" : "列表序号");
	ConPush(buf);
}

void SndSetGain(SndOut* P, int g)
{
	if (g < 10) g = 10;
	if (g > 800) g = 800;
	P->gain = g;
	char buf[128];
	_snprintf_s(buf, _TRUNCATE, "  %s采集增益: %d%% (下次 start 生效; 麦克风太小声可调大)", P->label, g);
	ConPush(buf);
}

