// ============================================================
//  摄像头采集 (Phase 4)
//  Media Foundation Source Reader -> RGB32 -> GDI+ 编码 JPEG
//  -> CMD_CAMERA_FRAME 发给控制端
// ============================================================
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <climits>
#include "camera_formats.h"
#include <string>
#include <vector>
#include <cstdio>
#include "..\\common\\protocol.h"
#include "agent_session.h"

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "ole32.lib")

void Log(const char* fmt, ...);
bool SendCmd(SOCKET s, int cmd, const char* body, int len);
bool SendText(SOCKET s, int cmd, const std::string& text);

/* 回一行状态文本给控制端 */
void HandleCameraStop();
void HandleCameraPacket(Packet* p);

static void SendCmdResult(const char* s)
{
	SendText(Sess().clientSock, CMD_CAMERA_RES, std::string(s ? s : ""));
}

/* ---------------- 状态 ---------------- */
static volatile LONG g_cam_want = 0;      /* 1 = 采集中 */
static HANDLE        g_cam_thread = NULL;
static volatile LONG g_cam_seq = 0;
static volatile LONG g_cam_frames = 0;
static volatile LONG g_cam_bytes = 0;

/* 发送一帧 */
static bool SendCameraFrame(SOCKET socket, unsigned long long session, int index, int w, int h,
	const std::vector<char>& jpg, std::vector<char>& body)
{
	CameraFrameHead head;
	if (jpg.empty() || jpg.size() > RC_MAX_BODY - sizeof(head))
		return false;
	memset(&head, 0, sizeof(head));
	head.seq = InterlockedIncrement(&g_cam_seq);
	head.index = index;
	head.w = w;
	head.h = h;
	head.format = RC_CAM_FMT_JPEG;
	head.bytes = (int)jpg.size();

	body.resize(sizeof(head) + jpg.size());
	memcpy(body.data(), &head, sizeof(head));
	memcpy(body.data() + sizeof(head), jpg.data(), jpg.size());
	if (!SendSessionCmd(socket, CMD_CAMERA_FRAME, body.data(), (int)body.size(), session))
	{
		Log("camera: send frame failed, stop capture");
		return false;
	}
	InterlockedIncrement(&g_cam_frames);
	InterlockedExchangeAdd(&g_cam_bytes, (LONG)jpg.size());
	return true;
}

/* 枚举摄像头, 返回描述文本 */
static int EnumCameras(std::string& out)
{
	std::string txt;
	int count = 0;
	IMFAttributes* pAttr = NULL;
	HRESULT hr = MFCreateAttributes(&pAttr, 1);
	if (FAILED(hr)) { out = "err:MF 初始化失败"; return -1; }
	hr = pAttr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
	IMFActivate** ppDev = NULL;
	UINT32 n = 0;
	if (SUCCEEDED(hr)) hr = MFEnumDeviceSources(pAttr, &ppDev, &n);
	if (FAILED(hr))
	{
		pAttr->Release();
		out = "err:摄像头枚举失败";
		return -1;
	}
	char line[260];
	_snprintf_s(line, _TRUNCATE, "%u 个摄像头:\r\n", (unsigned)n);
	txt = line;
	for (UINT32 i = 0; i < n; ++i)
	{
		WCHAR* name = NULL;
		UINT32 len = 0;
		if (SUCCEEDED(ppDev[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &len)) && name != NULL)
		{
			char utf8[520] = { 0 };
			WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, sizeof(utf8) - 1, NULL, NULL);
			_snprintf_s(line, _TRUNCATE, "  [%u] %s\r\n", i, utf8);
			txt += line;
			CoTaskMemFree(name);
			count++;
		}
		ppDev[i]->Release();
	}
	CoTaskMemFree(ppDev);
	pAttr->Release();
	out = txt;
	return count;
}

/* ---------------- 采集线程 ---------------- */
struct CameraJob
{
	CameraReq request;
	SOCKET socket;
	unsigned long long session;
};

