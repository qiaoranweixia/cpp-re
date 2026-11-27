#pragma once

#include "agent_common.h"

bool EncodeScreenPixels(BYTE* pixels, int width, int height, int stride, int encoding,
	int quality, int& encodedFormat, std::vector<char>& packet);
