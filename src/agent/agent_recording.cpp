#include "agent_recording.h"
#include "agent_session.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <system_error>
#include <thread>

namespace
{
struct Recording
{
	InputRecReq request{};
	SOCKET socket = INVALID_SOCKET;
	unsigned long long sessionId = 0;
	HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	std::atomic<bool> cancelled{ false };
	std::atomic<bool> finished{ false };
	~Recording() { if (stop) CloseHandle(stop); }
};

std::shared_ptr<Recording> activeRecording;
constexpr size_t RecordChunkBytes = 48 * 1024;
constexpr size_t MaxEvents = 400000;

const char* VkName(int vk)
{
	thread_local char buf[32];
	if (vk >= 'A' && vk <= 'Z') { buf[0] = (char)vk; buf[1] = 0; return buf; }
	if (vk >= '0' && vk <= '9') { buf[0] = (char)vk; buf[1] = 0; return buf; }
	if (vk >= VK_F1 && vk <= VK_F24) { _snprintf_s(buf, _TRUNCATE, "F%d", vk - VK_F1 + 1); return buf; }
	if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) { _snprintf_s(buf, _TRUNCATE, "小键盘%d", vk - VK_NUMPAD0); return buf; }
	switch (vk)
	{
	case VK_SPACE: return "空格";
	case VK_RETURN: return "回车";
	case VK_TAB: return "Tab";
	case VK_ESCAPE: return "Esc";
	case VK_BACK: return "退格";
	case VK_DELETE: return "Delete";
	case VK_LSHIFT: case VK_SHIFT: return "Shift";
	case VK_RSHIFT: return "右Shift";
	case VK_LCONTROL: case VK_CONTROL: return "Ctrl";
	case VK_RCONTROL: return "右Ctrl";
	case VK_LMENU: case VK_MENU: return "Alt";
	case VK_RMENU: return "右Alt";
	case VK_LWIN: return "Win";
	case VK_RWIN: return "右Win";
	case VK_CAPITAL: return "大写锁定";
	case VK_LEFT: return "左方向";
	case VK_RIGHT: return "右方向";
	case VK_UP: return "上方向";
	case VK_DOWN: return "下方向";
	case VK_HOME: return "Home";
	case VK_END: return "End";
	case VK_PRIOR: return "PgUp";
	case VK_NEXT: return "PgDn";
	case VK_INSERT: return "Insert";
	case VK_SNAPSHOT: return "PrintScreen";
	case VK_OEM_1: return ";";
	case VK_OEM_2: return "/";
	case VK_OEM_3: return "`";
	case VK_OEM_4: return "[";
	case VK_OEM_5: return "\\";
	case VK_OEM_6: return "]";
	case VK_OEM_7: return "'";
	case VK_OEM_PLUS: return "=";
	case VK_OEM_MINUS: return "-";
	case VK_OEM_COMMA: return ",";
	case VK_OEM_PERIOD: return ".";
	}
	_snprintf_s(buf, _TRUNCATE, "VK%02X", vk);
	return buf;
}

void SendStatus(const std::string& status, bool last)
{
	const InputLog header{ 0, last ? 1 : 0 };
	std::string packet(reinterpret_cast<const char*>(&header), sizeof(header));
	packet += status;
	SendCmd(Sess().clientSock, CMD_INPUT_LOG, packet.data(), static_cast<int>(packet.size()));
}

void SendRecording(const Recording& recording, const std::string& log)
{
	std::array<char, sizeof(InputLog) + RecordChunkBytes> packet{};
	int index = 0;
	for (size_t offset = 0; offset < log.size() && !recording.cancelled; offset += RecordChunkBytes)
	{
		const auto bytes = (std::min)(log.size() - offset, RecordChunkBytes);
		const InputLog header{ index++, offset + bytes == log.size() ? 1 : 0 };
		memcpy(packet.data(), &header, sizeof(header));
		memcpy(packet.data() + sizeof(header), log.data() + offset, bytes);
		if (!SendSessionCmd(recording.socket, CMD_INPUT_LOG, packet.data(),
			static_cast<int>(sizeof(header) + bytes), recording.sessionId))
			break;
	}
}

