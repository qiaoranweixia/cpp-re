# -*- coding: utf-8 -*-
"""按分析清单修 agent/协议 侧: 沙箱越权、上传泄漏、mutex、headless 抖动、剪贴板通道。"""
import sys


def patch(path, pairs, crlf=True):
    text = open(path, "r", encoding="utf-8-sig", newline="").read()
    for old, new in pairs:
        if crlf:
            old, new = old.replace("\n", "\r\n"), new.replace("\n", "\r\n")
        assert old in text, (path, old[:70])
        text = text.replace(old, new, 1)
    open(path, "w", encoding="utf-8-sig", newline="").write(text)
    print("patched:", path)


def main():
    # ---------- agent_common.h: 去掉自包含 ----------
    patch(r"src\agent\agent_common.h", [
        ('#define WIN32_LEAN_AND_MEAN\n#include "agent_common.h"\n',
         '#define WIN32_LEAN_AND_MEAN\n'),
    ])

    # ---------- protocol.h: 中文长路径不再截断 ----------
    patch(r"src\common\protocol.h", [
        ("\tchar               name[520];/* 路径: 被控端侧为绝对路径; 控制端侧为本地路径 */",
         "\tchar               name[1024];/* 路径: 被控端侧为绝对路径; 控制端侧为本地路径(UTF-8) */"),
    ])

    # ---------- agent_fs.cpp: 沙箱边界 + 上传句柄/写入校验 ----------
    patch(r"src\agent\agent_fs.cpp", [
        (
            """bool PathAllowed(const std::string& path)
{
	if (HasDotDot(path)) return false;
	if (Fs().root.empty()) return true;
	std::string a = path, b = Fs().root;
	for (size_t i = 0; i < a.size(); ++i) a[i] = LowCh(a[i]);
	for (size_t i = 0; i < b.size(); ++i) b[i] = LowCh(b[i]);
	if (a.size() < b.size()) return false;
	return a.compare(0, b.size(), b) == 0;
}""",
            """bool PathAllowed(const std::string& path)
{
	if (HasDotDot(path)) return false;
	if (Fs().root.empty()) return true;
	std::string a = path, b = Fs().root;
	/* 统一分隔符再做前缀比较, 否则 C:/root 与 C:\\root 混用会绕过检查 */
	for (size_t i = 0; i < a.size(); ++i) { if (a[i] == '/') a[i] = '\\\\'; a[i] = LowCh(a[i]); }
	for (size_t i = 0; i < b.size(); ++i) { if (b[i] == '/') b[i] = '\\\\'; b[i] = LowCh(b[i]); }
	while (b.size() > 1 && b[b.size() - 1] == '\\\\') b.erase(b.size() - 1);
	if (a.size() < b.size()) return false;
	if (a.compare(0, b.size(), b) != 0) return false;
	if (a.size() == b.size()) return true;
	return a[b.size()] == '\\\\';   /* 必须是子路径, 不能是 C:\\root_evil 这种同前缀 */
}""",
        ),
        (
            """				if (req.offset > 0)
					_fseeki64(fb, (long long)req.offset, SEEK_SET);
				Fs().uploads[req.file_id] = fb;""",
            """				if (req.offset > 0)
					_fseeki64(fb, (long long)req.offset, SEEK_SET);
				std::map<unsigned int, FILE*>::iterator old = Fs().uploads.find(req.file_id);
				if (old != Fs().uploads.end() && old->second != NULL) fclose(old->second);
				Fs().uploadFail.erase(req.file_id);
				Fs().uploads[req.file_id] = fb;""",
        ),
        (
            """	if (req.offset > 0)
		_fseeki64(fp, (long long)req.offset, SEEK_SET);

	Fs().uploads[req.file_id] = fp;""",
            """	if (req.offset > 0)
		_fseeki64(fp, (long long)req.offset, SEEK_SET);

	{
		std::map<unsigned int, FILE*>::iterator old = Fs().uploads.find(req.file_id);
		if (old != Fs().uploads.end() && old->second != NULL) fclose(old->second);   /* 重复 id: 先关旧句柄 */
	}
	Fs().uploadFail.erase(req.file_id);
	Fs().uploads[req.file_id] = fp;""",
        ),
        (
            """	int payload = p->header.body_len - (int)sizeof(FileChunk);
	if (payload > 0)
		fwrite(p->body + sizeof(FileChunk), 1, (size_t)payload, it->second);""",
            """	int payload = p->header.body_len - (int)sizeof(FileChunk);
	if (payload > 0)
	{
		if (fwrite(p->body + sizeof(FileChunk), 1, (size_t)payload, it->second) != (size_t)payload)
		{
			Log("upload write failed id=%u (disk full?)", c.file_id);
			Fs().uploadFail[it->first] = 1;
		}
	}""",
        ),
    ])

    # ---------- agent_main.cpp: Global mutex 打不开 = 已有更高权限实例 ----------
    patch(r"src\agent\agent_main.cpp", [
        (
            """	HANDLE mutex = CreateMutexA(NULL, FALSE, mutexName);

	bool tookOver = (mutex != NULL && GetLastError() != ERROR_ALREADY_EXISTS);""",
            """	HANDLE mutex = CreateMutexA(NULL, FALSE, mutexName);
	const DWORD mutexErr = GetLastError();

	/* Global\\\\ 对象由高权限实例创建时, 普通用户 CreateMutex 会 ACCESS_DENIED ——
	   这同样说明"已有实例", 绝不能当成"没人在跑"去抢端口。 */
	bool tookOver = (mutex != NULL && mutexErr != ERROR_ALREADY_EXISTS);""",
        ),
        (
            """			mutex = CreateMutexA(NULL, FALSE, mutexName);

			tookOver = (mutex != NULL && GetLastError() != ERROR_ALREADY_EXISTS);

		}

		if (!tookOver)

		{

			int n = KillOtherAgentProcesses();""",
            """			mutex = CreateMutexA(NULL, FALSE, mutexName);

			tookOver = (mutex != NULL && GetLastError() != ERROR_ALREADY_EXISTS);

		}

		if (!tookOver)

		{

			int n = KillOtherAgentProcesses();""",
        ),
    ])

    # ---------- agent_screen.cpp: headless 分辨率防抖(稳定 800ms 再发帧) ----------
    patch(r"src\agent\agent_screen.cpp", [
        (
            """	const int sw = GetSystemMetrics(SM_CXSCREEN);
	const int sh = GetSystemMetrics(SM_CYSCREEN);
	if (sw <= 0 || sh <= 0 || !EnsureCaptureBuffer(sw, sh))
		return;""",
            """	/* headless/无显示器时驱动可能反复换分辨率(800x600 <-> 1080p)。尺寸刚变先不发帧,
	   稳定 800ms 后再切换, 控制端保持旧画面, 不会来回跳比例。 */
	static int s_lastW = 0, s_lastH = 0, s_stableW = 0, s_stableH = 0;
	static DWORD s_sizeTick = 0;
	int sw = GetSystemMetrics(SM_CXSCREEN);
	int sh = GetSystemMetrics(SM_CYSCREEN);
	if (sw <= 0 || sh <= 0)
	{
		if (s_stableW > 0) { sw = s_stableW; sh = s_stableH; }
		else return;
	}
	const DWORD nowMs = GetTickCount();
	if (sw != s_lastW || sh != s_lastH)
	{
		s_lastW = sw; s_lastH = sh; s_sizeTick = nowMs;
		if (s_stableW == 0) { s_stableW = sw; s_stableH = sh; }
	}
	if (s_stableW != sw || s_stableH != sh)
	{
		if (nowMs - s_sizeTick < 800)
		{
			ScreenFrameHead nh;
			memset(&nh, 0, sizeof(nh));
			nh.full_w = s_stableW; nh.full_h = s_stableH;   /* 报旧尺寸, 客户端不重建画面 */
			nh.format = Sess().screenCtrl.encode;
			nh.flags = RC_FR_NODATA;
			SendCmd(Sess().clientSock, CMD_SCREEN, (char*)&nh, (int)sizeof(nh));
			return;
		}
		s_stableW = sw; s_stableH = sh;
	}
	if (!EnsureCaptureBuffer(sw, sh))
		return;""",
        ),
    ])

    # ---------- 被控端上传失败标记(agent_fs.h) ----------
    patch(r"src\agent\agent_fs.h", [
        ("struct FsCtx { std::string root; std::map<unsigned int, FILE*> uploads; std::string lastFallback; };",
         "struct FsCtx { std::string root; std::map<unsigned int, FILE*> uploads;\n"
         "               std::map<unsigned int, int> uploadFail;   /* 写入失败过的上传 id */\n"
         "               std::string lastFallback; };"),
    ])

    # ---------- HandleFileEnd: 写入失败不能报“上传完成” ----------
    patch(r"src\agent\agent_fs.cpp", [
        (
            """	std::map<unsigned int, FILE*>::iterator it = Fs().uploads.find(c.file_id);
	if (it != Fs().uploads.end())
	{
		if (it->second != NULL)
		{
			fflush(it->second);
			fclose(it->second);
		}
		Fs().uploads.erase(it);
	}

	char msg[128];
	_snprintf_s(msg, _TRUNCATE, "上传完成 file_id=%u 共 %llu 字节", c.file_id, c.offset);
	SendText(Sess().clientSock, CMD_FILE_PROGRESS, msg);
	Log("upload finished id=%u bytes=%llu", c.file_id, c.offset);""",
            """	std::map<unsigned int, FILE*>::iterator it = Fs().uploads.find(c.file_id);
	if (it != Fs().uploads.end())
	{
		if (it->second != NULL)
		{
			fflush(it->second);
			fclose(it->second);
		}
		Fs().uploads.erase(it);
	}
	const bool failed = (Fs().uploadFail.erase(c.file_id) > 0);
	if (failed)
	{
		FileChunk err = { c.file_id, c.offset, 0, RC_FF_ERROR };
		SendCmd(Sess().clientSock, CMD_FILE_END, (char*)&err, sizeof(err));
		SendText(Sess().clientSock, CMD_FILE_PROGRESS, std::string("上传失败: 被控端磁盘写入错误(空间不足?)"));
		Log("upload FAILED id=%u bytes=%llu (write error)", c.file_id, c.offset);
		return;
	}

	char msg[128];
	_snprintf_s(msg, _TRUNCATE, "上传完成 file_id=%u 共 %llu 字节", c.file_id, c.offset);
	SendText(Sess().clientSock, CMD_FILE_PROGRESS, msg);
	Log("upload finished id=%u bytes=%llu", c.file_id, c.offset);""",
        ),
    ])

    # ---------- camera_capture.cpp: 线程句柄由停止方关闭, 线程自己不关 ----------
    patch(r"src\agent\camera_capture.cpp", [
        (
            """	if (Sess().clientSock != INVALID_SOCKET)
		SendCmdResult("ok:camera stopped");
	if (g_cam_thread != NULL)
	{
		CloseHandle(g_cam_thread);
		g_cam_thread = NULL;
	}
	return 0;""",
            """	if (Sess().clientSock != INVALID_SOCKET)
		SendCmdResult("ok:camera stopped");
	/* 线程不关自己的句柄: 句柄由停止方 WaitForSingleObject 后关闭,
	   否则可能关到 HandleCameraPacket 刚重建的新句柄 */
	return 0;""",
        ),
        (
            """	InterlockedExchange(&g_cam_want, 0);
	for (int i = 0; i < 40 && g_cam_want; ++i) Sleep(50);""",
            """	InterlockedExchange(&g_cam_want, 0);
	if (g_cam_thread != NULL)
	{
		WaitForSingleObject(g_cam_thread, 3000);
		CloseHandle(g_cam_thread);
		g_cam_thread = NULL;
	}""",
        ),
        (
            """	InterlockedExchange(&g_cam_want, 1);
	g_cam_thread = CreateThread(NULL, 0, CameraThread, arg, 0, NULL);""",
            """	InterlockedExchange(&g_cam_want, 1);
	if (g_cam_thread != NULL)   /* 旧线程已退出但句柄还没关 */
	{
		WaitForSingleObject(g_cam_thread, 3000);
		CloseHandle(g_cam_thread);
		g_cam_thread = NULL;
	}
	g_cam_thread = CreateThread(NULL, 0, CameraThread, arg, 0, NULL);""",
        ),
    ])

    # ---------- agent_session.cpp: 会话结束清理剪贴板接收状态 ----------
    patch(r"src\agent\agent_session.cpp", [
        (
            """	/* 会话结束: 把注入过的按键补抬起(控制端可能没来得及发抬起就断了) */
	ReleaseInjectedKeys();""",
            """	/* 会话结束: 把注入过的按键补抬起(控制端可能没来得及发抬起就断了) */
	ReleaseInjectedKeys();
	/* 会话结束: 清掉剪贴板接收状态, 免得残留到下一次连接 */
	ClipInReset();""",
        ),
    ])


if __name__ == "__main__":
    sys.exit(main())
