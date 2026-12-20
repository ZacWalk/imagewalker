// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Windows Media Foundation compatibility backend and lazy System32 DLL loader, called through COM's
// C interfaces when the bundled FFmpeg decoders cannot open or decode a file (MediaFoundation.cpp, MediaRuntime.cpp).

#include "av_format.h"
#include "av_host.h"

#if defined(_WIN32)

#ifndef WINVER
#define WINVER 0x0601
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x06010000
#endif
#ifndef STRICT
#define STRICT 1
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN 1
#endif
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#define CINTERFACE

#include "app_diagnostics.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/thread.h"

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <propidl.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

static inline HRESULT mf_get_attribute_size(IMFMediaType* attrs, REFGUID key, UINT32* w, UINT32* h)
{
	UINT64 packed = 0;
	const HRESULT hr = attrs->lpVtbl->GetUINT64(attrs, key, &packed);
	if (SUCCEEDED(hr))
	{
		*w = (UINT32)(packed >> 32);
		*h = (UINT32)(packed & 0xffffffffu);
	}
	return hr;
}

static inline HRESULT mf_get_attribute_ratio(IMFMediaType* attrs, REFGUID key, UINT32* num, UINT32* den)
{
	return mf_get_attribute_size(attrs, key, num, den);
}

static inline HRESULT mf_set_attribute_size(IMFMediaType* attrs, REFGUID key, UINT32 w, UINT32 h)
{
	return attrs->lpVtbl->SetUINT64(attrs, key, ((UINT64)w << 32) | (UINT64)h);
}

static inline HRESULT mf_set_attribute_ratio(IMFMediaType* attrs, REFGUID key, UINT32 num, UINT32 den)
{
	return mf_set_attribute_size(attrs, key, num, den);
}

static inline UINT32 mf_get_attribute_uint32(IMFMediaType* attrs, REFGUID key, UINT32 fallback)
{
	UINT32 v = 0;
	return SUCCEEDED(attrs->lpVtbl->GetUINT32(attrs, key, &v)) ? v : fallback;
}

/* ---- Lazy System32 Media Foundation API loader (port of MediaRuntime.h/.cpp) -------------------------------- */

typedef HRESULT(STDAPICALLTYPE* iw3_mf_startup_fn)(ULONG version, DWORD flags);
typedef HRESULT(STDAPICALLTYPE* iw3_mf_shutdown_fn)(void);
typedef HRESULT(STDAPICALLTYPE* iw3_mf_create_attributes_fn)(IMFAttributes** out, UINT32 initial_size);
typedef HRESULT(STDAPICALLTYPE* iw3_mf_create_file_fn)(MF_FILE_ACCESSMODE access, MF_FILE_OPENMODE open_mode,
                                                       MF_FILE_FLAGS flags, LPCWSTR url, IMFByteStream** out);
typedef HRESULT(STDAPICALLTYPE* iw3_mf_create_media_type_fn)(IMFMediaType** out);
typedef HRESULT(STDAPICALLTYPE* iw3_mf_get_stride_fn)(DWORD fourcc, DWORD width, LONG* stride);
typedef HRESULT(STDAPICALLTYPE* iw3_mf_create_source_reader_fn)(IMFByteStream* stream, IMFAttributes* attrs,
                                                                IMFSourceReader** out);

typedef struct iw3_mf_api
{
	HMODULE platform_mod;
	HMODULE reader_mod;
	iw3_mf_startup_fn startup;
	iw3_mf_shutdown_fn shutdown;
	iw3_mf_create_attributes_fn create_attributes;
	iw3_mf_create_file_fn create_file;
	iw3_mf_create_media_type_fn create_media_type;
	iw3_mf_get_stride_fn get_stride;
	iw3_mf_create_source_reader_fn create_source_reader;
	bool ready;
} iw3_mf_api;

static sys_mutex g_mf_mutex;
static iw3_mf_api g_mf_api;
static bool g_mf_tried = false;

enum
{
	IW3_MF_UNAVAIL_SLOTS = 32
};

typedef struct iw3_mf_unavail_slot
{
	uint64_t tid;
	bool active;
} iw3_mf_unavail_slot;

static sys_mutex g_unavail_mutex;
static iw3_mf_unavail_slot g_unavail_slots[IW3_MF_UNAVAIL_SLOTS];

static bool is_unavailable_for_thread(void)
{
	const uint64_t tid = sys_thread_id();
	bool res = false;
	sys_mutex_lock_shared(&g_unavail_mutex);
	for (size_t i = 0; i < IW3_MF_UNAVAIL_SLOTS; ++i)
	{
		if (g_unavail_slots[i].tid == tid && g_unavail_slots[i].active)
		{
			res = true;
			break;
		}
	}
	sys_mutex_unlock_shared(&g_unavail_mutex);
	return res;
}

bool iw3_media_native_scoped_unavailable_begin(void)
{
	const uint64_t tid = sys_thread_id();
	bool prev = false;
	sys_mutex_lock_exclusive(&g_unavail_mutex);
	size_t empty = SIZE_MAX;
	for (size_t i = 0; i < IW3_MF_UNAVAIL_SLOTS; ++i)
	{
		if (g_unavail_slots[i].tid == tid)
		{
			prev = g_unavail_slots[i].active;
			g_unavail_slots[i].active = true;
			sys_mutex_unlock_exclusive(&g_unavail_mutex);
			return prev;
		}
		if (g_unavail_slots[i].tid == 0 && empty == SIZE_MAX)
		{
			empty = i;
		}
	}
	if (empty != SIZE_MAX)
	{
		g_unavail_slots[empty].tid = tid;
		g_unavail_slots[empty].active = true;
	}
	sys_mutex_unlock_exclusive(&g_unavail_mutex);
	return false;
}

