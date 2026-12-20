// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The application's Windows side of FFmpeg hardware decoding: D3D11VA hardware decode target,
// driver capability checks, device creation, and surface locking.

#include "av_format.h"

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>

#include <string.h>

iw3_av_hw_decode_target iw3_av_platform_hw_decode_target(void)
{
	iw3_av_hw_decode_target t;
	t.device_type = (int32_t)AV_HWDEVICE_TYPE_D3D11VA;
	t.pix_fmt = AV_PIX_FMT_D3D11;
	return t;
}

static const GUID iw3_profile_h264_nofgt = {0x1b81be68,
                                            0xa0c7,
                                            0x11d3,
                                            {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};
static const GUID iw3_profile_h264_fgt = {0x1b81be69, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};
static const GUID iw3_profile_mpeg2 = {0xee27417f, 0x5e28, 0x4e65, {0xbe, 0xea, 0x1d, 0x26, 0xb5, 0x08, 0xad, 0xc9}};
static const GUID iw3_profile_mpeg2and1 = {0x86695f12,
                                           0x340e,
                                           0x4f04,
                                           {0x9f, 0xd3, 0x92, 0x53, 0xdd, 0x32, 0x74, 0x60}};
static const GUID iw3_profile_vc1 = {0x1b81bea3, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};
static const GUID iw3_profile_vc1_d2010 = {0x1b81bea4,
                                           0xa0c7,
                                           0x11d3,
                                           {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};
static const GUID iw3_profile_hevc_main = {0x5b11d51b,
                                           0x2f4c,
                                           0x4452,
                                           {0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0}};
static const GUID iw3_profile_hevc_main10 = {0x107af0e0,
                                             0xef1a,
                                             0x4d19,
                                             {0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13}};
static const GUID iw3_profile_vp9_0 = {0x463707f8, 0xa1d0, 0x4585, {0x87, 0x6d, 0x83, 0xaa, 0x6d, 0x60, 0xb8, 0x9e}};
static const GUID iw3_profile_vp9_2 = {0xa4c749ef, 0x6ecf, 0x48aa, {0x84, 0x48, 0x50, 0xa7, 0xa1, 0x16, 0x5f, 0xf7}};
static const GUID iw3_profile_av1_0 = {0xb8be4ccb, 0xcf53, 0x46ba, {0x8d, 0x59, 0xd6, 0xb8, 0xa6, 0xda, 0x5d, 0x2a}};

static size_t hw_decoder_profiles(enum AVCodecID codec, int32_t bit_depth, GUID out[2])
{
	if (codec == AV_CODEC_ID_H264)
	{
		if (bit_depth <= 8)
		{
			out[0] = iw3_profile_h264_nofgt;
			out[1] = iw3_profile_h264_fgt;
			return 2;
		}
	}
	else if (codec == AV_CODEC_ID_MPEG2VIDEO)
	{
		if (bit_depth <= 8)
		{
			out[0] = iw3_profile_mpeg2;
			out[1] = iw3_profile_mpeg2and1;
			return 2;
		}
	}
	else if (codec == AV_CODEC_ID_VC1 || codec == AV_CODEC_ID_WMV3)
	{
		if (bit_depth <= 8)
		{
			out[0] = iw3_profile_vc1_d2010;
			out[1] = iw3_profile_vc1;
			return 2;
		}
	}
	else if (codec == AV_CODEC_ID_HEVC)
	{
		if (bit_depth <= 8)
		{
			out[0] = iw3_profile_hevc_main;
			return 1;
		}
		if (bit_depth == 10)
		{
			out[0] = iw3_profile_hevc_main10;
			return 1;
		}
	}
	else if (codec == AV_CODEC_ID_VP9)
	{
		if (bit_depth <= 8)
		{
			out[0] = iw3_profile_vp9_0;
			return 1;
		}
		if (bit_depth == 10)
		{
			out[0] = iw3_profile_vp9_2;
			return 1;
		}
	}
	else if (codec == AV_CODEC_ID_AV1)
	{
		if (bit_depth <= 10)
		{
			out[0] = iw3_profile_av1_0;
			return 1;
		}
	}

	return 0;
}

static ID3D11VideoDevice* hw_video_device(struct AVBufferRef* device)
{
	const AVHWDeviceContext* device_ctx = device != NULL ? (const AVHWDeviceContext*)device->data : NULL;
	const AVD3D11VADeviceContext* hwctx = device_ctx != NULL ? (const AVD3D11VADeviceContext*)device_ctx->hwctx : NULL;
	return hwctx != NULL ? hwctx->video_device : NULL;
}

bool iw3_av_platform_hw_decode_supported(struct AVBufferRef* device, enum AVCodecID codec, int32_t bit_depth,
                                         int32_t width, int32_t height)
{
	ID3D11VideoDevice* video_device = hw_video_device(device);
	if (video_device == NULL || width <= 0 || height <= 0)
	{
		return false;
	}

	GUID wanted[2];
	const size_t wanted_count = hw_decoder_profiles(codec, bit_depth, wanted);
	if (wanted_count == 0)
	{
		return false;
	}

	const DXGI_FORMAT format = bit_depth > 8 ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
	const UINT count = video_device->lpVtbl->GetVideoDecoderProfileCount(video_device);

	for (UINT i = 0; i < count; ++i)
	{
		GUID profile;
		memset(&profile, 0, sizeof profile);
		if (FAILED(video_device->lpVtbl->GetVideoDecoderProfile(video_device, i, &profile)))
		{
			continue;
		}

		bool match = false;
		for (size_t j = 0; j < wanted_count; ++j)
		{
			if (memcmp(&profile, &wanted[j], sizeof(GUID)) == 0)
			{
				match = true;
				break;
			}
		}
		if (!match)
		{
			continue;
		}

		BOOL supported = FALSE;
		if (FAILED(video_device->lpVtbl->CheckVideoDecoderFormat(video_device, &profile, format, &supported)) ||
		    !supported)
		{
			continue;
		}

		D3D11_VIDEO_DECODER_DESC desc;
		memset(&desc, 0, sizeof desc);
		desc.Guid = profile;
		desc.SampleWidth = (UINT)width;
		desc.SampleHeight = (UINT)height;
		desc.OutputFormat = format;

		UINT configs = 0;
		if (SUCCEEDED(video_device->lpVtbl->GetVideoDecoderConfigCount(video_device, &desc, &configs)) && configs > 0)
		{
			return true;
		}
	}

	return false;
}

bool iw3_av_platform_hw_device_usable(struct AVBufferRef* device)
{
	const AVHWDeviceContext* device_ctx = device != NULL ? (const AVHWDeviceContext*)device->data : NULL;
	const AVD3D11VADeviceContext* hwctx = device_ctx != NULL ? (const AVD3D11VADeviceContext*)device_ctx->hwctx : NULL;
	return hwctx != NULL && hwctx->device != NULL &&
	       hwctx->device->lpVtbl->GetDeviceRemovedReason(hwctx->device) == S_OK;
}

struct AVBufferRef* iw3_av_platform_create_hw_device(int32_t device_type)
{
	if (device_type != (int32_t)AV_HWDEVICE_TYPE_D3D11VA)
	{
		return NULL;
	}

	AVBufferRef* ref = NULL;
	return av_hwdevice_ctx_create(&ref, AV_HWDEVICE_TYPE_D3D11VA, NULL, NULL, 0) == 0 ? ref : NULL;
}

void iw3_av_platform_decode_lock(const struct AVHWFramesContext* frames, iw3_av_video_picture* picture)
{
	if (picture == NULL)
	{
		return;
	}

	const AVD3D11VADeviceContext* hwctx = (frames != NULL && frames->device_ctx != NULL)
	                                          ? (const AVD3D11VADeviceContext*)frames->device_ctx->hwctx
	                                          : NULL;
	if (hwctx == NULL)
	{
		return;
	}

	picture->lock = hwctx->lock;
	picture->unlock = hwctx->unlock;
	picture->lock_ctx = hwctx->lock_ctx;
}

#endif
