// 安卓被控端 APK 导出：优先使用程序目录的 APK，其次使用内嵌数据。
#include "client_shared.h"
#include "android_apk_data.h"
#include <commdlg.h>
#pragma comment(lib, "comdlg32.lib")

/* ---------------- 安卓被控端 APK 一键生成 ---------------- */
/* APK 数据内嵌在 android_apk_data.h(由 temp\android\build.py + embed_apk.py 生成)。
   若 exe 同目录放有 RCAndroidAgent.apk(更新的构建), 会优先用外部文件, 便于热替换。 */
static bool ExtWriteAndroidApk(const char* path, char* errOut, size_t errSz)
{
	const char* src = NULL;
	unsigned int len = 0;

	/* exe 同目录若放有 RCAndroidAgent.apk, 优先用它(便于热替换) */
	char side[MAX_PATH] = { 0 };
	{
		char self[MAX_PATH] = { 0 };
		GetModuleFileNameA(NULL, self, MAX_PATH);
		char* p = strrchr(self, '\\');
		if (p != NULL)
		{
			*(p + 1) = 0;
			strncpy_s(side, self, _TRUNCATE);
			strncat_s(side, "RCAndroidAgent.apk", _TRUNCATE);
		}
	}

	FILE* fp = NULL;
	if (fopen_s(&fp, path, "wb") != 0 || fp == NULL)
	{
		_snprintf_s(errOut, errSz, _TRUNCATE, "无法创建输出文件(路径只读或被占用?)");
		return false;
	}
	if (side[0] != 0)
	{
		FILE* fs = NULL;
		if (fopen_s(&fs, side, "rb") == 0 && fs != NULL)
		{
			char buf[65536];
			size_t n = 0;
			while ((n = fread(buf, 1, sizeof(buf), fs)) > 0)
			{
				if (fwrite(buf, 1, n, fp) != n)
				{
					fclose(fs); fclose(fp);
					_snprintf_s(errOut, errSz, _TRUNCATE, "写入失败(磁盘空间不足?)");
					return false;
				}
				len += (unsigned int)n;
			}
			fclose(fs);
			fclose(fp);
			if (len > 0)
				return true;
			fp = NULL;
			if (fopen_s(&fp, path, "wb") != 0 || fp == NULL)
			{
				_snprintf_s(errOut, errSz, _TRUNCATE, "无法创建输出文件");
				return false;
			}
		}
	}

	src = (const char*)kAndroidApk;
	unsigned int written = (unsigned int)fwrite(src, 1, kAndroidApkSize, fp);
	fclose(fp);
	if (written != kAndroidApkSize)
	{
		_snprintf_s(errOut, errSz, _TRUNCATE, "写入不完整: %u/%u 字节", written, kAndroidApkSize);
		return false;
	}
	return true;
}

void ExtGenerateAndroidApk(HWND hwnd)
{
	char file[MAX_PATH] = { 0 };
	strncpy_s(file, "RCAndroidAgent.apk", _TRUNCATE);

	OPENFILENAMEA ofn;
	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = (hwnd != NULL) ? hwnd : g_hwnd;
	ofn.lpstrFile = file;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = "安卓安装包 (*.apk)\0*.apk\0所有文件\0*.*\0";
	ofn.lpstrTitle = "生成安卓被控端 APK — 选择保存位置";
	ofn.lpstrDefExt = "apk";
	ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
	if (!GetSaveFileNameA(&ofn))
		return;

	char err[256] = { 0 };
	if (!ExtWriteAndroidApk(file, err, sizeof(err)))
	{
		ConPrint("  生成安卓被控端失败: %s", err);
		MessageBoxA(ofn.hwndOwner, err, "生成失败", MB_OK | MB_ICONERROR);
		return;
	}

	char msg[1024];
	_snprintf_s(msg, _TRUNCATE,
		"已生成安卓被控端 APK:\n%s\n\n"
		"手机端使用步骤:\n"
		"  1) 把 APK 装到安卓手机/平板(允许“未知来源安装”)\n"
		"  2) 手机与本机连同一网络; 打开 App, 服务器地址填 %s:%d\n"
		"  3) 点“授权屏幕采集并启动服务”, 在系统弹窗中允许录屏\n"
		"  4) 要远程触摸/按键: 打开系统设置里本 App 的无障碍服务\n"
		"  5) 回到本控制端点“连接”, 即可看到手机画面并操作\n",
		file, g_ip, g_port);
	ConPrint("  已生成安卓被控端 APK: %s", file);
	MessageBoxA(ofn.hwndOwner, msg, "生成成功", MB_OK | MB_ICONINFORMATION);
}
