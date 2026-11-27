#include "client_shared.h"

void ConRememberCommand(const std::string& line);

/* ---------------- 命令行控制台: 执行 ---------------- */
static const char* kHelp[] =
{
	"==== RemoteControl 命令行帮助 ====",
	"  help | ?                     显示本帮助",
	"  clear                        清空控制台输出",
	"  ping                         测试连通与延迟",
	"  stat                         显示连接/帧率/码率/被控端目录",
	"  shot [文件路径]              截图(控制端当前画面), 默认程序目录 rc_shot_*.jpg",
	"  locate                       定位: 查询被控端鼠标坐标并在画面上打红色十字",
	"  sysinfo                      被控端系统信息(分辨率/内存/CPU/运行时长/沙箱)",
	"  clip get | clip set <文本> | clip clear     读/写/清空被控端剪贴板",
	"  text <文本>                  向被控端逐字发送(仅 ASCII)",
	"  type <文本>                  输入文本(含中文): 写被控端剪贴板 + 自动 Ctrl+V",
	"  [键盘] 鼠标移到远程画面上即可直接打字(画面窗口自动接管键盘焦点)",
	"  mouse <x> <y>                移动被控端鼠标到坐标",
	"  click <x> <y> [l|r|d]        移动并点击(默认左键, d=双击)",
	"  key <名称> [down|up]         按键: a-z 0-9 enter esc tab space shift ctrl alt up down f1-f12 0x41",
	"  taskmgr                      在被控端打开任务管理器(发送 Ctrl+Shift+Esc)",
	"  startmenu                    向被控端发送 Win 键(卡在提权窗口时可尝试切出)",
	"  ls [路径]                    列出被控端目录(缺省=当前目录)",
	"  cd <路径>                    切换被控端当前目录",
	"  get <远端文件> [本机路径]    下载",
	"  put <本机文件> [远端路径]    上传",
	"  mkdir <名称> | rm <路径> | rename <旧> <新>",
	"  screen fps <n> | q <n> | enc <jpeg|png>     调整画面参数",
	"  rec <秒> [m] [k]             录制键鼠(端=录制页下拉: 控制端本机操作/被控端远端采样)",
	"  recstop | recsave [文件] | recplay | recread    停止/保存/按原时序回放/查看录制",
	"  audio start [包长ms] | stop | vol <0-100> | stat    系统声音回传(听被控端的声音)",
	"  cam [on|off|stat|res <宽x高>|fps <n>|q <n>]    被控端摄像头: 独立小窗口实时显示(默认640x360/15fps)",
	"  autostart [on|off|status]     被控端开机自启(计划任务/最高权限, 不弹UAC; 无参数=查询)",
	"  mic start [包长ms] | stop | stat | list | dev <n> | gain <10-800> | vol <0-100>   麦克风(环境声)回传",
	"  dev | dev list               设备列表: 历史设备 + 在线状态(自动保存连接过的设备)",
	"  dev sniff [秒] | dev scan [网段] | dev connect <序号|ip[:port]> | dev add/del/probe   设备发现/管理",
	"=================================="
};

