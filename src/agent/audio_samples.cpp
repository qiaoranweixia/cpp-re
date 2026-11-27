#include "audio_samples.h"
#include <cmath>
#include <cstring>

static SampleKind KindFromBits(int bits, bool isFloat)
{
	if (isFloat)   return bits == 32 ? SK_F32 : SK_UNKNOWN;
	if (bits == 16) return SK_S16;
	if (bits == 32) return SK_S32;
	if (bits == 24) return SK_S24;
	if (bits == 8)  return SK_S8;
	return SK_UNKNOWN;
}

SampleKind DetectKind(const WAVEFORMATEX* f)
{
	if (f == NULL) return SK_UNKNOWN;
	if (f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return KindFromBits(f->wBitsPerSample, true);
	if (f->wFormatTag == WAVE_FORMAT_PCM)        return KindFromBits(f->wBitsPerSample, false);
	if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22)
	{
		const WAVEFORMATEXTENSIBLE* we = (const WAVEFORMATEXTENSIBLE*)f;
		DWORD sub = we->SubFormat.Data1;   /* 1=PCM, 3=IEEE_FLOAT */
				if (sub == WAVE_FORMAT_PCM || sub == WAVE_FORMAT_IEEE_FLOAT)
			return KindFromBits(f->wBitsPerSample, sub == WAVE_FORMAT_IEEE_FLOAT);
	}
	return SK_UNKNOWN;
}

/* 任意格式 -> 16bit 小端 PCM, 返回写入 sample 数 */
int ConvertToS16(const BYTE* src, UINT32 frames, int ch, SampleKind kind, short* dst)
{
	int n = (int)frames * ch;
	int i;
	switch (kind)
	{
	case SK_F32:
		{
			const float* p = (const float*)src;
			for (i = 0; i < n; ++i)
			{
				float v = std::isfinite(p[i]) ? p[i] : 0.0f;
				if (v > 1.0f)  v = 1.0f;
				if (v < -1.0f) v = -1.0f;
				dst[i] = (short)(v * 32767.0f);
			}
		}
		break;
	case SK_S16:
		memcpy(dst, src, (size_t)n * 2);
		break;
	case SK_S32:
		{
			const int* p = (const int*)src;
			for (i = 0; i < n; ++i) dst[i] = (short)(p[i] >> 16);
		}
		break;
	case SK_S24:
		{
			for (i = 0; i < n; ++i)
			{
				const BYTE* b = src + (size_t)i * 3;
				int v = b[0] | (b[1] << 8) | (b[2] << 16);
				if (v & 0x800000) v |= ~0xFFFFFF;   /* 符号扩展 */
				dst[i] = (short)(v >> 16);
			}
		}
		break;
	case SK_S8:
		{
			const BYTE* p = src;
			for (i = 0; i < n; ++i) dst[i] = static_cast<short>((static_cast<int>(p[i]) - 128) * 256);
		}
		break;
	default:
		memset(dst, 0, (size_t)n * 2);
		break;
	}
	return n;
}

/* 音量增益(麦克风常用): gain 为百分比, 100 = 原样 */
void ApplyGain(short* p, int n, int gain)
{
	int i;
	if (gain == 100 || gain <= 0) return;
	for (i = 0; i < n; ++i)
	{
		int v = (int)p[i] * gain / 100;
		if (v > 32767)  v = 32767;
		if (v < -32768) v = -32768;
		p[i] = (short)v;
	}
}