namespace
{
constexpr DWORD VideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
constexpr long long MediaTicksPerSecond = 10000000;

enum class CameraPixels { Rgb32, Mjpg, Nv12, Yuy2 };

struct FrameRate
{
	UINT32 numerator = 0;
	UINT32 denominator = 0;

	double Value() const
	{
		return denominator ? static_cast<double>(numerator) / denominator : 0.0;
	}
};

struct CameraFormat
{
	CameraPixels pixels = CameraPixels::Rgb32;
	UINT32 width = 0, height = 0;
	LONG stride = 0;
	FrameRate rate;
};

constexpr const GUID* CameraSubtypes[] = {
	&MFVideoFormat_RGB32, &MFVideoFormat_MJPG, &MFVideoFormat_NV12, &MFVideoFormat_YUY2
};
constexpr const char* CameraSubtypeNames[] = { "RGB32", "MJPG", "NV12", "YUY2" };

class CameraPacer
{
public:
	explicit CameraPacer(int fps) : interval_((MediaTicksPerSecond + fps / 2) / fps) {}

	bool Accept(long long timestamp, long long arrival)
	{
		const bool useSampleTime = timestamp >= 0 && (!seen_ || timestamp > lastTimestamp_);
		const long long clock = useSampleTime ? timestamp : arrival;
		if (!seen_ || useSampleTime != sampleClock_)
			next_ = clock;
		seen_ = true;
		sampleClock_ = useSampleTime;
		lastTimestamp_ = timestamp;

		// ReadSample already waits for the device. Drain surplus samples without a sleep or a
		// burst of old frames when the Source Reader has queued data behind a slow send.
		if (issued_ && arrival - lastArrival_ < interval_ / 2)
			return false;
		if (clock < next_ - interval_ / 8)
			return false;

		const long long late = (std::max)(0LL, clock - next_);
		next_ += interval_ * (late / interval_ + 1);
		lastArrival_ = arrival;
		issued_ = true;
		return true;
	}

private:
	long long interval_;
	long long lastTimestamp_ = 0;
	long long lastArrival_ = 0;
	long long next_ = 0;
	bool seen_ = false;
	bool sampleClock_ = false;
	bool issued_ = false;
};

long long CameraClock()
{
	using Ticks = std::chrono::duration<long long, std::ratio<1, MediaTicksPerSecond>>;
	return std::chrono::duration_cast<Ticks>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool CameraActive(unsigned long long session)
{
	return InterlockedCompareExchange(&g_cam_want, 1, 1) != 0 &&
		Sess().sessionId.load() == session;
}

class CameraSendCadence
{
public:
	explicit CameraSendCadence(int fps) :
		period_((MediaTicksPerSecond + fps / 2) / fps),
		cushion_((std::min)(200000LL, period_ / 3))
	{
		timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
			TIMER_MODIFY_STATE | SYNCHRONIZE);
		if (!timer_)
			timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
	}
	~CameraSendCadence() { if (timer_) CloseHandle(timer_); }
	CameraSendCadence(const CameraSendCadence&) = delete;
	CameraSendCadence& operator=(const CameraSendCadence&) = delete;

	void Reset()
	{
		next_ = 0;
		lastSent_ = 0;
	}

	bool Schedule(long long ready, long long& deadline)
	{
		if (!next_ || ready > next_ + cushion_)
			next_ = ready + cushion_;
		deadline = lastSent_ ? (std::max)(next_, lastSent_ + period_ * 3 / 4) : next_;
		// A heavily queued sample should be replaced by a newer one instead of waiting here.
		return deadline - ready <= 400000; // 40 ms
	}

	bool WaitUntil(long long deadline, unsigned long long session) const
	{
		const long long remaining = deadline - CameraClock();
		if (remaining > 0 && timer_)
		{
			const LARGE_INTEGER due{ .QuadPart = -remaining };
			if (SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE))
			{
				while (CameraActive(session))
				{
					const DWORD result = WaitForSingleObject(timer_, 10);
					if (result == WAIT_OBJECT_0 || CameraClock() >= deadline)
						return CameraActive(session);
					if (result != WAIT_TIMEOUT)
						break;
				}
			}
		}
		while (CameraActive(session) && CameraClock() < deadline)
			Sleep(1);
		return CameraActive(session);
	}

