#include "agent_input.h"
#include "agent_deploy.h"
#include "agent_session.h"
#include <algorithm>
#include <array>

namespace
{
struct MouseButton
{
	DWORD down, up, data;
};

constexpr MouseButton MouseButtons[] = {
	{ MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, 0 },
	{ MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP, 0 },
	{ MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, 0 },
	{ MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON1 },
	{ MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON2 }
};

std::array<KEYBDINPUT, 512> heldKeys{};
std::array<bool, _countof(MouseButtons)> heldButtons{};
POINT lastMove{};
bool hasLastMove = false;

INPUT MouseEvent(DWORD flags, DWORD data = 0, LONG x = 0, LONG y = 0)
{
	INPUT input{};
	input.type = INPUT_MOUSE;
	input.mi.dwFlags = flags;
	input.mi.mouseData = data;
	input.mi.dx = x;
	input.mi.dy = y;
	return input;
}

LONG NormalizeDesktopCoordinate(LONG value, int origin, int extent)
{
	if (extent <= 1)
		return 0;
	const long long last = extent - 1;
	const auto offset = std::clamp(static_cast<long long>(value) - origin, 0LL, last);
	return static_cast<LONG>((offset * 65535 + last / 2) / last);
}

void RememberMouseButton(const MOUSEINPUT& input)
{
	for (size_t index = 0; index < _countof(MouseButtons); ++index)
	{
		const auto& button = MouseButtons[index];
		if (button.data != input.mouseData)
			continue;
		if (input.dwFlags == button.down)
			heldButtons[index] = true;
		else if (input.dwFlags == button.up)
			heldButtons[index] = false;
	}
}

bool AppendMouseAction(const Mouse& mouse, INPUT* inputs, UINT& count)
{
	auto append = [&](size_t button, bool down)
	{
		const auto& b = MouseButtons[button];
		inputs[count++] = MouseEvent(down ? b.down : b.up, b.data);
	};
	auto click = [&](size_t button, int repeats)
	{
		for (int i = 0; i < repeats; ++i)
		{
			append(button, true);
			append(button, false);
		}
	};
	switch (mouse.action)
	{
	case MOUSE_MOVE: break;
	case MOUSE_LDOWN: append(0, true); break;
	case MOUSE_LUP: append(0, false); break;
	case MOUSE_RDOWN: append(1, true); break;
	case MOUSE_RUP: append(1, false); break;
	case MOUSE_MDOWN: append(2, true); break;
	case MOUSE_MUP: append(2, false); break;
	case MOUSE_X1DOWN: append(3, true); break;
	case MOUSE_X1UP: append(3, false); break;
	case MOUSE_X2DOWN: append(4, true); break;
	case MOUSE_X2UP: append(4, false); break;
	case MOUSE_LCLICK: click(0, 1); break;
	case MOUSE_RCLICK: click(1, 1); break;
	case MOUSE_MCLICK: click(2, 1); break;
	case MOUSE_LDCLICK: click(0, 2); break;
	case MOUSE_RDCLICK: click(1, 2); break;
	case MOUSE_MDCLICK: click(2, 2); break;
	case MOUSE_WHEEL:
		inputs[count++] = MouseEvent(MOUSEEVENTF_WHEEL, static_cast<DWORD>(mouse.delta));
		break;
	case MOUSE_HWHEEL:
		inputs[count++] = MouseEvent(MOUSEEVENTF_HWHEEL, static_cast<DWORD>(mouse.delta));
		break;
	default:
		return false;
	}
	return true;
}

void LogInputDiag(const char* action)
{
	const HWND foreground = GetForegroundWindow();
	char cls[128]{}, title[200]{};
	DWORD pid = 0;
	if (foreground)
	{
		GetClassNameA(foreground, cls, _countof(cls));
		GetWindowTextA(foreground, title, _countof(title));
		GetWindowThreadProcessId(foreground, &pid);
	}
	POINT point{};
	GetCursorPos(&point);
	Log("input %s -> fg=\"%s\" cls=%s pid=%u cur=%ld,%ld self=%s",
		action, title, cls, pid, point.x, point.y, PrivState());
}

WORD ResolveModifier(WORD key, WORD scan, bool extended)
{
	if (key != VK_SHIFT && key != VK_CONTROL && key != VK_MENU)
		return key;
	const UINT mapped = MapVirtualKeyW(scan | (extended ? 0xE000 : 0), MAPVK_VSC_TO_VK_EX);
	switch (key)
	{
	case VK_SHIFT:
		return mapped == VK_LSHIFT || mapped == VK_RSHIFT ? static_cast<WORD>(mapped) : key;
	case VK_CONTROL:
		return mapped == VK_LCONTROL || mapped == VK_RCONTROL ? static_cast<WORD>(mapped) : key;
	default:
		return mapped == VK_LMENU || mapped == VK_RMENU ? static_cast<WORD>(mapped) : key;
	}
}
}

