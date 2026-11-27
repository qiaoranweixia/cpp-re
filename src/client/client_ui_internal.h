#pragma once

#include <windows.h>

struct SndOut;

constexpr int kUiMinClientWidth = 740;
constexpr int kUiMinClientHeight = 568;

enum
{
	IDC_UI_HOST_LABEL = 1120,
	IDC_UI_PORT_LABEL,
	IDC_UI_FPS_LABEL,
	IDC_UI_ENCODER_LABEL,
	IDC_UI_QUALITY_LABEL,
	IDC_UI_CONNECTION_STATE
};

int ExtCurrentPage();
void ExtRefreshPanelVisibility(HWND hwnd);
void ExtTogglePanel(HWND hwnd);
void ExtAudioToggle(SndOut* audio, HWND hwnd);
void ExtPaintChrome(HWND hwnd, HDC dc);
HBRUSH ExtStaticColors(HWND hwnd, HDC dc, HWND control);
