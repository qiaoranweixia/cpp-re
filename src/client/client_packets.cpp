#include "client_shared.h"
#include "client_packets.h"

static bool ExtOnPacket(Packet* packet, ULONGLONG connection);

void HandleServerPacket(Packet* p, unsigned long long connection)
{
	if (ExtOnPacket(p, connection))
		return;
	if (FilesOnPacket(p, connection))
		return;
	switch (p->header.cmd)
	{
	case CMD_SCREEN:
		HandleScreenPacket(p, connection);
		break;

	case CMD_HEARTBEAT:
		g_last_hb = GetTickCount64();
		break;

	case CMD_TESTCONNECT:
		LogLine("连接测试成功");
		break;

	default:
		LogLine("未知响应 cmd=%d len=%d", p->header.cmd, p->header.body_len);
		break;
	}
}

/* ---------------- 回包文本解析: 跳过固定头部结构 ---------------- */
std::string ExtTextAfterHead(const char* body, int len, int headSize)
{
	if (len <= headSize)
		return std::string();
	return std::string(body + headSize, (size_t)(len - headSize));
}


/* ---------------- 键盘鼠标录制回包 ---------------- */
bool ExtOnInputLog(const char* body, int len)
{
	if (len < (int)sizeof(InputLog))
		return true;
	InputLog h;
	memcpy(&h, body, sizeof(h));
	std::string text = ExtTextAfterHead(body, len, (int)sizeof(InputLog));
	g_rec_text += text;
	if (h.last != 0)
	{
		g_rec_expect = false;
		HWND h2 = g_hwnd;
		if (h2 != NULL)
		{
			SetWindowTextA(GetDlgItem(h2, IDC_EDIT_RECOUT), g_rec_text.c_str());
			char st[128];
			_snprintf_s(st, _TRUNCATE, "状态: 已完成 (%d 字节)", (int)g_rec_text.size());
			SetWindowTextA(GetDlgItem(h2, IDC_REC_STATUS), st);
		}
		ConPrint("  录制完成，共接收 %d 字节", (int)g_rec_text.size());
		int n = 0;
		for (size_t i = 0; i < g_rec_text.size(); ++i)
			if (g_rec_text[i] == '\n')
				++n;
		ConPrint("  数据已显示在“键鼠录制”页，可用“回放”或“保存文件”");
		(void)n;
	}
	else
	{
		if (g_hwnd != NULL)
		{
			char st[128];
			_snprintf_s(st, _TRUNCATE, "状态: 接收中 (%d 字节)", (int)g_rec_text.size());
			SetWindowTextA(GetDlgItem(g_hwnd, IDC_REC_STATUS), st);
		}
	}
	return true;
}