void HandleMouse(Packet* packet)
{
	if (packet->header.body_len < static_cast<int>(sizeof(Mouse)))
		return;
	Mouse mouse;
	memcpy(&mouse, packet->body, sizeof(mouse));
	INPUT inputs[5]{};
	UINT count = 1;
	if (!AppendMouseAction(mouse, inputs, count))
		return;

	const POINT target{ mouse.ptXY.x, mouse.ptXY.y };
	if (mouse.action == MOUSE_MOVE && hasLastMove && target.x == lastMove.x && target.y == lastMove.y)
	{
		POINT actual{};
		if (GetCursorPos(&actual) && actual.x == target.x && actual.y == target.y)
			return;
	}
	const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
	const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
	if (width <= 0 || height <= 0)
		return;
	inputs[0] = MouseEvent(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, 0,
		NormalizeDesktopCoordinate(target.x, GetSystemMetrics(SM_XVIRTUALSCREEN), width),
		NormalizeDesktopCoordinate(target.y, GetSystemMetrics(SM_YVIRTUALSCREEN), height));

	const UINT sent = SendInput(count, inputs, sizeof(INPUT));
	if (!sent)
		return;
	lastMove = target;
	hasLastMove = true;
	for (UINT index = 1; index < sent; ++index)
		RememberMouseButton(inputs[index].mi);
	if (mouse.action != MOUSE_MOVE)
		LogInputDiag("mouse");
}

void HandleKeyBoard(Packet* packet)
{
	if (packet->header.body_len < static_cast<int>(sizeof(KeyBoard)))
		return;
	KeyBoard key;
	memcpy(&key, packet->body, sizeof(key));
	if (key.virtual_code <= 0 || key.virtual_code > 254 || key.scan_code > 0xFFFF ||
		(key.key_status != RC_KEY_DOWN && key.key_status != RC_KEY_UP))
		return;

	const bool up = key.key_status == RC_KEY_UP;
	const bool extended = (key.flags & RC_KF_EXTENDED) != 0;
	const auto raw = static_cast<WORD>(key.virtual_code);
	const auto scan = static_cast<WORD>(key.scan_code ? key.scan_code : MapVirtualKeyW(raw, MAPVK_VK_TO_VSC));
	const WORD vk = key.scan_code ? ResolveModifier(raw, scan, extended) : raw;
	INPUT input{};
	input.type = INPUT_KEYBOARD;
	input.ki.wVk = vk;
	input.ki.wScan = scan;
	input.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
	if (SendInput(1, &input, sizeof(INPUT)) != 1)
		return;
	heldKeys[static_cast<size_t>(vk) * 2 + extended] = up ? KEYBDINPUT{} : input.ki;
	if (!up)
		LogInputDiag("key");
}

void HandleKeyText(Packet* packet)
{
	const int length = packet->header.body_len;
	if (length <= 0)
		return;
	const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, packet->body, length, nullptr, 0);
	if (count <= 0)
		return;
	std::wstring text(count, L'\0');
	if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, packet->body, length, text.data(), count))
		return;

	constexpr size_t UnitsPerBatch = 64;
	INPUT inputs[UnitsPerBatch * 2]{};
	size_t offset = 0;
	while (offset < text.size())
	{
		size_t units = (std::min)(UnitsPerBatch, text.size() - offset);
		if (offset + units < text.size() && text[offset + units - 1] >= 0xD800 &&
			text[offset + units - 1] <= 0xDBFF)
			--units;
		for (size_t i = 0; i < units; ++i)
		{
			auto& press = inputs[i * 2];
			press.type = INPUT_KEYBOARD;
			press.ki.wScan = static_cast<WORD>(text[offset + i]);
			press.ki.dwFlags = KEYEVENTF_UNICODE;
			inputs[i * 2 + 1] = press;
			inputs[i * 2 + 1].ki.dwFlags |= KEYEVENTF_KEYUP;
		}
		const UINT events = static_cast<UINT>(units * 2);
		const UINT sent = SendInput(events, inputs, sizeof(INPUT));
		offset += sent / 2;
		if (sent != events)
		{
			if (sent % 2 != 0)
				SendInput(1, &inputs[sent], sizeof(INPUT));
			break;
		}
	}
	Log("keytext: injected %zu/%zu UTF-16 units", offset, text.size());
}

void ReleaseInjectedInput()
{
	INPUT releases[heldKeys.size() + heldButtons.size()]{};
	UINT count = 0;
	for (size_t index = 0; index < heldButtons.size(); ++index)
	{
		if (heldButtons[index])
			releases[count++] = MouseEvent(MouseButtons[index].up, MouseButtons[index].data);
	}
	for (const auto& key : heldKeys)
	{
		if (!key.wVk)
			continue;
		auto& release = releases[count++];
		release.type = INPUT_KEYBOARD;
		release.ki = key;
		release.ki.dwFlags |= KEYEVENTF_KEYUP;
	}
	heldButtons.fill(false);
	heldKeys.fill({});
	hasLastMove = false;
	if (count)
	{
		const UINT sent = SendInput(count, releases, sizeof(INPUT));
		Log("session end: released %u/%u injected input events", sent, count);
	}
}

void HandleCursor(Packet*)
{
	POINT point{};
	GetCursorPos(&point);
	CursorInfo cursor{};
	cursor.x = point.x;
	cursor.y = point.y;
	cursor.screen_w = GetSystemMetrics(SM_CXSCREEN);
	cursor.screen_h = GetSystemMetrics(SM_CYSCREEN);
	MONITORINFO monitor{};
	monitor.cbSize = sizeof(monitor);
	const HMONITOR current = MonitorFromPoint(point, MONITOR_DEFAULTTOPRIMARY);
	if (current && GetMonitorInfoW(current, &monitor))
	{
		cursor.monitor_w = monitor.rcMonitor.right - monitor.rcMonitor.left;
		cursor.monitor_h = monitor.rcMonitor.bottom - monitor.rcMonitor.top;
	}
	SendCmd(Sess().clientSock, CMD_CURSOR_RES, reinterpret_cast<const char*>(&cursor), sizeof(cursor));
}