void ExtRunCommand(const std::string& raw)
{
	std::string line = ExtTrim(raw);
	if (line.empty()) return;

	ConRememberCommand(line);

	ConPrint("> %s", line.c_str());
	std::vector<std::string> a = ExtSplit(line);
	if (a.empty()) return;
	std::string cmd = ExtLower(a[0]);
	size_t n = a.size();

	if (cmd == "help" || cmd == "?" || cmd == "h")
	{
		for (size_t i = 0; i < sizeof(kHelp) / sizeof(kHelp[0]); ++i) ConPush(kHelp[i]);
		return;
	}
	if (cmd == "clear" || cmd == "cls") { ConClear(); ConPrint("> clear"); return; }
	if (cmd == "cam" || cmd == "camera")
	{
		std::string sub = (n > 1) ? ExtLower(a[1]) : std::string("on");
		if (sub == "off" || sub == "stop" || sub == "close" || sub == "hide")
		{
			ExtCamStop(true);
			ConPrint("  摄像头: 已停止");
		}
		else if (sub == "on" || sub == "start" || sub == "show" || sub == "win" || sub == "toggle")
		{
			ExtCamToggle(g_hwnd);
		}
		else if (sub == "stat" || sub == "status")
		{
			ExtCamPrintStatus();
			ConPrint("  下次启动参数: %dx%d  %d fps  q%d  (cam res 640x360 | cam res native | cam fps 15 | cam q 70)",
				g_cam_reqW, g_cam_reqH, g_cam_reqFps, g_cam_reqQ);
		}
		else if (sub == "res" || sub == "size")
		{
			int w = 0, h = 0;
			if (n > 2 && sscanf_s(a[2].c_str(), "%dx%d", &w, &h) == 2 && w >= 160 && h >= 120)
			{
				g_cam_reqW = w; g_cam_reqH = h;
				ConPrint("  摄像头: 分辨率 %dx%d (重新 cam on 生效, 越小越流畅)", w, h);
			}
			else if (n > 2)
			{
				g_cam_reqW = 0; g_cam_reqH = 0;
				ConPrint("  摄像头: 使用摄像头原生分辨率 (重新 cam on 生效)");
			}
			else ConPrint("  用法: cam res <宽x高>|native   例: cam res 640x360");
		}
		else if (sub == "fps")
		{
			int v = (n > 2) ? atoi(a[2].c_str()) : 0;
			if (v >= 1 && v <= 60) { g_cam_reqFps = v; ConPrint("  摄像头: %d fps (重新 cam on 生效)", v); }
			else ConPrint("  用法: cam fps <1-60>");
		}
		else if (sub == "q" || sub == "quality")
		{
			int v = (n > 2) ? atoi(a[2].c_str()) : 0;
			if (v >= 10 && v <= 100) { g_cam_reqQ = v; ConPrint("  摄像头: 质量 q%d (重新 cam on 生效)", v); }
			else ConPrint("  用法: cam q <10-100>");
		}
		else
		{
			ConPrint("  用法: cam [on|off|stat|res <宽x高>|fps <n>|q <n>]    on = 弹出独立小窗口并开始采集");
		}
		return;
	}
	if (cmd == "ping")
	{
		if (!SendCmdPacket(CMD_TESTCONNECT, NULL, 0)) ConPrint("  发送失败: 未连接");
		else ConPrint("  ping 已发送 (回复会打印在下方)");
		return;
	}
	if (cmd == "dev" || cmd == "devices" || cmd == "host" || cmd == "hosts")
	{
		DevCommand(a);
		return;
	}
	if (cmd == "autostart" || cmd == "boot" || cmd == "startup")
	{
		std::string sub = (n > 1) ? a[1] : std::string("status");
		int op = 2;
		if (sub == "on" || sub == "1" || sub == "open" || sub == "enable")   op = 1;
		else if (sub == "off" || sub == "0" || sub == "close" || sub == "disable") op = 0;
		if (!SendCmdPacket(CMD_AUTOSTART, (const char*)&op, sizeof(op)))
			ConPrint("  发送失败: 未连接被控端");
		else
			ConPrint("  已请求%s开机自启, 结果见下方", op == 1 ? "开启" : (op == 0 ? "关闭" : "查询"));
		return;
	}
	if (cmd == "audio" || cmd == "sound" || cmd == "mic" || cmd == "microphone")
	{
		bool isMic = (cmd == "mic" || cmd == "microphone");
		SndOut* P = isMic ? SndMic() : SndSys();
		SndInit(P, isMic ? "mic" : "audio", isMic ? "麦克风(环境声)" : "系统声音",
			isMic ? CMD_MIC : CMD_AUDIO, isMic ? CMD_MIC_RES : CMD_AUDIO_RES);
		std::string sub = (n > 1) ? a[1] : std::string("start");
		if (sub == "start" || sub == "on") SndStart(P, (n > 2) ? atoi(a[2].c_str()) : 0);
		else if (sub == "stop" || sub == "off") SndStop(P);
		else if (sub == "stat" || sub == "status") SndStat(P);
		else if (sub == "list" || sub == "devs") SndList(P);
		else if (sub == "dev" || sub == "device")
		{
			if (n > 2) SndSetDev(P, atoi(a[2].c_str()));
			else ConPrint("  当前设备序号: %d (0=系统默认)", P->dev);
		}
		else if (sub == "gain")
		{
			if (n > 2) SndSetGain(P, atoi(a[2].c_str()));
			else ConPrint("  当前采集增益: %d%%", P->gain);
		}
		else if (sub == "vol" || sub == "volume")
		{
			if (n > 2) SndSetVolume(P, atoi(a[2].c_str()));
			else ConPrint("  当前播放音量: %d%%", P->vol);
		}
		else ConPrint("  用法: %s start [包长ms 10-500] | stop | stat | list | dev <n> | gain <10-800> | vol <0-100>", P->name);
		return;
	}
	if (cmd == "stat")
	{
		char buf[512];
		_snprintf_s(buf, _TRUNCATE, "  连接: %s   对端: %s:%d   延迟: %d ms   帧率: %d.%d fps   码率: %d KB/s",
			g_connected ? "已连接" : "未连接", g_ip, g_port, g_last_rtt,
			g_stat_fps_x10 / 10, g_stat_fps_x10 % 10, g_stat_kbps);
		ConPush(buf);
		_snprintf_s(buf, _TRUNCATE, "  被控端目录: %s   编码: %s   画质: %d   请求帧率: %d",
			g_cur_path[0] ? g_cur_path : "(未获取)", g_encoder == RC_ENC_JPEG ? "JPEG" : "PNG", g_quality, g_fps.load());
		ConPush(buf);
		if (g_locate_on)
		{
			_snprintf_s(buf, _TRUNCATE, "  最近定位: 被控端光标 (%d,%d)  屏幕 %dx%d", g_locate_x, g_locate_y, g_locate_sw, g_locate_sh);
			ConPush(buf);
		}
		return;
	}
	if (cmd == "apk" || cmd == "androidapk" || cmd == "android")
	{
		ExtGenerateAndroidApk(g_hwnd);
		return;
	}
	if (cmd == "shot" || cmd == "screenshot")
	{
		ExtSaveShot(n > 1 ? a[1] : std::string());
		return;
	}
	if (cmd == "locate" || cmd == "cur" || cmd == "cursor")
	{
		if (SendCmdPacket(CMD_CURSOR, NULL, 0)) ConPrint("  已请求被控端光标位置 ...");
		else ConPrint("  发送失败: 未连接");
		return;
	}
	if (cmd == "sysinfo" || cmd == "info")
	{
		if (SendCmdPacket(CMD_SYSINFO, NULL, 0)) ConPrint("  已请求被控端系统信息 ...");
		else ConPrint("  发送失败: 未连接");
		return;
	}
	if (cmd == "clip")
	{
		std::string sub = (n > 1) ? ExtLower(a[1]) : std::string("get");
		if (sub == "get")
		{
			ClipReq r; memset(&r, 0, sizeof(r));
			r.op = RC_CLIP_GET;
			SendCmdPacket(CMD_CLIPBOARD, (char*)&r, sizeof(r));
			ConPrint("  已请求被控端剪贴板 ...");
		}
		else if (sub == "set")
		{
			std::string text;
			for (size_t i = 2; i < n; ++i) { if (i > 2) text += " "; text += a[i]; }
			if (text.empty()) { ConPrint("  用法: clip set <文本>"); return; }
			if (!SendClipboard(1, text))
				ConPrint("  写入剪贴板失败: 未连接被控端");
			else
				ConPrint("  已写入被控端剪贴板 (%d 字节文本, 已转 UTF-8 发送)", (int)text.size());
		}
		else
		{
			ClipReq r; memset(&r, 0, sizeof(r));
			r.op = RC_CLIP_CLEAR;
			SendCmdPacket(CMD_CLIPBOARD, (char*)&r, sizeof(r));
			ConPrint("  已清空被控端剪贴板");
		}
		return;
	}
	if (cmd == "text")
	{
		std::string text;
		for (size_t i = 1; i < n; ++i) { if (i > 1) text += " "; text += a[i]; }
		if (text.empty()) { ConPrint("  用法: text <要输入的文本>"); return; }
		const std::string u = ExtGbk2Utf8(text);
		if (!SendCmdPacket(CMD_KEYTEXT, u.data(), (int)u.size())) { ConPrint("  失败: 未连接被控端"); return; }
		ConPrint("  已 Unicode 直投上屏 %d 个字符(中文/表情均可用)", (int)text.size());
		return;
	}
	if (cmd == "type")
	{
		/* 含中文的文本输入: 先把文本写进被控端剪贴板, 再在被控端按 Ctrl+V 粘贴。
		   同一个 TCP 连接上是顺序处理的, 所以不必 sleep 等待。 */
		std::string text;
		for (size_t i = 1; i < n; ++i) { if (i > 1) text += " "; text += a[i]; }
		if (text.empty()) { ConPrint("  用法: type <文本>   (含中文也可)"); return; }
		const std::string u = ExtGbk2Utf8(text);
		if (!SendCmdPacket(CMD_KEYTEXT, u.data(), (int)u.size())) { ConPrint("  失败: 未连接被控端"); return; }
		ConPrint("  已 Unicode 直投上屏 %d 个字符(不再占用被控端剪贴板)", (int)text.size());
		return;
	}
	if (cmd == "mouse" || cmd == "click")
	{
		if (n < 3) { ConPrint("  用法: %s <x> <y> [l|r|d]", cmd.c_str()); return; }
		int x = atoi(a[1].c_str()), y = atoi(a[2].c_str());
		Mouse m; memset(&m, 0, sizeof(m));
		m.action = MOUSE_MOVE; m.ptXY.x = x; m.ptXY.y = y;
		SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
		if (cmd == "click")
		{
			std::string bt = (n > 3) ? ExtLower(a[3]) : std::string("l");
			int down, up;
			if (bt == "r" || bt == "right") { down = MOUSE_RDOWN; up = MOUSE_RUP; }
			else if (bt == "m" || bt == "middle") { down = MOUSE_MDOWN; up = MOUSE_MUP; }
			else { down = MOUSE_LDOWN; up = MOUSE_LUP; }
			Sleep(60);
			memset(&m, 0, sizeof(m)); m.action = down; m.ptXY.x = x; m.ptXY.y = y;
			SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
			Sleep(40);
			memset(&m, 0, sizeof(m)); m.action = up; m.ptXY.x = x; m.ptXY.y = y;
			SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
			if (bt == "d" || bt == "double")
			{
				Sleep(60);
				memset(&m, 0, sizeof(m)); m.action = MOUSE_LDOWN; m.ptXY.x = x; m.ptXY.y = y;
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
				Sleep(40);
				memset(&m, 0, sizeof(m)); m.action = MOUSE_LUP; m.ptXY.x = x; m.ptXY.y = y;
				SendCmdPacket(CMD_MOUSE, (char*)&m, sizeof(m));
			}
		}
		ConPrint("  已发送 %s (%d, %d)", cmd.c_str(), x, y);
		return;
	}
	if (cmd == "key" || cmd == "keydown" || cmd == "keyup")
	{
		if (n < 2) { ConPrint("  用法: key <名称> [down|up]"); return; }
		int vk = ExtVkFromName(a[1]);
		if (vk == 0) { ConPrint("  未知按键: %s", a[1].c_str()); return; }
		bool up = (cmd == "keyup");
		if (n > 2) { std::string s = ExtLower(a[2]); up = (s == "up"); }
		ExtSendKey(vk, up);
		ConPrint("  已发送按键 VK=0x%02X (%s)", vk, up ? "抬起" : "按下");
		return;
	}
	if (cmd == "taskmgr")
	{
		/* 在被控端打开任务管理器: Ctrl+Shift+Esc(控制端本机的 Ctrl+Shift+Esc 只开本机) */
		ExtSendKey(VK_CONTROL, false);
		ExtSendKey(VK_SHIFT, false);
		ExtSendKey(VK_ESCAPE, false);
		ExtSendKey(VK_ESCAPE, true);
		ExtSendKey(VK_SHIFT, true);
		ExtSendKey(VK_CONTROL, true);
		ConPrint("  已向被控端发送 Ctrl+Shift+Esc(任务管理器)");
		return;
	}
	if (cmd == "startmenu" || cmd == "win")
	{
		ExtSendKey(VK_LWIN, false);
		ExtSendKey(VK_LWIN, true);
		ConPrint("  已向被控端发送 Win 键(可尝试切出被挡住的窗口)");
		return;
	}
	if (cmd == "ls" || cmd == "dir")
	{
		if (ExtReqListPath(n > 1 ? a[1] : FileBrowseDirectory()))
			ConPrint("  已请求目录列表");
		return;
	}
	if (cmd == "cd")
	{
		if (n < 2) { ConPrint("  用法: cd <路径>"); return; }
		ExtReqListPath(a[1]);
		return;
	}
	if (cmd == "get")
	{
		if (n < 2) { ConPrint("  用法: get <远端文件> [本机路径]"); return; }
		ExtStartDownload(a[1], n > 2 ? a[2] : std::string());
		return;
	}
	if (cmd == "put")
	{
		if (n < 2) { ConPrint("  用法: put <本机文件> [远端路径]"); return; }
		ExtStartUpload(a[1], n > 2 ? a[2] : std::string());
		return;
	}
	if (cmd == "mkdir" || cmd == "md")
	{
		if (n < 2) { ConPrint("  用法: mkdir <名称>"); return; }
		if (SendFileOp(RC_OP_MKDIR, JoinPath(FileBrowseDirectory(), a[1]), "", ClientConnection()))
			ConPrint("  已请求新建目录: %s", a[1].c_str());
		return;
	}
	if (cmd == "rm" || cmd == "del")
	{
		if (n < 2) { ConPrint("  用法: rm <路径>"); return; }
		if (SendFileOp(RC_OP_DELETE, a[1], "", ClientConnection()))
			ConPrint("  已请求删除: %s", a[1].c_str());
		return;
	}
	if (cmd == "rename" || cmd == "mv")
	{
		if (n < 3) { ConPrint("  用法: rename <旧> <新>"); return; }
		if (SendFileOp(RC_OP_RENAME, a[1], a[2], ClientConnection()))
			ConPrint("  已请求重命名: %s -> %s", a[1].c_str(), a[2].c_str());
		return;
	}
	if (cmd == "screen")
	{
		if (n < 3) { ConPrint("  用法: screen fps <n> | screen q <n> | screen enc <jpeg|png>"); return; }
		std::string sub = ExtLower(a[1]);
		if (sub == "fps")
		{
			const int value = atoi(a[2].c_str());
			g_fps.store(value < 1 ? 1 : value > 60 ? 60 : value);
		}
		else if (sub == "q" || sub == "quality")
		{
			g_quality = atoi(a[2].c_str());
			if (g_quality < 1) g_quality = 1;
			if (g_quality > 100) g_quality = 100;
		}
		else if (sub == "enc" || sub == "encode")
		{
			std::string e = ExtLower(a[2]);
			g_encoder = (e == "jpeg" || e == "jpg") ? RC_ENC_JPEG : RC_ENC_PNG;
		}
		else { ConPrint("  未知子命令: %s", sub.c_str()); return; }
		ApplyScreenCtrl(true);
		char fpsText[8], qualityText[8];
		sprintf_s(fpsText, "%d", g_fps.load());
		sprintf_s(qualityText, "%d", g_quality);
		const auto syncCombo = [](int id, const char* value) {
			if (HWND combo = g_hwnd ? GetDlgItem(g_hwnd, id) : NULL)
			{
				const auto text = reinterpret_cast<LPARAM>(value);
				LRESULT index = SendMessageA(combo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), text);
				if (index == CB_ERR)
					index = SendMessageA(combo, CB_ADDSTRING, 0, text);
				if (index >= 0)
					SendMessageA(combo, CB_SETCURSEL, index, 0);
			}
		};
		syncCombo(IDC_COMBO_FPS, fpsText);
		syncCombo(IDC_COMBO_Q, qualityText);
		syncCombo(IDC_COMBO_ENC, g_encoder == RC_ENC_JPEG ? "JPEG" : "PNG");
		ConPrint("  画面参数: fps=%d quality=%d enc=%s", g_fps.load(), g_quality, g_encoder == RC_ENC_JPEG ? "JPEG" : "PNG");
		return;
	}
	if (cmd == "rec")
	{
		int sec = (n > 1) ? atoi(a[1].c_str()) : 10;
		int flags = 0;
		if (n <= 2) flags = RC_REC_MOUSE | RC_REC_KEY;
		else
		{
			for (size_t i = 2; i < n; ++i)
			{
				std::string f = ExtLower(a[i]);
				if (f == "m" || f == "mouse") flags |= RC_REC_MOUSE;
				if (f == "k" || f == "key" || f == "keyboard") flags |= RC_REC_KEY;
			}
		}
		if (flags == 0) flags = RC_REC_MOUSE | RC_REC_KEY;
		ExtStartRecord(sec, flags);
		return;
	}
	if (cmd == "recstop") { ExtStopRecord(); return; }
	if (cmd == "recsave") { ExtRecSaveToFile(n > 1 ? a[1] : std::string()); return; }
	if (cmd == "recplay") { ExtReplayStart(); return; }
	if (cmd == "recread")
	{
		ConPrint("  最近录制: %d 字节", (int)g_rec_text.size());
		HWND ed = (g_hwnd != NULL) ? GetDlgItem(g_hwnd, IDC_EDIT_RECOUT) : NULL;
		if (ed != NULL) SetWindowTextA(ed, g_rec_text.c_str());
		return;
	}
	ConPrint("  未知命令: %s   (输入 help 查看全部命令)", cmd.c_str());
}
