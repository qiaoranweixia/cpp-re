#pragma once

#include <windows.h>
#include <mmreg.h>

enum SampleKind { SK_UNKNOWN = 0, SK_F32, SK_S16, SK_S32, SK_S24, SK_S8 };

SampleKind DetectKind(const WAVEFORMATEX* format);
int ConvertToS16(const BYTE* source, UINT32 frames, int channels, SampleKind kind, short* destination);
void ApplyGain(short* samples, int count, int gain);