	void Sent(long long deadline, long long sentAt)
	{
		lastSent_ = sentAt;
		// Continue the absolute cadence unless the scheduler itself missed the cushion.
		next_ = (sentAt > deadline + cushion_ ? sentAt : deadline) + period_;
	}

private:
	HANDLE timer_ = nullptr;
	long long period_;
	long long cushion_;
	long long next_ = 0;
	long long lastSent_ = 0;
};

FrameRate AdvertisedRate(IMFSourceReader* reader, UINT32 width, UINT32 height, int requested)
{
	if (!width || !height)
	{
		Microsoft::WRL::ComPtr<IMFMediaType> initial;
		if (FAILED(reader->GetCurrentMediaType(VideoStream, &initial)) ||
			FAILED(MFGetAttributeSize(initial.Get(), MF_MT_FRAME_SIZE, &width, &height)))
			return {};
	}

	FrameRate best;
	const double minimum = requested * 0.998; // Include standard fractional rates such as 29.97 for 30.
	for (DWORD index = 0; ; ++index)
	{
		Microsoft::WRL::ComPtr<IMFMediaType> mode;
		if (FAILED(reader->GetNativeMediaType(VideoStream, index, &mode)))
			break;
		UINT32 w = 0, h = 0;
		FrameRate rate;
		if (FAILED(MFGetAttributeSize(mode.Get(), MF_MT_FRAME_SIZE, &w, &h)) ||
			w != width || h != height ||
			FAILED(MFGetAttributeRatio(mode.Get(), MF_MT_FRAME_RATE, &rate.numerator, &rate.denominator)))
			continue;
		const double value = rate.Value();
		const double previous = best.Value();
		if (value > 0.0 && (previous == 0.0 ||
			(value >= minimum && (previous < minimum || value < previous)) ||
			(value < minimum && previous < minimum && value > previous)))
			best = rate;
	}
	return best;
}

bool SelectCameraFormat(IMFSourceReader* reader, const CameraReq& request, int fps)
{
	const bool specifiedSize = request.width > 0 && request.height > 0;
	const auto rate = AdvertisedRate(reader, specifiedSize ? static_cast<UINT32>(request.width) : 0,
		specifiedSize ? static_cast<UINT32>(request.height) : 0, fps);
	for (size_t index = 0; index < _countof(CameraSubtypes); ++index)
	{
		Microsoft::WRL::ComPtr<IMFMediaType> type;
		if (FAILED(MFCreateMediaType(&type)) ||
			FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
			FAILED(type->SetGUID(MF_MT_SUBTYPE, *CameraSubtypes[index])) ||
			FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive)))
			continue;
		if (specifiedSize && FAILED(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, request.width, request.height)))
			continue;

		// Try an enumerated device rate at this size, then let the reader choose if this
		// combination of converter and device will only accept the original request.
		if (rate.denominator && SUCCEEDED(MFSetAttributeRatio(type.Get(),
			MF_MT_FRAME_RATE, rate.numerator, rate.denominator)))
		{
			const HRESULT explicitRate = reader->SetCurrentMediaType(VideoStream, nullptr, type.Get());
			if (SUCCEEDED(explicitRate))
				return true;
			Log("camera: %s rate %u/%u not accepted (0x%08x), retry native timing",
				CameraSubtypeNames[index], rate.numerator, rate.denominator, static_cast<unsigned>(explicitRate));
			if (FAILED(type->DeleteItem(MF_MT_FRAME_RATE)))
				continue;
		}
		const HRESULT nativeTiming = reader->SetCurrentMediaType(VideoStream, nullptr, type.Get());
		if (SUCCEEDED(nativeTiming))
			return true;
		Log("camera: %s not accepted (0x%08x)", CameraSubtypeNames[index], static_cast<unsigned>(nativeTiming));
	}
	return false;
}

