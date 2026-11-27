#include <winsock2.h>
#include "camera_formats.h"
#include "agent_session.h"
#include <objidl.h>
#include <gdiplus.h>
#include <climits>
#include <cstring>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")

static ULONG_PTR     g_cam_gdip = 0;

static bool EnsureCameraGdip()
{
	if (g_cam_gdip != 0) return true;
	Gdiplus::GdiplusStartupInput gsi;
	if (Gdiplus::GdiplusStartup(&g_cam_gdip, &gsi, NULL) != Gdiplus::Ok)
	{
		g_cam_gdip = 0;
		return false;
	}
	return true;
}

static int GetJpegClsid(CLSID* pClsid)
{
	UINT num = 0, size = 0;
	if (Gdiplus::GetImageEncodersSize(&num, &size) != Gdiplus::Ok || size == 0)
		return -1;
	Gdiplus::ImageCodecInfo* info = (Gdiplus::ImageCodecInfo*)malloc(size);
	if (info == NULL) return -1;
	int found = -1;
	if (Gdiplus::GetImageEncoders(num, size, info) == Gdiplus::Ok)
	{
		for (UINT i = 0; i < num; ++i)
			if (wcscmp(info[i].MimeType, L"image/jpeg") == 0) { *pClsid = info[i].Clsid; found = (int)i; break; }
	}
	free(info);
	return found;
}

/* 把 RGB32/BGRA 数据编码成 JPEG 到 out */
bool EncodeCameraJpeg(const unsigned char* bits, DWORD length, int w, int h, int strideIn,
	int quality, std::vector<char>& out)
{
	out.clear();
	const long long strideBytes = strideIn < 0 ? -static_cast<long long>(strideIn) : strideIn;
	if (bits == NULL || w <= 0 || h <= 0 || strideBytes < 4LL * w ||
		strideBytes > INT_MAX || strideBytes * h > length)
		return false;
	if (!EnsureCameraGdip()) return false;

	/* GDI+ 不支持负 stride(自下而上): 需要手工翻转 */
	std::vector<unsigned char> flip;
	const unsigned char* scan = bits;
	int stride = strideIn;
	if (stride < 0)
	{
		int absStride = -stride;
		flip.resize((size_t)absStride * h);
		for (int y = 0; y < h; ++y)
			memcpy(&flip[(size_t)y * absStride], bits + (size_t)(h - 1 - y) * absStride, (size_t)absStride);
		scan = flip.data();
		stride = absStride;
	}

	Gdiplus::Bitmap bmp(w, h, stride, PixelFormat32bppRGB, const_cast<BYTE*>(scan));
	if (bmp.GetLastStatus() != Gdiplus::Ok)
	{
		Log("camera: Bitmap create failed %dx%d stride=%d", w, h, stride);
		return false;
	}
	CLSID clsid;
	if (GetJpegClsid(&clsid) < 0)
	{
		Log("camera: no jpeg encoder");
		return false;
	}
	IStream* pStream = NULL;
	if (FAILED(CreateStreamOnHGlobal(NULL, TRUE, &pStream)))
		return false;
	Gdiplus::EncoderParameters ep;
	ep.Count = 1;
	ep.Parameter[0].Guid = Gdiplus::EncoderQuality;
	ep.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
	ep.Parameter[0].NumberOfValues = 1;
	ULONG q = (ULONG)((quality < 10 || quality > 100) ? 75 : quality);
	ep.Parameter[0].Value = &q;

	Gdiplus::Status st = bmp.Save(pStream, &clsid, &ep);
	if (st == Gdiplus::Ok)
	{
		LARGE_INTEGER zero;
		zero.QuadPart = 0;
		STATSTG stg;
		memset(&stg, 0, sizeof(stg));
		if (SUCCEEDED(pStream->Seek(zero, STREAM_SEEK_SET, NULL)) &&
			SUCCEEDED(pStream->Stat(&stg, STATFLAG_NONAME)) && stg.cbSize.QuadPart > 0 &&
			stg.cbSize.QuadPart <= RC_MAX_BODY - sizeof(CameraFrameHead))
		{
			out.resize((size_t)stg.cbSize.QuadPart);
			ULONG read = 0;
			HRESULT hr = pStream->Read(out.data(), (ULONG)out.size(), &read);
			if (FAILED(hr) || read != out.size()) { out.clear(); st = Gdiplus::GenericError; }
		}
		else st = Gdiplus::GenericError;
	}
	pStream->Release();
	return (st == Gdiplus::Ok && !out.empty());
}