void RecordInput(const std::shared_ptr<Recording>& recording)
{
	const auto& request = recording->request;
	const ULONGLONG started = GetTickCount64();
	POINT previous{};
	GetCursorPos(&previous);
	std::array<bool, 256> held{};
	for (int vk = 0; vk < static_cast<int>(held.size()); ++vk)
		held[vk] = (GetAsyncKeyState(vk) & 0x8000) != 0;

	std::string log;
	size_t events = 0;
	const auto add = [&](const char* line)
	{
		if (events < MaxEvents)
		{
			log += line;
			log += "\r\n";
			++events;
		}
	};

	constexpr int mouseKeys[] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON };
	constexpr const char* mouseNames[] = { "left", "right", "middle" };
	while (!recording->cancelled)
	{
		const auto elapsed = GetTickCount64() - started;
		if (request.duration_ms > 0 && elapsed >= static_cast<ULONGLONG>(request.duration_ms))
			break;
		DWORD wait = request.sample_ms;
		if (request.duration_ms > 0)
			wait = static_cast<DWORD>((std::min)(static_cast<ULONGLONG>(wait),
				static_cast<ULONGLONG>(request.duration_ms) - elapsed));
		if (WaitForSingleObject(recording->stop, wait) != WAIT_TIMEOUT || recording->cancelled)
			break;

		const DWORD time = static_cast<DWORD>(GetTickCount64() - started);
		char line[192];
		if (request.flags & RC_REC_MOUSE)
		{
			POINT point = previous;
			GetCursorPos(&point);
			if (point.x != previous.x || point.y != previous.y)
			{
				_snprintf_s(line, _TRUNCATE, "t=%lu\tmouse\tmove\t%ld\t%ld", time, point.x, point.y);
				add(line);
				previous = point;
			}
			for (size_t button = 0; button < _countof(mouseKeys); ++button)
			{
				const int key = mouseKeys[button];
				const bool down = (GetAsyncKeyState(key) & 0x8000) != 0;
				if (down == held[key])
					continue;
				_snprintf_s(line, _TRUNCATE, "t=%lu\tmouse\t%s\t%s\t%ld\t%ld",
					time, mouseNames[button], down ? "down" : "up", point.x, point.y);
				add(line);
				held[key] = down;
			}
		}
		if (request.flags & RC_REC_KEY)
		{
			for (int key = 8; key < static_cast<int>(held.size()); ++key)
			{
				const bool down = (GetAsyncKeyState(key) & 0x8000) != 0;
				if (down == held[key])
					continue;
				_snprintf_s(line, _TRUNCATE, "t=%lu\tkey\t%02X\t%s\t%s",
					time, key, down ? "down" : "up", VkName(key));
				add(line);
				held[key] = down;
			}
		}
	}

	if (!recording->cancelled)
	{
		log.insert(0, "# 录制结束: 共 " + std::to_string(events) + " 个事件\r\n");
		SendRecording(*recording, log);
	}
	recording->finished = true;
}
}

void CancelInputRecording()
{
	if (!activeRecording)
		return;
	activeRecording->cancelled = true;
	SetEvent(activeRecording->stop);
	activeRecording.reset();
}

void HandleInputRec(Packet* packet)
{
	InputRecReq request{};
	if (packet->header.body_len >= static_cast<int>(sizeof(request)))
		memcpy(&request, packet->body, sizeof(request));
	request.flags &= RC_REC_MOUSE | RC_REC_KEY;
	const bool active = activeRecording && !activeRecording->finished;

	if (request.stop)
	{
		if (active)
			SetEvent(activeRecording->stop);
		else
			SendStatus("# 当前没有正在进行的录制\r\n", true);
		return;
	}
	if (!request.flags)
	{
		SendStatus(active ? "# 录制状态: 进行中\r\n" : "# 录制状态: 空闲\r\n", !active);
		return;
	}
	if (active)
	{
		SendStatus("# 已有录制在进行中，请先停止\r\n", false);
		return;
	}

	if (request.sample_ms < 5 || request.sample_ms > 500)
		request.sample_ms = 15;
	request.duration_ms = (std::max)(request.duration_ms, 0);
	const auto recording = std::make_shared<Recording>();
	if (!recording->stop)
	{
		SendStatus("# 录制停止事件创建失败\r\n", true);
		return;
	}
	recording->request = request;
	recording->socket = Sess().clientSock;
	recording->sessionId = Sess().sessionId.load();
	activeRecording = recording;
	SendStatus("# 开始录制\r\n", false);
	try
	{
		std::thread(RecordInput, recording).detach();
	}
	catch (const std::system_error&)
	{
		activeRecording.reset();
		SendStatus("# 录制线程创建失败\r\n", true);
	}
}