bool ReadCameraFormat(IMFSourceReader* reader, CameraFormat& format)
{
	Microsoft::WRL::ComPtr<IMFMediaType> current;
	CameraFormat value;
	GUID subtype{};
	if (FAILED(reader->GetCurrentMediaType(VideoStream, &current)) ||
		FAILED(current->GetGUID(MF_MT_SUBTYPE, &subtype)) ||
		FAILED(MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &value.width, &value.height)) ||
		!value.width || !value.height || value.width > INT_MAX / 4 || value.height > INT_MAX ||
		static_cast<unsigned long long>(value.width) * value.height > 64ULL * 1024 * 1024)
		return false;

	size_t index = 0;
	while (index < _countof(CameraSubtypes) && !IsEqualGUID(subtype, *CameraSubtypes[index]))
		++index;
	if (index == _countof(CameraSubtypes))
		return false;
	value.pixels = static_cast<CameraPixels>(index);
	UINT32 stride = 0;
	if (SUCCEEDED(current->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) && stride)
		value.stride = static_cast<LONG>(stride);
	else if (value.pixels == CameraPixels::Rgb32)
		value.stride = static_cast<LONG>(value.width * 4);
	else if (value.pixels == CameraPixels::Yuy2)
		value.stride = static_cast<LONG>(value.width * 2);
	else if (value.pixels == CameraPixels::Nv12)
		value.stride = static_cast<LONG>((value.width + 1) & ~1u);
	MFGetAttributeRatio(current.Get(), MF_MT_FRAME_RATE, &value.rate.numerator, &value.rate.denominator);
	format = value;
	return true;
}

bool EncodeCameraSample(IMFSample* sample, const CameraFormat& format, int quality,
	std::vector<unsigned char>& converted, std::vector<char>& jpeg)
{
	Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
	if (FAILED(sample->ConvertToContiguousBuffer(&buffer)))
		return false;
	BYTE* data = nullptr;
	DWORD maxSize = 0, size = 0;
	if (FAILED(buffer->Lock(&data, &maxSize, &size)))
		return false;
	struct UnlockBuffer
	{
		IMFMediaBuffer* buffer;
		~UnlockBuffer() { buffer->Unlock(); }
	} unlock{ buffer.Get() };
	if (!data || !size || size > maxSize)
		return false;

	const int width = static_cast<int>(format.width);
	const int height = static_cast<int>(format.height);
	switch (format.pixels)
	{
	case CameraPixels::Mjpg:
		if (size < 4 || data[0] != 0xFF || data[1] != 0xD8)
			return false;
		// Camera drivers may pad a native JPEG after its end marker.
		while (size >= 4 && (data[size - 2] != 0xFF || data[size - 1] != 0xD9))
			--size;
		if (size < 4 || size > RC_MAX_BODY - sizeof(CameraFrameHead))
			return false;
		jpeg.resize(size);
		memcpy(jpeg.data(), data, size);
		return true;
	case CameraPixels::Nv12:
		if (!Nv12ToBgra(data, size, width, height, format.stride, converted))
			return false;
		break;
	case CameraPixels::Yuy2:
		if (!Yuy2ToBgra(data, size, width, height, format.stride, converted))
			return false;
		break;
	default:
		return EncodeCameraJpeg(data, size, width, height, format.stride, quality, jpeg);
	}
	if (converted.size() > MAXDWORD)
		return false;
	return EncodeCameraJpeg(converted.data(), static_cast<DWORD>(converted.size()),
		width, height, width * 4, quality, jpeg);
}
}