/* ---------------- 像素格式转换 (RGB32 之外的兜底) ---------------- */
static inline unsigned char C8(int v) { return (unsigned char)(v < 0 ? 0 : (v > 255 ? 255 : v)); }

bool Nv12ToBgra(const unsigned char* src, DWORD srcLen, int w, int h, int yStride, std::vector<unsigned char>& out)
{
	if (!src || w <= 0 || h <= 0 || w == INT_MAX) return false;
	const int uvWidth = w + (w & 1);
	if (yStride <= 0) yStride = uvWidth;
	if (yStride < uvWidth) return false;
	{
		const auto need = static_cast<unsigned long long>(yStride) * (h + (static_cast<unsigned long long>(h) + 1) / 2);
		if (srcLen < need)
		{
			Log("camera: NV12 too short (%u < %u)", (unsigned)srcLen, (unsigned)need);
			return false;
		}
	}
	out.resize((size_t)w * h * 4);
	const unsigned char* pY = src;
	const unsigned char* pUV = src + (size_t)yStride * h;
	for (int y = 0; y < h; ++y)
	{
		const unsigned char* yrow = pY + (size_t)y * yStride;
		const unsigned char* uvrow = pUV + (size_t)(y / 2) * yStride;
		unsigned char* orow = out.data() + (size_t)y * w * 4;
		for (int x = 0; x < w; ++x)
		{
			int Yv = yrow[x];
			int u = uvrow[(x / 2) * 2];
			int v = uvrow[(x / 2) * 2 + 1];
			int cc = Yv - 16; if (cc < 0) cc = 0;
			int d = u - 128, e = v - 128;
			unsigned char* p = orow + (size_t)x * 4;
			p[0] = C8((298 * cc + 516 * d + 128) >> 8);
			p[1] = C8((298 * cc - 100 * d - 208 * e + 128) >> 8);
			p[2] = C8((298 * cc + 409 * e + 128) >> 8);
			p[3] = 255;
		}
	}
	return true;
}

bool Yuy2ToBgra(const unsigned char* src, DWORD srcLen, int w, int h, int strideIn, std::vector<unsigned char>& out)
{
	if (!src || w <= 0 || w > INT_MAX / 2 || (w & 1) || h <= 0) return false;
	if (strideIn <= 0) strideIn = w * 2;
	if (strideIn < w * 2 || srcLen < static_cast<unsigned long long>(strideIn) * h)
	{
		Log("camera: YUY2 too short (%u < %u)", (unsigned)srcLen, (unsigned)((size_t)strideIn * h));
		return false;
	}
	out.resize((size_t)w * h * 4);
	for (int y = 0; y < h; ++y)
	{
		const unsigned char* srow = src + (size_t)y * strideIn;
		unsigned char* orow = out.data() + (size_t)y * w * 4;
		for (int x = 0; x + 1 < w; x += 2)
		{
			int Y0 = srow[x * 2], U = srow[x * 2 + 1], Y1 = srow[x * 2 + 2], V = srow[x * 2 + 3];
			int d = U - 128, e = V - 128;
			for (int k = 0; k < 2; ++k)
			{
				int cc = (k == 0 ? Y0 : Y1) - 16; if (cc < 0) cc = 0;
				unsigned char* p = orow + (size_t)(x + k) * 4;
				p[0] = C8((298 * cc + 516 * d + 128) >> 8);
				p[1] = C8((298 * cc - 100 * d - 208 * e + 128) >> 8);
				p[2] = C8((298 * cc + 409 * e + 128) >> 8);
				p[3] = 255;
			}
		}
	}
	return true;
}