void iw3_media_native_scoped_unavailable_end(bool previous)
{
	const uint64_t tid = sys_thread_id();
	sys_mutex_lock_exclusive(&g_unavail_mutex);
	for (size_t i = 0; i < IW3_MF_UNAVAIL_SLOTS; ++i)
	{
		if (g_unavail_slots[i].tid == tid)
		{
			g_unavail_slots[i].active = previous;
			if (!previous)
			{
				g_unavail_slots[i].tid = 0;
			}
			break;
		}
	}
	sys_mutex_unlock_exclusive(&g_unavail_mutex);
}

static HMODULE load_system_module(const wchar_t* directory, const wchar_t* name)
{
	wchar_t path[MAX_PATH + 64];
	_snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\%s", directory, name);
	const HMODULE mod = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (mod == NULL)
	{
		const DWORD err = GetLastError();
		char msg[256];
		snprintf(msg, sizeof(msg), "Optional media component is unavailable (Win32 %" PRIu32 ").\n", (uint32_t)err);
		iw3_diagnostics_write(iw3_cs(msg));
	}
	return mod;
}

static FARPROC resolve_proc(HMODULE mod, const char* name)
{
	const FARPROC addr = GetProcAddress(mod, name);
	if (addr == NULL)
	{
		char msg[256];
		snprintf(msg, sizeof(msg), "Optional media entry point is unavailable: %s\n", name);
		iw3_diagnostics_write(iw3_cs(msg));
	}
	return addr;
}

static const iw3_mf_api* mf_acquire(void)
{
	if (is_unavailable_for_thread())
	{
		return NULL;
	}

	sys_mutex_lock_exclusive(&g_mf_mutex);
	if (!g_mf_tried)
	{
		g_mf_tried = true;
		wchar_t directory[MAX_PATH];
		const UINT length = GetSystemDirectoryW(directory, _countof(directory));
		if (length > 0 && length < _countof(directory))
		{
			g_mf_api.platform_mod = load_system_module(directory, L"mfplat.dll");
			if (g_mf_api.platform_mod != NULL)
			{
				g_mf_api.reader_mod = load_system_module(directory, L"mfreadwrite.dll");
			}
			if (g_mf_api.platform_mod != NULL && g_mf_api.reader_mod != NULL)
			{
				g_mf_api.startup = (iw3_mf_startup_fn)(void*)resolve_proc(g_mf_api.platform_mod, "MFStartup");
				g_mf_api.shutdown = (iw3_mf_shutdown_fn)(void*)resolve_proc(g_mf_api.platform_mod, "MFShutdown");
				g_mf_api.create_attributes = (iw3_mf_create_attributes_fn)(void*)resolve_proc(g_mf_api.platform_mod,
				                                                                              "MFCreateAttributes");
				g_mf_api.create_file = (iw3_mf_create_file_fn)(void*)resolve_proc(g_mf_api.platform_mod,
				                                                                  "MFCreateFile");
				g_mf_api.create_media_type = (iw3_mf_create_media_type_fn)(void*)resolve_proc(g_mf_api.platform_mod,
				                                                                              "MFCreateMediaType");
				g_mf_api.get_stride = (iw3_mf_get_stride_fn)(void*)resolve_proc(g_mf_api.platform_mod,
				                                                                "MFGetStrideForBitmapInfoHeader");
				g_mf_api.create_source_reader = (iw3_mf_create_source_reader_fn)(void*)
					resolve_proc(g_mf_api.reader_mod, "MFCreateSourceReaderFromByteStream");

				g_mf_api.ready = g_mf_api.startup != NULL && g_mf_api.shutdown != NULL &&
				                 g_mf_api.create_attributes != NULL && g_mf_api.create_file != NULL &&
				                 g_mf_api.create_media_type != NULL && g_mf_api.get_stride != NULL &&
				                 g_mf_api.create_source_reader != NULL;
			}
		}
		else
		{
			iw3_diagnostics_write(iw3_cs("Unable to locate System32 for optional media playback.\n"));
		}
	}
	const iw3_mf_api* res = g_mf_api.ready ? &g_mf_api : NULL;
	sys_mutex_unlock_exclusive(&g_mf_mutex);
	return res;
}

static dd_string unavailable_message(void)
{
	return iw3_cs("Audio/video support is unavailable because Windows media components could not be loaded. "
	              "On Windows N, enable the Media Feature Pack in Windows Optional Features, then restart ImageWalker. "
	              "Image browsing still works. No codec or feature is downloaded by ImageWalker.");
}

static void format_playback_failure(HRESULT hr, dd_slice_u8 out)
{
	char buf[256];
	snprintf(buf, sizeof(buf),
	         "Playback failed (0x%08" PRIX32 "). Windows needs a supported, undamaged file and an "
	         "installed codec. No codec is downloaded.",
	         (uint32_t)hr);
	(void)iw3_text_copy(out, iw3_cs(buf));
}

static void format_probe_failure(HRESULT hr, dd_slice_u8 out)
{
	char buf[256];
	snprintf(buf, sizeof(buf),
	         "Windows could not read this media (0x%08" PRIX32 "). The file may be damaged "
	         "or require a codec that is not installed.",
	         (uint32_t)hr);
	(void)iw3_text_copy(out, iw3_cs(buf));
}

/* ---- Runtime & Helpers --------------------------------------------------------------------------------------- */

typedef struct mf_runtime
{
	const iw3_mf_api* api;
	HRESULT apartment;
	HRESULT result;
} mf_runtime;

static void mf_runtime_init(mf_runtime* rt)
{
	memset(rt, 0, sizeof(*rt));
	rt->api = mf_acquire();
	rt->apartment = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	if (rt->api == NULL)
	{
		rt->result = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
	}
	else if (SUCCEEDED(rt->apartment) || rt->apartment == RPC_E_CHANGED_MODE)
	{
		rt->result = rt->api->startup(MF_VERSION, MFSTARTUP_FULL);
	}
	else
	{
		rt->result = rt->apartment;
	}
}

