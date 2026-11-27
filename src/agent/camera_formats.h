#pragma once

#include <windows.h>
#include <vector>

bool EncodeCameraJpeg(const unsigned char* source, DWORD sourceLength, int width, int height,
	int stride, int quality, std::vector<char>& output);
bool Nv12ToBgra(const unsigned char* source, DWORD sourceLength, int width, int height,
	int stride, std::vector<unsigned char>& output);
bool Yuy2ToBgra(const unsigned char* source, DWORD sourceLength, int width, int height,
	int stride, std::vector<unsigned char>& output);