static DWORD WINAPI CameraThread(LPVOID param)
{
	const auto job = *static_cast<CameraJob*>(param);
	free(param);
	const CameraReq& req = job.request;
	const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	const auto result = [&](const char* text) {
		SendSessionCmd(job.socket, CMD_CAMERA_RES, text, static_cast<int>(strlen(text)), job.session);
	};

	int fps = (req.fps >= 1 && req.fps <= 60) ? req.fps : 10;
	int quality = (req.quality >= 10 && req.quality <= 100) ? req.quality : 75;
	int index = (req.index >= 0) ? req.index : 0;

	IMFAttributes* pAttr = NULL;
	IMFActivate** ppDev = NULL;
	UINT32 devCount = 0;
	IMFMediaSource* pSource = NULL;
	IMFSourceReader* pReader = NULL;
	do
	{
		HRESULT hr = MFCreateAttributes(&pAttr, 1);
		if (FAILED(hr)) { Log("camera: MFCreateAttributes 0x%08x", (unsigned)hr); break; }
		hr = pAttr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
		if (FAILED(hr)) break;
		hr = MFEnumDeviceSources(pAttr, &ppDev, &devCount);
		if (FAILED(hr)) { Log("camera: MFEnumDeviceSources 0x%08x", (unsigned)hr); break; }
		if (devCount == 0) { Log("camera: no video device"); result("err:被控端没有摄像头设备"); break; }
		if (index >= (int)devCount) index = 0;

		hr = ppDev[index]->ActivateObject(__uuidof(IMFMediaSource), (void**)&pSource);
		if (FAILED(hr)) { Log("camera: ActivateObject 0x%08x", (unsigned)hr); result("err:打开摄像头失败, 可能被其它程序占用"); break; }
		{
			IMFAttributes* pRAttr = NULL;
			if (SUCCEEDED(MFCreateAttributes(&pRAttr, 1)) && pRAttr != NULL)
				pRAttr->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
			hr = MFCreateSourceReaderFromMediaSource(pSource, pRAttr, &pReader);
			if (pRAttr != NULL) pRAttr->Release();
		}
		if (FAILED(hr)) { Log("camera: create reader 0x%08x", (unsigned)hr); break; }

		CameraFormat format;
		if (!SelectCameraFormat(pReader, req, fps) || !ReadCameraFormat(pReader, format))
		{
			result("err:摄像头格式协商失败");
			break;
		}
		Log("camera: cam[%d] %ux%u %s stride=%ld device_fps=%.3f requested_fps=%d q=%d",
			index, format.width, format.height, CameraSubtypeNames[static_cast<size_t>(format.pixels)],
			format.stride, format.rate.Value(), fps, quality);

		char status[240];
		_snprintf_s(status, _TRUNCATE, "ok:camera starting %ux%u fps=%d q=%d",
			format.width, format.height, fps, quality);
		result(status);

		CameraPacer pacer(fps);
		CameraSendCadence cadence(fps);
		std::vector<unsigned char> converted;
		std::vector<char> jpeg, packet;
		const auto started = CameraClock();
		unsigned long long samples = 0, skipped = 0, rejected = 0;
		while (CameraActive(job.session))
		{
			DWORD flags = 0;
			LONGLONG timestamp = -1;
			Microsoft::WRL::ComPtr<IMFSample> sample;
			const HRESULT hr = pReader->ReadSample(VideoStream, 0, nullptr, &flags, &timestamp, &sample);
			if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)))
			{
				Log("camera: ReadSample ended (hr=0x%08x, flags=0x%08lx)", static_cast<unsigned>(hr), flags);
				break;
			}
			if (!CameraActive(job.session))
				break;
			if (flags & (MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED | MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED))
			{
				if (!ReadCameraFormat(pReader, format))
				{
					result("err:摄像头切换到不支持的格式");
					break;
				}
				pacer = CameraPacer(fps);
				cadence.Reset();
				Log("camera: media type changed to %ux%u %s fps=%.3f", format.width, format.height,
					CameraSubtypeNames[static_cast<size_t>(format.pixels)], format.rate.Value());
			}
			if (!sample)
				continue;
			++samples;
			if (!pacer.Accept(timestamp, CameraClock()))
			{
				++skipped;
				continue;
			}
			const bool encoded = EncodeCameraSample(sample.Get(), format, quality, converted, jpeg);
			sample.Reset(); // Release the camera's sample before entering the shared network writer.
			if (!encoded)
			{
				++rejected;
				continue;
			}
			long long deadline = 0;
			if (!cadence.Schedule(CameraClock(), deadline))
			{
				++skipped;
				continue;
			}
			if (!cadence.WaitUntil(deadline, job.session))
				break;
			const long long sentAt = CameraClock();
			if (!SendCameraFrame(job.socket, job.session, index, format.width, format.height, jpeg, packet))
				break;
			cadence.Sent(deadline, sentAt);
		}
		Log("camera: samples=%llu skipped=%llu invalid=%llu sent=%ld elapsed_ms=%lld",
			samples, skipped, rejected, InterlockedCompareExchange(&g_cam_frames, 0, 0),
			(CameraClock() - started) / 10000);
	} while (0);

	InterlockedExchange(&g_cam_want, 0);
	if (pReader != NULL) pReader->Release();
	if (pSource != NULL)
	{
		pSource->Shutdown();
		pSource->Release();
	}
	if (ppDev != NULL)
	{
		for (UINT32 i = 0; i < devCount; ++i)
			if (ppDev[i] != NULL) ppDev[i]->Release();
		CoTaskMemFree(ppDev);
	}
	if (pAttr != NULL) pAttr->Release();
	if (SUCCEEDED(comResult)) CoUninitialize();
	Log("camera: capture thread exited");
	result("ok:camera stopped");
	/* 线程不关自己的句柄: 句柄由停止方 WaitForSingleObject 后关闭,
	   否则可能关到 HandleCameraPacket 刚重建的新句柄 */
	return 0;
}

