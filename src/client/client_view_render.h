#pragma once

#include <windows.h>

void CalcDstRect(int clientWidth, int clientHeight, int imageWidth, int imageHeight, RECT& destination);
void ViewResizeCache();
void PaintRemoteView(HWND window);
void PrintRemoteView(HWND window, HDC destination);
bool ViewHasCurrentFrame();  // 调用方持有 g_state_lock。