static bool ExtOnPacket(Packet* p, ULONGLONG connection)
{
	if (p == NULL)
		return false;
	const char* body = p->body;
	int len = p->header.body_len;

	switch (p->header.cmd)
	{
	case CMD_CLIP_CHANNEL:   /* v9: 剪贴板同步虚拟通道(文本/位图/文件延迟渲染) */
		CClipHandleChannel(p);
		return true;

	case CMD_CAMERA_FRAME:
	case CMD_CAMERA_RES:
		ExtCamReceive(p, connection);
		return true;

	case CMD_AUDIO_FRAME:    /* 系统声音 PCM */
	case CMD_MIC_FRAME:      /* 麦克风 PCM */
	{
		bool isMic = (p->header.cmd == CMD_MIC_FRAME);
		SndOut* P = isMic ? SndMic() : SndSys();
		SndInit(P, isMic ? "mic" : "audio", isMic ? "麦克风(环境声)" : "系统声音",
			isMic ? CMD_MIC : CMD_AUDIO, isMic ? CMD_MIC_RES : CMD_AUDIO_RES);
		if (len < (int)sizeof(AudioFrameHead)) return true;
		AudioFrameHead ah;
		memcpy(&ah, body, sizeof(ah));
		int pcm = len - (int)sizeof(ah);
		if (ah.bytes > 0 && ah.bytes < pcm) pcm = ah.bytes;
		if ((ah.flags & RC_AF_FIRST) && P->on)
			ConPrint("  %s回传开始: %d Hz / %d ch / %d bit, 每包 %d 字节", P->label, ah.rate, ah.ch, ah.bits, ah.bytes);
		SndPlay(P, body + sizeof(ah), pcm, ah.rate, ah.ch);
		return true;
	}

	case CMD_AUDIO_RES:      /* 声音状态文本 */
	case CMD_MIC_RES:        /* 麦克风状态文本 */
	{
		const bool isMicRes = (p->header.cmd == CMD_MIC_RES);
		std::string txt;
		if (len > 0) txt.assign(body, (size_t)len);
		while (!txt.empty() && (txt[txt.size() - 1] == '\r' || txt[txt.size() - 1] == '\n' || txt[txt.size() - 1] == 0)) txt.erase(txt.size() - 1);
		if (!txt.empty()) ConPrint("  %s: %s", isMicRes ? "麦克风" : "声音", txt.c_str());
		return true;
	}

	case CMD_HELLO_RES:      /* 被控端版本/能力信息 */
	{
		HelloInfo hi;
		memset(&hi, 0, sizeof(hi));
		const int n = (len < (int)sizeof(hi)) ? len : (int)sizeof(hi);
		if (n > 0)
			memcpy(&hi, body, (size_t)n);
		if (hi.build[0] == 0)
			strcpy_s(hi.build, sizeof(hi.build), "(未知版本)");

		InterlockedExchange(&g_server_hello, 1);
		g_server_proto = hi.proto_version;
		LogLine("被控端版本: %s (协议 v%d, 能力 0x%X)", hi.build, hi.proto_version, hi.caps);
		ConPrint("被控端版本: %s", hi.build);
		if (strstr(hi.build, "普通权限") != NULL)
			ConPrint("  注意: 被控端是普通权限 —— 打开任务管理器等提权窗口后, Windows 会禁止远程注入输入(UIPI),"
			         " 届时鼠标键盘会失效、退不出来。请以管理员身份运行被控端(或在被控端关掉那个窗口)。");
		ConPrint("  协议 v%d, 能力: %s%s%s%s%s%s",
			hi.proto_version,
			(hi.caps & RC_CAP_SCREEN)    ? "屏幕 " : "",
			(hi.caps & RC_CAP_FILE)      ? "文件 " : "",
			(hi.caps & RC_CAP_SYSINFO)   ? "系统信息 " : "",
			(hi.caps & RC_CAP_CURSOR)    ? "定位 " : "",
			(hi.caps & RC_CAP_INPUTREC)  ? "键鼠录制 " : "",
			(hi.caps & RC_CAP_CLIPBOARD) ? "剪贴板 " : "");
		{
			char cap2[192] = { 0 };
			if (hi.caps & RC_CAP_AUDIO)  strcat_s(cap2, "系统声音 ");
			if (hi.caps & RC_CAP_CAMERA) strcat_s(cap2, "摄像头 ");
			if (hi.caps & RC_CAP_MIC)    strcat_s(cap2, "麦克风 ");
			if (cap2[0]) ConPrint("  高级能力: %s", cap2);
			else ConPrint("  高级能力: 无 (被控端 exe 较旧, 不支持声音/摄像头/麦克风)");
			ConPrint("  提示: 听被控端声音 -> 左侧[工具]页的 [系统声音(被控端->本机)] 按钮, 或输入 audio start");
			ConPrint("        被控端摄像头 -> [摄像头] 按钮 或 cam on (默认 640x360 流畅模式, 可用 cam res 调整)");
		}
		/* 连上就自动开启被控端系统声音回传(本机自测也开: 环回采集只是把本机正在放的声音再播一遍,
		   不会啸叫; 会啸叫的是麦克风, 那个不自动开、需要手动点按钮) */
		if (hi.caps & RC_CAP_AUDIO)
		{
			ConPrint("  已自动开启被控端系统声音回传(音量 100%%, 'audio vol <0-100>' 调整, 'audio stop' 关闭)");
			SndStart(SndSys(), 0);
		}
		if (hi.proto_version < RC_PROTO_VERSION)
			ConPrint("  注意: 被控端协议较旧(v%d < v%d)，部分新功能可能无响应，建议更新被控端 exe。",
				hi.proto_version, RC_PROTO_VERSION);
		ExtConsoleRefresh(g_hwnd);
		return true;
	}

	case CMD_CURSOR_RES:
	{
		if (len < (int)sizeof(CursorInfo))
			return true;
		CursorInfo ci;
		memcpy(&ci, body, sizeof(ci));
		const bool inView = ci.x >= 0 && ci.y >= 0 && ci.x < ci.screen_w && ci.y < ci.screen_h;
		EnterCriticalSection(&g_state_lock);
		g_locate_x = ci.x;
		g_locate_y = ci.y;
		g_locate_sw = ci.screen_w;
		g_locate_sh = ci.screen_h;
		g_locate_on = inView;
		LeaveCriticalSection(&g_state_lock);
		ConPrint("  光标 (%d, %d)  当前画面 %dx%d  光标所在显示器 %dx%d",
			ci.x, ci.y, ci.screen_w, ci.screen_h, ci.monitor_w, ci.monitor_h);
		ConPrint(inView ? "  已在远程画面标记光标位置" : "  光标在当前画面范围之外");
		if (g_view != NULL)
			InvalidateRect(g_view, NULL, FALSE);
		return true;
	}

	case CMD_AUTOSTART_RES:
	{
		std::string t = ExtTextAfterHead(body, len, 0);
		ConPrint("----------------- 被控端开机自启 -----------------");
		std::string line;
		for (size_t i = 0; i <= t.size(); ++i)
		{
			char ch = (i < t.size()) ? t[i] : '\n';
			if (ch == '\r')
				continue;
			if (ch == '\n')
			{
				if (!line.empty())
				{
					ConPrint("  %s", line.c_str());
					line.clear();
				}
			}
			else
			{
				line.push_back(ch);
			}
		}
		ConPrint("--------------------------------------------------");
		return true;
	}

	case CMD_SYSINFO_RES:
	{
		std::string t = ExtTextAfterHead(body, len, 0);
		ConPrint("---------------- 被控端系统信息 ----------------");
		std::string line;
		for (size_t i = 0; i <= t.size(); ++i)
		{
			char ch = (i < t.size()) ? t[i] : '\n';
			if (ch == '\r')
				continue;
			if (ch == '\n')
			{
				if (!line.empty())
				{
					ConPrint("  %s", line.c_str());
					line.clear();
				}
			}
			else
			{
				line.push_back(ch);
			}
		}
		ConPrint("------------------------------------------------");
		return true;
	}

	case CMD_CLIPBOARD_RES:
	{
		/* 回包体: ClipReq 头 + UTF-8 文本 */
		int op = -1;
		if (len >= (int)sizeof(ClipReq))
		{
			ClipReq r0;
			memcpy(&r0, body, sizeof(r0));
			if (r0.op >= 0 && r0.op <= 2) op = r0.op;
		}
		int off = (op >= 0) ? (int)sizeof(ClipReq) : 0;   /* 兼容旧被控端(无头) */
		std::string u8 = ExtTextAfterHead(body, len, off);
		std::string g = ExtUtf8ToGbk(u8);
		if (g.compare(0, 3, "ok:") == 0 || g.compare(0, 4, "err:") == 0)
		{
			ConPrint("  剪贴板操作完成: %s", g.c_str());
		}
		else
		{
			ConPrint("  被控端剪贴板(%d 字节):", (int)g.size());
			if (!g.empty())
				ConPrint("  %s", g.c_str());
			if (g_hwnd != NULL)
				SetWindowTextA(GetDlgItem(g_hwnd, IDC_EDIT_CLIPTXT), g.c_str());
		}
		return true;
	}

	case CMD_FILE_LIST_RES:
	{
		/* 目录列表回包: "@path\t<dir>\n" + 每行 "<kind>\t<name>\t<size>\t<time>" */
		std::string t = ExtTextAfterHead(body, len, 0);
		if (t.compare(0, 6, "@path\t") == 0)
		{
			size_t nl = t.find('\n');
			std::string dir = t.substr(6, (nl == std::string::npos) ? std::string::npos : nl - 6);
			ConPrint("  被控端目录: %s", dir.c_str());
			t.erase(0, (nl == std::string::npos) ? t.size() : nl + 1);
		}
		if (t.compare(0, 4, "err:") == 0)
		{
			ConPrint("  目录读取失败: %s", t.c_str() + 4);
			return true;
		}
		int shown = 0;
		size_t pos = 0;
		while (pos < t.size())
		{
			size_t nl = t.find('\n', pos);
			std::string line = t.substr(pos, (nl == std::string::npos) ? std::string::npos : nl - pos);
			pos = (nl == std::string::npos) ? t.size() : nl + 1;
			if (!line.empty() && line[line.size() - 1] == '\r')
				line.erase(line.size() - 1);
			size_t t1 = line.find('\t');
			if (t1 == std::string::npos) continue;
			size_t t2 = line.find('\t', t1 + 1);
			if (t2 == std::string::npos) continue;
			size_t t3 = line.find('\t', t2 + 1);
			if (t3 == std::string::npos) continue;
			char kind = line[0];
			std::string name = line.substr(t1 + 1, t2 - t1 - 1);
			std::string size = line.substr(t2 + 1, t3 - t2 - 1);
			ConPrint("  %s %10s  %s", (kind == 'D' || kind == 'd') ? "[DIR] " : "      ", size.c_str(), name.c_str());
			shown++;
		}
		ConPrint("  -------- 共 %d 项 --------", shown);
		return false;   /* 继续交给 HandleFileListPacket 刷新文件页 */
	}

	case CMD_INPUT_LOG:
		return ExtOnInputLog(body, len);

	default:
		break;
	}
	return false;
}