static bool StopCameraThread()
{
	InterlockedExchange(&g_cam_want, 0);
	if (!g_cam_thread)
		return true;
	if (WaitForSingleObject(g_cam_thread, 3000) != WAIT_OBJECT_0)
		return false;
	CloseHandle(g_cam_thread);
	g_cam_thread = NULL;
	return true;
}

/* ---------------- 对外接口 ---------------- */
void HandleCameraPacket(Packet* p)
{
	if (p == NULL) return;
	CameraReq req;
	memset(&req, 0, sizeof(req));
	int n = (p->header.body_len < (int)sizeof(req)) ? p->header.body_len : (int)sizeof(req);
	if (n > 0) memcpy(&req, p->body, (size_t)n);

	if (req.op == RC_CAM_QUERY)
	{
		std::string list;
		EnumCameras(list);
		SendCmdResult(list.c_str());
		return;
	}
	if (req.op == RC_CAM_STOP)
	{
		HandleCameraStop();
		return;
	}
	if (req.op != RC_CAM_START) return;

	if (!StopCameraThread())
	{
		SendCmdResult("err:上一次摄像头采集仍在停止，请稍后重试");
		return;
	}
	static bool mfStarted = false;
	if (!mfStarted)
	{
		HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
		if (FAILED(hr)) { Log("camera: MFStartup 0x%08x", (unsigned)hr); SendCmdResult("err:Media Foundation 初始化失败"); return; }
		mfStarted = true;
	}
	auto* arg = static_cast<CameraJob*>(malloc(sizeof(CameraJob)));
	if (arg == NULL) { SendCmdResult("err:内存不足"); return; }
	*arg = {req, Sess().clientSock, Sess().sessionId.load()};
	InterlockedExchange(&g_cam_seq, 0);
	InterlockedExchange(&g_cam_frames, 0);
	InterlockedExchange(&g_cam_bytes, 0);
	InterlockedExchange(&g_cam_want, 1);
	g_cam_thread = CreateThread(NULL, 0, CameraThread, arg, 0, NULL);
	if (g_cam_thread == NULL)
	{
		free(arg);
		InterlockedExchange(&g_cam_want, 0);
		Log("camera: CreateThread failed %d", GetLastError());
		SendCmdResult("err:采集线程创建失败");
	}
}

void HandleCameraStop()
{
	const bool stopped = StopCameraThread();
	char b[220];
	_snprintf_s(b, _TRUNCATE, "%s (frames=%d bytes=%d)", stopped ? "ok:camera stopped" : "warn:camera stopping",
		(int)InterlockedCompareExchange(&g_cam_frames, 0, 0),
		(int)InterlockedCompareExchange(&g_cam_bytes, 0, 0));
	SendCmdResult(b);
}