static void mf_runtime_shutdown(mf_runtime* rt)
{
	if (rt->api != NULL && SUCCEEDED(rt->result))
	{
		rt->api->shutdown();
	}
	if (SUCCEEDED(rt->apartment))
	{
		CoUninitialize();
	}
}

static bool utf8_to_wide(dd_string utf8, wchar_t* out, int out_cap)
{
	if (utf8.p == NULL || utf8.len == 0 || out_cap <= 0)
	{
		return false;
	}
	const int n = MultiByteToWideChar(CP_UTF8, 0, (const char*)utf8.p, (int)utf8.len, out, out_cap - 1);
	if (n <= 0 || n >= out_cap)
	{
		return false;
	}
	out[n] = L'\0';
	return true;
}

typedef enum video_conversion
{
	VIDEO_CONV_NONE = 0,
	VIDEO_CONV_RGB,
	VIDEO_CONV_SCALED_RGB
} video_conversion;

static HRESULT open_mf_reader(const iw3_mf_api* api, dd_string path, video_conversion conv,
                              IMFSourceReader** out_reader)
{
	*out_reader = NULL;
	wchar_t wpath[IW3_PATH_CAP];
	if (!utf8_to_wide(path, wpath, _countof(wpath)))
	{
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	}
	const DWORD attrs_file = GetFileAttributesW(wpath);
	if (attrs_file == INVALID_FILE_ATTRIBUTES || (attrs_file & FILE_ATTRIBUTE_DIRECTORY) != 0)
	{
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	}

	IMFAttributes* attrs = NULL;
	HRESULT hr = api->create_attributes(&attrs, 1);
	if (SUCCEEDED(hr))
	{
		if (conv == VIDEO_CONV_SCALED_RGB)
		{
			hr = attrs->lpVtbl->SetUINT32(attrs, &MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
		}
		else
		{
			hr = attrs->lpVtbl->SetUINT32(attrs, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING,
			                              conv == VIDEO_CONV_RGB ? TRUE : FALSE);
		}
	}

	IMFByteStream* stream = NULL;
	if (SUCCEEDED(hr))
	{
		hr = api->create_file(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, wpath, &stream);
	}
	if (SUCCEEDED(hr))
	{
		hr = api->create_source_reader(stream, attrs, out_reader);
	}
	if (stream != NULL)
	{
		stream->lpVtbl->Release(stream);
	}
	if (attrs != NULL)
	{
		attrs->lpVtbl->Release(attrs);
	}
	return hr;
}

static bool valid_mf_size(UINT32 width, UINT32 height)
{
	return width > 0 && height > 0 && width <= 16384 && height <= 16384 &&
	       (uint64_t)width * (uint64_t)height <= UINT64_C(64) * 1024 * 1024;
}

static dd_string mf_codec_name(const GUID* subtype, char* buf, size_t buf_cap)
{
	if (memcmp(subtype, &MFAudioFormat_PCM, sizeof(GUID)) == 0)
	{
		return iw3_cs("PCM");
	}
	if (memcmp(subtype, &MFAudioFormat_Float, sizeof(GUID)) == 0)
	{
		return iw3_cs("IEEE float");
	}
	if (memcmp(subtype, &MFAudioFormat_MP3, sizeof(GUID)) == 0)
	{
		return iw3_cs("MP3");
	}
	if (memcmp(subtype, &MFAudioFormat_AAC, sizeof(GUID)) == 0)
	{
		return iw3_cs("AAC");
	}
	if (memcmp(subtype, &MFAudioFormat_WMAudioV8, sizeof(GUID)) == 0)
	{
		return iw3_cs("Windows Media Audio");
	}
	if (memcmp(subtype, &MFAudioFormat_WMAudioV9, sizeof(GUID)) == 0)
	{
		return iw3_cs("Windows Media Audio Pro");
	}
	if (memcmp(subtype, &MFAudioFormat_WMAudio_Lossless, sizeof(GUID)) == 0)
	{
		return iw3_cs("Windows Media Audio Lossless");
	}

	GUID base = MFVideoFormat_H264;
	base.Data1 = subtype->Data1;
	if (memcmp(&base, subtype, sizeof(GUID)) == 0 && buf_cap >= 5u)
	{
		bool ok = true;
		for (uint32_t i = 0; i < 4u; ++i)
		{
			const uint8_t ch = (uint8_t)((subtype->Data1 >> (8u * i)) & 0xFFu);
			if (ch < 32u || ch > 126u)
			{
				ok = false;
				break;
			}
			buf[i] = (char)ch;
		}
		if (ok)
		{
			buf[4] = '\0';
			return iw3_cs(buf);
		}
	}

	wchar_t wguid[40];
	StringFromGUID2(subtype, wguid, _countof(wguid));
	const int n = WideCharToMultiByte(CP_UTF8, 0, wguid, -1, buf, (int)buf_cap, NULL, NULL);
	return n > 0 ? iw3_cs(buf) : iw3_string_empty();
}

typedef struct locked_picture
{
	IMFMediaBuffer* buffer;
	IMF2DBuffer* buffer2d;
	const BYTE* first;
	int64_t stride;
	bool locked;
	bool locked2d;
} locked_picture;

static void locked_picture_unlock(locked_picture* lp)
{
	if (lp->locked2d && lp->buffer2d != NULL)
	{
		lp->buffer2d->lpVtbl->Unlock2D(lp->buffer2d);
	}
	else if (lp->locked && lp->buffer != NULL)
	{
		lp->buffer->lpVtbl->Unlock(lp->buffer);
	}
	if (lp->buffer2d != NULL)
	{
		lp->buffer2d->lpVtbl->Release(lp->buffer2d);
	}
	if (lp->buffer != NULL)
	{
		lp->buffer->lpVtbl->Release(lp->buffer);
	}
	memset(lp, 0, sizeof(*lp));
}

static bool locked_picture_lock(locked_picture* lp, IMFSample* sample, UINT32 width, UINT32 height, LONG stride)
{
	memset(lp, 0, sizeof(*lp));
	if (FAILED(sample->lpVtbl->ConvertToContiguousBuffer(sample, &lp->buffer)) || lp->buffer == NULL)
	{
		return false;
	}
	(void)lp->buffer->lpVtbl->QueryInterface(lp->buffer, &IID_IMF2DBuffer, (void**)&lp->buffer2d);

	BYTE* pixels = NULL;
	DWORD length = 0;
	if (lp->buffer2d != NULL && SUCCEEDED(lp->buffer2d->lpVtbl->Lock2D(lp->buffer2d, &pixels, &stride)))
	{
		lp->locked2d = true;
	}
	else
	{
		if (FAILED(lp->buffer->lpVtbl->Lock(lp->buffer, &pixels, NULL, &length)))
		{
			locked_picture_unlock(lp);
			return false;
		}
		lp->locked = true;
	}

	const int64_t pitch = stride < 0 ? -(int64_t)stride : (int64_t)stride;
	if (pixels == NULL || pitch < (int64_t)width * 4 ||
	    (!lp->locked2d && (uint64_t)pitch * (uint64_t)height > (uint64_t)length))
	{
		locked_picture_unlock(lp);
		return false;
	}
	if (!lp->locked2d && stride < 0)
	{
		pixels += pitch * (int64_t)(height - 1u);
	}
	lp->first = pixels;
	lp->stride = (int64_t)stride;
	return true;
}

/* ---- System Probe & Poster ----------------------------------------------------------------------------------- */

void iw3_media_system_probe(dd_string path, const iw3_cancel* cancel, uint32_t gen, iw3_media_info* out)
{
	iw3_media_info_init(out);
	if (cancel != NULL && iw3_cancelled(cancel, gen))
	{
		return;
	}

	mf_runtime rt;
	mf_runtime_init(&rt);
	if (rt.api == NULL)
	{
		(void)iw3_text_copy(dd_slice_of(out->error, sizeof(out->error)), unavailable_message());
		mf_runtime_shutdown(&rt);
		return;
	}

	IMFSourceReader* reader = NULL;
	HRESULT hr = rt.result;
	if (SUCCEEDED(hr))
	{
		hr = open_mf_reader(rt.api, path, VIDEO_CONV_NONE, &reader);
	}
	if (FAILED(hr))
	{
		format_probe_failure(hr, dd_slice_of(out->error, sizeof(out->error)));
		mf_runtime_shutdown(&rt);
		return;
	}

	PROPVARIANT duration;
	PropVariantInit(&duration);
	if (SUCCEEDED(reader->lpVtbl->GetPresentationAttribute(reader, (DWORD)MF_SOURCE_READER_MEDIASOURCE, &MF_PD_DURATION,
	                                                       &duration)) &&
	    duration.vt == VT_UI8 && duration.uhVal.QuadPart <= (ULONGLONG)INT64_MAX)
	{
		out->has_duration = true;
		out->duration = (int64_t)duration.uhVal.QuadPart;
	}
	PropVariantClear(&duration);

	char codec_buf[256];
	codec_buf[0] = '\0';

	for (DWORD stream = 0; stream < 64 && (cancel == NULL || !iw3_cancelled(cancel, gen)); ++stream)
	{
		IMFMediaType* type = NULL;
		hr = reader->lpVtbl->GetNativeMediaType(reader, stream, 0, &type);
		if (hr == MF_E_INVALIDSTREAMNUMBER)
		{
			break;
		}
		if (FAILED(hr) || type == NULL)
		{
			continue;
		}

		GUID major = {0};
		GUID subtype = {0};
		if (SUCCEEDED(type->lpVtbl->GetGUID(type, &MF_MT_MAJOR_TYPE, &major)))
		{
			const bool video = memcmp(&major, &MFMediaType_Video, sizeof(GUID)) == 0;
			const bool audio = memcmp(&major, &MFMediaType_Audio, sizeof(GUID)) == 0;
			if ((video && !out->has_video) || (audio && !out->has_audio))
			{
				if (video)
				{
					out->has_video = true;
					UINT32 w = 0, h = 0, num = 0, den = 0;
					if (SUCCEEDED(mf_get_attribute_size(type, &MF_MT_FRAME_SIZE, &w, &h)) && valid_mf_size(w, h))
					{
						out->width = (int32_t)w;
						out->height = (int32_t)h;
					}
					if (SUCCEEDED(mf_get_attribute_ratio(type, &MF_MT_FRAME_RATE, &num, &den)))
					{
						out->frame_rate = iw3_media_frame_rate(num, den);
					}
				}
				if (audio)
				{
					out->has_audio = true;
				}
				if (SUCCEEDED(type->lpVtbl->GetGUID(type, &MF_MT_SUBTYPE, &subtype)))
				{
					char cname_buf[64];
					const dd_string cname = mf_codec_name(&subtype, cname_buf, sizeof(cname_buf));
					if (codec_buf[0] != '\0')
					{
						(void)iw3_text_append(dd_slice_of(codec_buf, sizeof(codec_buf)), iw3_cs("; "));
					}
					(void)iw3_text_append(dd_slice_of(codec_buf, sizeof(codec_buf)),
					                      iw3_cs(video ? "Video: " : "Audio: "));
					(void)iw3_text_append(dd_slice_of(codec_buf, sizeof(codec_buf)), cname);
				}
			}
		}
		type->lpVtbl->Release(type);
	}

	if (codec_buf[0] != '\0')
	{
		out->codec = iw3_intern(iw3_cs(codec_buf));
	}

	reader->lpVtbl->Release(reader);
	mf_runtime_shutdown(&rt);

	if (cancel != NULL && iw3_cancelled(cancel, gen))
	{
		iw3_media_info_free(out);
		return;
	}
	if (!out->has_video && !out->has_audio)
	{
		format_probe_failure(MF_E_INVALIDMEDIATYPE, dd_slice_of(out->error, sizeof(out->error)));
	}
}

iw3_image* iw3_media_system_poster(dd_string path, int32_t max_width, int32_t max_height, const iw3_cancel* cancel,
                                   uint32_t gen)
{
	if (max_width <= 0 || max_height <= 0 || (cancel != NULL && iw3_cancelled(cancel, gen)))
	{
		return NULL;
	}

	mf_runtime rt;
	mf_runtime_init(&rt);
	IMFSourceReader* reader = NULL;
	iw3_image* image = NULL;

	if (FAILED(rt.result) || FAILED(open_mf_reader(rt.api, path, VIDEO_CONV_RGB, &reader)))
	{
		mf_runtime_shutdown(&rt);
		return NULL;
	}

	const DWORD all_streams = (DWORD)MF_SOURCE_READER_ALL_STREAMS;
	const DWORD first_video = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;

	IMFMediaType* output = NULL;
	if (SUCCEEDED(reader->lpVtbl->SetStreamSelection(reader, all_streams, FALSE)) &&
	    SUCCEEDED(reader->lpVtbl->SetStreamSelection(reader, first_video, TRUE)) &&
	    SUCCEEDED(rt.api->create_media_type(&output)) &&
	    SUCCEEDED(output->lpVtbl->SetGUID(output, &MF_MT_MAJOR_TYPE, &MFMediaType_Video)) &&
	    SUCCEEDED(output->lpVtbl->SetGUID(output, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32)) &&
	    SUCCEEDED(reader->lpVtbl->SetCurrentMediaType(reader, first_video, NULL, output)))
	{
		for (int32_t attempt = 0; attempt < 128 && (cancel == NULL || !iw3_cancelled(cancel, gen)); ++attempt)
		{
			DWORD flags = 0;
			LONGLONG timestamp = 0;
			IMFSample* sample = NULL;
			if (FAILED(reader->lpVtbl->ReadSample(reader, first_video, 0, NULL, &flags, &timestamp, &sample)) ||
			    (flags & MF_SOURCE_READERF_ERROR) != 0)
			{
				if (sample != NULL)
				{
					sample->lpVtbl->Release(sample);
				}
				break;
			}
			if (sample == NULL)
			{
				if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
				{
					break;
				}
				continue;
			}

			IMFMediaType* actual = NULL;
			UINT32 width = 0, height = 0, stride_bits = 0;
			LONG stride = 0;
			bool got_fmt = SUCCEEDED(reader->lpVtbl->GetCurrentMediaType(reader, first_video, &actual)) &&
			               SUCCEEDED(mf_get_attribute_size(actual, &MF_MT_FRAME_SIZE, &width, &height)) &&
			               valid_mf_size(width, height);
			if (got_fmt)
			{
				if (SUCCEEDED(actual->lpVtbl->GetUINT32(actual, &MF_MT_DEFAULT_STRIDE, &stride_bits)))
				{
					stride = (LONG)stride_bits;
				}
				else if (FAILED(rt.api->get_stride(MFVideoFormat_RGB32.Data1, width, &stride)))
				{
					got_fmt = false;
				}
			}
			if (actual != NULL)
			{
				actual->lpVtbl->Release(actual);
			}

			locked_picture lp;
			if (got_fmt && locked_picture_lock(&lp, sample, width, height, stride))
			{
				const double sx = (double)max_width / (double)width;
				const double sy = (double)max_height / (double)height;
				double scale = 1.0;
				if (sx < scale)
				{
					scale = sx;
				}
				if (sy < scale)
				{
					scale = sy;
				}
				const int32_t dst_w = iw3_max_i32(1, (int32_t)((double)width * scale));
				const int32_t dst_h = iw3_max_i32(1, (int32_t)((double)height * scale));
				image = iw3_image_create(DD_PIXEL_BGRA8, dst_w, dst_h);
				if (image != NULL)
				{
					for (int32_t y = 0; y < dst_h; ++y)
					{
						if (cancel != NULL && iw3_cancelled(cancel, gen))
						{
							iw3_image_release(image);
							image = NULL;
							break;
						}
						const int64_t src_y = (int64_t)y * (int64_t)height / (int64_t)dst_h;
						const BYTE* row = lp.first + src_y * lp.stride;
						uint8_t* dst = image->pixels.pixels + (size_t)y * (size_t)image->pixels.stride;
						for (int32_t x = 0; x < dst_w; ++x)
						{
							const int64_t src_x = (int64_t)x * (int64_t)width / (int64_t)dst_w;
							uint32_t px = 0;
							memcpy(&px, row + src_x * 4, sizeof(px));
							px |= 0xFF000000u;
							memcpy(dst + (size_t)x * 4u, &px, sizeof(px));
						}
					}
				}
				locked_picture_unlock(&lp);
			}
			sample->lpVtbl->Release(sample);
			break;
		}
	}

	if (output != NULL)
	{
		output->lpVtbl->Release(output);
	}
	reader->lpVtbl->Release(reader);
	mf_runtime_shutdown(&rt);
	return image;
}

/* ---- System Decoder ------------------------------------------------------------------------------------------ */

struct iw3_media_system_decoder
{
	mf_runtime rt;
	IMFSourceReader* reader;
	char error[IW3_LINE_CAP];
	bool has_duration;
	int64_t duration;
	UINT32 width;
	UINT32 height;
	LONG stride;
	bool video;
	bool audio_stream;
	bool audio;
	bool seekable;
};

static bool sys_fail(iw3_media_system_decoder* d, HRESULT hr)
{
	format_playback_failure(hr, dd_slice_of(d->error, sizeof(d->error)));
	return false;
}

static HRESULT create_rgb32_type(const iw3_mf_api* api, IMFMediaType** out)
{
	HRESULT hr = api->create_media_type(out);
	if (SUCCEEDED(hr))
	{
		hr = (*out)->lpVtbl->SetGUID(*out, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
	}
	if (SUCCEEDED(hr))
	{
		hr = (*out)->lpVtbl->SetGUID(*out, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
	}
	return hr;
}

static bool read_mf_video_format(iw3_media_system_decoder* d)
{
	IMFMediaType* current = NULL;
	UINT32 w = 0, h = 0, stride_bits = 0;
	const DWORD first_video = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
	if (FAILED(d->reader->lpVtbl->GetCurrentMediaType(d->reader, first_video, &current)) || current == NULL)
	{
		return false;
	}
	bool ok = SUCCEEDED(mf_get_attribute_size(current, &MF_MT_FRAME_SIZE, &w, &h)) && valid_mf_size(w, h);
	LONG s = 0;
	if (ok)
	{
		if (SUCCEEDED(current->lpVtbl->GetUINT32(current, &MF_MT_DEFAULT_STRIDE, &stride_bits)))
		{
			s = (LONG)stride_bits;
		}
		else if (FAILED(d->rt.api->get_stride(MFVideoFormat_RGB32.Data1, w, &s)))
		{
			ok = false;
		}
	}
	current->lpVtbl->Release(current);
	if (ok)
	{
		d->width = w;
		d->height = h;
		d->stride = s;
	}
	return ok;
}

static HRESULT configure_mf_video(iw3_media_system_decoder* d)
{
	const DWORD first_video = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
	IMFMediaType* native = NULL;
	HRESULT hr = d->reader->lpVtbl->GetNativeMediaType(d->reader, first_video, 0, &native);
	if (FAILED(hr) || native == NULL)
	{
		return hr;
	}

	UINT32 nw = 0, nh = 0, num = 0, den = 0;
	if (SUCCEEDED(mf_get_attribute_size(native, &MF_MT_FRAME_SIZE, &nw, &nh)) && valid_mf_size(nw, nh) &&
	    SUCCEEDED(mf_get_attribute_ratio(native, &MF_MT_PIXEL_ASPECT_RATIO, &num, &den)) && num != 0 && den != 0 &&
	    num != den)
	{
		const UINT32 square = (UINT32)llround((double)nw * (double)num / (double)den) & ~1u;
		IMFMediaType* scaled = NULL;
		if (valid_mf_size(square, nh) && SUCCEEDED(create_rgb32_type(d->rt.api, &scaled)) &&
		    SUCCEEDED(mf_set_attribute_size(scaled, &MF_MT_FRAME_SIZE, square, nh)) &&
		    SUCCEEDED(mf_set_attribute_ratio(scaled, &MF_MT_PIXEL_ASPECT_RATIO, 1, 1)) &&
		    SUCCEEDED(d->reader->lpVtbl->SetCurrentMediaType(d->reader, first_video, NULL, scaled)) &&
		    read_mf_video_format(d))
		{
			scaled->lpVtbl->Release(scaled);
			native->lpVtbl->Release(native);
			return S_OK;
		}
		if (scaled != NULL)
		{
			scaled->lpVtbl->Release(scaled);
		}
	}
	native->lpVtbl->Release(native);

	IMFMediaType* output = NULL;
	hr = create_rgb32_type(d->rt.api, &output);
	if (SUCCEEDED(hr))
	{
		hr = d->reader->lpVtbl->SetCurrentMediaType(d->reader, first_video, NULL, output);
	}
	if (output != NULL)
	{
		output->lpVtbl->Release(output);
	}
	if (SUCCEEDED(hr) && !read_mf_video_format(d))
	{
		hr = MF_E_INVALIDMEDIATYPE;
	}
	return hr;
}

iw3_media_system_decoder* iw3_media_system_open(dd_string path, bool video)
{
	if (mf_acquire() == NULL)
	{
		return NULL;
	}
	iw3_media_system_decoder* d = (iw3_media_system_decoder*)dd_alloc(iw3_alloc(), sizeof(*d));
	if (d == NULL)
	{
		return NULL;
	}
	memset(d, 0, sizeof(*d));
	mf_runtime_init(&d->rt);

	HRESULT hr = d->rt.result;
	if (SUCCEEDED(hr))
	{
		hr = open_mf_reader(d->rt.api, path, VIDEO_CONV_SCALED_RGB, &d->reader);
	}
	if (FAILED(hr))
	{
		iw3_media_system_decoder_destroy(d);
		return NULL;
	}

	const DWORD all_streams = (DWORD)MF_SOURCE_READER_ALL_STREAMS;
	const DWORD first_video = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
	const DWORD first_audio = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;

	IMFMediaType* native = NULL;
	d->video = video && SUCCEEDED(d->reader->lpVtbl->GetNativeMediaType(d->reader, first_video, 0, &native));
	if (native != NULL)
	{
		native->lpVtbl->Release(native);
		native = NULL;
	}
	d->audio_stream = SUCCEEDED(d->reader->lpVtbl->GetNativeMediaType(d->reader, first_audio, 0, &native));
	if (native != NULL)
	{
		native->lpVtbl->Release(native);
		native = NULL;
	}

	hr = d->reader->lpVtbl->SetStreamSelection(d->reader, all_streams, FALSE);
	if (FAILED(hr))
	{
		iw3_media_system_decoder_destroy(d);
		return NULL;
	}

	if (d->video)
	{
		hr = configure_mf_video(d);
		if (SUCCEEDED(hr))
		{
			hr = d->reader->lpVtbl->SetStreamSelection(d->reader, first_video, TRUE);
		}
		if (FAILED(hr))
		{
			if (!d->audio_stream)
			{
				iw3_media_system_decoder_destroy(d);
				return NULL;
			}
			iw3_diagnostics_write(iw3_cs("The video cannot be decoded by Media Foundation; only its sound plays.\n"));
			d->video = false;
		}
	}

	if (!d->video && !d->audio_stream)
	{
		iw3_media_system_decoder_destroy(d);
		return NULL;
	}

	PROPVARIANT val;
	PropVariantInit(&val);
	if (SUCCEEDED(d->reader->lpVtbl->GetPresentationAttribute(d->reader, (DWORD)MF_SOURCE_READER_MEDIASOURCE,
	                                                          &MF_PD_DURATION, &val)) &&
	    val.vt == VT_UI8 && val.uhVal.QuadPart <= (ULONGLONG)INT64_MAX)
	{
		d->has_duration = true;
		d->duration = (int64_t)val.uhVal.QuadPart;
	}
	PropVariantClear(&val);

	if (SUCCEEDED(d->reader->lpVtbl->GetPresentationAttribute(d->reader, (DWORD)MF_SOURCE_READER_MEDIASOURCE,
	                                                          &MF_SOURCE_READER_MEDIASOURCE_CHARACTERISTICS, &val)) &&
	    val.vt == VT_UI4)
	{
		d->seekable = (val.ulVal & MFMEDIASOURCE_CAN_SEEK) != 0;
	}
	PropVariantClear(&val);

	return d;
}

void iw3_media_system_decoder_destroy(iw3_media_system_decoder* d)
{
	if (d == NULL)
	{
		return;
	}
	if (d->reader != NULL)
	{
		d->reader->lpVtbl->Release(d->reader);
		d->reader = NULL;
	}
	mf_runtime_shutdown(&d->rt);
	dd_free(iw3_alloc(), d, sizeof(*d));
}

dd_string iw3_media_system_decoder_error(const iw3_media_system_decoder* d)
{
	return d != NULL ? iw3_cs(d->error) : iw3_string_empty();
}

bool iw3_media_system_decoder_has_video(const iw3_media_system_decoder* d)
{
	return d != NULL && d->video;
}

bool iw3_media_system_decoder_has_audio(const iw3_media_system_decoder* d)
{
	return d != NULL && d->audio_stream;
}

bool iw3_media_system_decoder_can_seek(const iw3_media_system_decoder* d)
{
	return d != NULL && d->seekable;
}

bool iw3_media_system_decoder_duration(const iw3_media_system_decoder* d, int64_t* out_duration)
{
	if (d == NULL || !d->has_duration || out_duration == NULL)
	{
		return false;
	}
	*out_duration = d->duration;
	return true;
}

bool iw3_media_system_decoder_decode_audio(iw3_media_system_decoder* d, const iw3_media_audio_format* format)
{
	if (d == NULL || d->reader == NULL || !d->audio_stream || format == NULL || format->sample_rate == 0u ||
	    format->channels == 0u)
	{
		return false;
	}

	const DWORD first_audio = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
	const UINT32 bits = format->format == IW3_MEDIA_SAMPLE_INT16 ? 16u : 32u;
	const GUID subtype = format->format == IW3_MEDIA_SAMPLE_FLOAT32 ? MFAudioFormat_Float : MFAudioFormat_PCM;
	const UINT32 fb = iw3_media_audio_format_frame_bytes(format);

	IMFMediaType* type = NULL;
	HRESULT hr = d->rt.api->create_media_type(&type);
	if (SUCCEEDED(hr))
	{
		hr = type->lpVtbl->SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
	}
	if (SUCCEEDED(hr))
	{
		hr = type->lpVtbl->SetGUID(type, &MF_MT_SUBTYPE, &subtype);
	}
	if (SUCCEEDED(hr))
	{
		hr = type->lpVtbl->SetUINT32(type, &MF_MT_AUDIO_NUM_CHANNELS, format->channels);
	}
	if (SUCCEEDED(hr))
	{
		hr = type->lpVtbl->SetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, format->sample_rate);
	}
	if (SUCCEEDED(hr))
	{
		hr = type->lpVtbl->SetUINT32(type, &MF_MT_AUDIO_BITS_PER_SAMPLE, bits);
	}
	if (SUCCEEDED(hr))
	{
		hr = type->lpVtbl->SetUINT32(type, &MF_MT_AUDIO_BLOCK_ALIGNMENT, fb);
	}
	if (SUCCEEDED(hr))
	{
		hr = type->lpVtbl->SetUINT32(type, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, format->sample_rate * fb);
	}
	if (SUCCEEDED(hr))
	{
		hr = type->lpVtbl->SetUINT32(type, &MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
	}
	if (SUCCEEDED(hr) && format->channel_mask != 0u)
	{
		hr = type->lpVtbl->SetUINT32(type, &MF_MT_AUDIO_CHANNEL_MASK, (UINT32)format->channel_mask);
	}
	if (SUCCEEDED(hr))
	{
		hr = d->reader->lpVtbl->SetCurrentMediaType(d->reader, first_audio, NULL, type);
	}
	if (type != NULL)
	{
		type->lpVtbl->Release(type);
	}

	IMFMediaType* actual = NULL;
	if (SUCCEEDED(hr))
	{
		hr = d->reader->lpVtbl->GetCurrentMediaType(d->reader, first_audio, &actual);
	}
	GUID actual_sub = {0};
	if (SUCCEEDED(hr) && actual != NULL)
	{
		if (FAILED(actual->lpVtbl->GetGUID(actual, &MF_MT_SUBTYPE, &actual_sub)) ||
		    memcmp(&actual_sub, &subtype, sizeof(GUID)) != 0 ||
		    mf_get_attribute_uint32(actual, &MF_MT_AUDIO_SAMPLES_PER_SECOND, 0) != format->sample_rate ||
		    mf_get_attribute_uint32(actual, &MF_MT_AUDIO_NUM_CHANNELS, 0) != format->channels ||
		    mf_get_attribute_uint32(actual, &MF_MT_AUDIO_BITS_PER_SAMPLE, 0) != bits)
		{
			hr = MF_E_INVALIDMEDIATYPE;
		}
	}
	if (actual != NULL)
	{
		actual->lpVtbl->Release(actual);
	}
	if (SUCCEEDED(hr))
	{
		hr = d->reader->lpVtbl->SetStreamSelection(d->reader, first_audio, TRUE);
	}

	d->audio = SUCCEEDED(hr);
	return d->audio;
}

static iw3_media_read_result mf_read_sample(iw3_media_system_decoder* d, DWORD stream, IMFSample** out_sample,
                                            LONGLONG* out_time)
{
	for (int32_t attempt = 0; attempt < 1024; ++attempt)
	{
		DWORD flags = 0;
		IMFSample* sample = NULL;
		const HRESULT hr = d->reader->lpVtbl->ReadSample(d->reader, stream, 0, NULL, &flags, out_time, &sample);
		if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR) != 0)
		{
			if (sample != NULL)
			{
				sample->lpVtbl->Release(sample);
			}
			(void)sys_fail(d, FAILED(hr) ? hr : E_FAIL);
			return IW3_MEDIA_READ_FAILED;
		}
		if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0 &&
		    stream == (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM && !read_mf_video_format(d))
		{
			if (sample != NULL)
			{
				sample->lpVtbl->Release(sample);
			}
			(void)sys_fail(d, MF_E_INVALIDMEDIATYPE);
			return IW3_MEDIA_READ_FAILED;
		}
		if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
		{
			if (sample != NULL)
			{
				sample->lpVtbl->Release(sample);
			}
			return IW3_MEDIA_READ_END;
		}
		if (sample != NULL)
		{
			*out_sample = sample;
			return IW3_MEDIA_READ_SAMPLE;
		}
	}
	(void)sys_fail(d, MF_E_INVALID_STREAM_DATA);
	return IW3_MEDIA_READ_FAILED;
}

iw3_media_read_result iw3_media_system_decoder_read_video(iw3_media_system_decoder* d, iw3_media_video_frame* frame)
{
	if (d == NULL || d->reader == NULL || !d->video || frame == NULL)
	{
		return IW3_MEDIA_READ_END;
	}

	IMFSample* sample = NULL;
	LONGLONG time = 0;
	const iw3_media_read_result r = mf_read_sample(d, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &sample, &time);
	if (r != IW3_MEDIA_READ_SAMPLE)
	{
		return r;
	}

	locked_picture lp;
	if (!locked_picture_lock(&lp, sample, d->width, d->height, d->stride))
	{
		sample->lpVtbl->Release(sample);
		(void)sys_fail(d, MF_E_INVALIDMEDIATYPE);
		return IW3_MEDIA_READ_FAILED;
	}

	iw3_image* img = iw3_image_reuse(frame->picture, DD_PIXEL_BGRX8, (int32_t)d->width, (int32_t)d->height);
	if (img == NULL)
	{
		locked_picture_unlock(&lp);
		sample->lpVtbl->Release(sample);
		(void)sys_fail(d, E_OUTOFMEMORY);
		return IW3_MEDIA_READ_FAILED;
	}

	const size_t row_bytes = (size_t)d->width * 4u;
	for (UINT32 y = 0; y < d->height; ++y)
	{
		memcpy(img->pixels.pixels + (size_t)y * (size_t)img->pixels.stride, lp.first + (int64_t)y * lp.stride,
		       row_bytes);
	}
	locked_picture_unlock(&lp);

	LONGLONG sample_duration = 0;
	frame->time = (int64_t)time;
	frame->duration = SUCCEEDED(sample->lpVtbl->GetSampleDuration(sample, &sample_duration)) ? (int64_t)sample_duration
	                                                                                         : 0;
	if (img != frame->picture)
	{
		iw3_image_release(frame->picture);
		frame->picture = img;
	}

	sample->lpVtbl->Release(sample);
	return IW3_MEDIA_READ_SAMPLE;
}

iw3_media_read_result iw3_media_system_decoder_read_audio(iw3_media_system_decoder* d, iw3_media_audio_block* block)
{
	if (d == NULL || d->reader == NULL || !d->audio || block == NULL)
	{
		return IW3_MEDIA_READ_END;
	}

	IMFSample* sample = NULL;
	LONGLONG time = 0;
	const iw3_media_read_result r = mf_read_sample(d, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &sample, &time);
	if (r != IW3_MEDIA_READ_SAMPLE)
	{
		return r;
	}

	IMFMediaBuffer* buffer = NULL;
	BYTE* data = NULL;
	DWORD length = 0;
	HRESULT hr = sample->lpVtbl->ConvertToContiguousBuffer(sample, &buffer);
	if (SUCCEEDED(hr) && buffer != NULL)
	{
		hr = buffer->lpVtbl->Lock(buffer, &data, NULL, &length);
	}
	if (FAILED(hr) || data == NULL)
	{
		if (buffer != NULL)
		{
			buffer->lpVtbl->Release(buffer);
		}
		sample->lpVtbl->Release(sample);
		(void)sys_fail(d, hr);
		return IW3_MEDIA_READ_FAILED;
	}

	iw3_array_clear(&block->samples);
	(void)iw3_array_append(&block->samples, dd_view_of(data, (size_t)length));
	buffer->lpVtbl->Unlock(buffer);
	buffer->lpVtbl->Release(buffer);
	sample->lpVtbl->Release(sample);
	block->time = (int64_t)time;
	return IW3_MEDIA_READ_SAMPLE;
}

bool iw3_media_system_decoder_seek(iw3_media_system_decoder* d, int64_t time)
{
	if (d == NULL || d->reader == NULL || !d->seekable)
	{
		return false;
	}
	PROPVARIANT pos;
	PropVariantInit(&pos);
	pos.vt = VT_I8;
	pos.hVal.QuadPart = time > 0 ? time : 0;
	const HRESULT hr = d->reader->lpVtbl->SetCurrentPosition(d->reader, &GUID_NULL, &pos);
	return SUCCEEDED(hr);
}

void iw3_av_host_set_unavailable(bool unavailable)
{
	if (unavailable)
	{
		(void)iw3_media_native_scoped_unavailable_begin();
	}
	else
	{
		iw3_media_native_scoped_unavailable_end(false);
	}
}

bool iw3_av_host_available(void)
{
	return mf_acquire() != NULL;
}

#endif
