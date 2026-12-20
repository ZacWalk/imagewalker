/* ImageWalker 2.0, 2.2 and 2.3 in C: the Windows Imaging Component route (iw_codec.h's iw_wic_decode and
   iw_wic_extension_list). Fenced: WIC is called from this file alone, through its C interface.

   The route is the legacy's CLoadWindows (FileModern.h) over libdesktop's WIC decoder (platform/win/image.cpp): the bytes
   open as a memory stream, the first frame is converted to 32-bit BGRA with straight alpha, and the EXIF orientation is
   read from System.Photo.Orientation, then the APP1 and IFD tags. The rows are returned as the file stores them, and
   iw_codec.c turns them upright: the legacy's WIC rotator makes the same pixel moves. The limits are the legacy's
   DecodeOptions: 512 MiB of input, 100000 pixels a side and 256 MiB decoded. */

#define COBJMACROS
#define INITGUID

#include "iw_codec.h"

#include <objbase.h>
#include <propidl.h>
#include <wctype.h>
#include <wincodec.h>

#include <string.h>

#define IW_WIC_INPUT_LIMIT ((size_t)512 * 1024 * 1024)
#define IW_WIC_DECODED_LIMIT (UINT64_C(256) * 1024 * 1024)
#define IW_WIC_SIDE_LIMIT 100000u
#define IW_WIC_PROGRESS_ROWS 16u

/* Extension names: each is a few characters, and the codecs install about two dozen between them. */
#define IW_WIC_NAME_CHARS 32
#define IW_WIC_NAMES 256
#define IW_WIC_TEXT_CHARS 16384
#define IW_WIC_CODEC_CHARS 1024

static iw_status iw_wic_fail(iw_error* error, iw_status status, const char* text)
{
	iw_error_set(error, status, text);
	return status;
}

/* COM for the calling thread, as libdesktop's com_apartment does it: multithreaded, and uninitialised only by the call
   that began it. */
typedef struct iw_com_scope
{
	bool started;
} iw_com_scope;

static bool iw_com_enter(iw_com_scope* scope)
{
	const HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	scope->started = hr == S_OK || hr == S_FALSE;
	return scope->started || hr == RPC_E_CHANGED_MODE;
}

static void iw_com_leave(const iw_com_scope* scope)
{
	if (scope->started) CoUninitialize();
}

/* The WIC objects one decode holds. Each is released by iw_wic_release, in any state. */
typedef struct iw_wic_session
{
	IWICImagingFactory* factory;
	IWICStream* stream;
	IWICBitmapDecoder* decoder;
	IWICBitmapFrameDecode* frame;
	IWICMetadataQueryReader* reader;
	IWICFormatConverter* converter;
} iw_wic_session;

static void iw_wic_release(iw_wic_session* s)
{
	if (s->converter != NULL) IWICFormatConverter_Release(s->converter);
	if (s->reader != NULL) IWICMetadataQueryReader_Release(s->reader);
	if (s->frame != NULL) IWICBitmapFrameDecode_Release(s->frame);
	if (s->decoder != NULL) IWICBitmapDecoder_Release(s->decoder);
	if (s->stream != NULL) IWICStream_Release(s->stream);
	if (s->factory != NULL) IWICImagingFactory_Release(s->factory);
	memset(s, 0, sizeof *s);
}

/* The EXIF orientation the file states, 1 to 8: the first of the three queries that answers in that range, as libdesktop's
   orientation() asks them. 1 when none does. */
static uint32_t iw_wic_orientation(IWICMetadataQueryReader* reader)
{
	static const wchar_t* const queries[] = {L"System.Photo.Orientation", L"/app1/ifd/{ushort=274}",
	                                         L"/ifd/{ushort=274}"};
	size_t i;

	if (reader == NULL) return 1;
	for (i = 0; i < sizeof queries / sizeof queries[0]; ++i)
	{
		PROPVARIANT value;
		uint32_t result = 0;

		PropVariantInit(&value);
		if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(reader, queries[i], &value)))
		{
			if (value.vt == VT_UI2) result = value.uiVal;
			else if (value.vt == VT_UI4) result = value.ulVal;
		}
		PropVariantClear(&value);
		if (result >= 1 && result <= 8) return result;
	}
	return 1;
}

/* Opens the bytes, takes the first frame's size and checks the limits before any pixel is copied. */
static iw_status iw_wic_open(iw_wic_session* s, iw_view_u8 bytes, UINT* width, UINT* height, uint32_t* orientation,
                             iw_error* error)
{
	const HRESULT created = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
	                                         &IID_IWICImagingFactory, (void**)&s->factory);
	if (FAILED(created) || s->factory == NULL)
		return iw_wic_fail(error, IW_FAILED, "The Windows image codecs are not available.");
	if (FAILED(IWICImagingFactory_CreateStream(s->factory, &s->stream)) || s->stream == NULL)
		return iw_wic_fail(error, IW_FAILED, "The image could not be decoded.");
	/* The stream only reads the bytes, so the constness of the view is kept by the caller, not by WIC. */
	if (FAILED(IWICStream_InitializeFromMemory(s->stream, (BYTE*)(void*)bytes.p, (DWORD)bytes.len)))
		return iw_wic_fail(error, IW_MALFORMED, "The image could not be decoded.");
	if (FAILED(IWICImagingFactory_CreateDecoderFromStream(s->factory, (IStream*)s->stream, NULL,
	                                                      WICDecodeMetadataCacheOnLoad, &s->decoder)) ||
	    s->decoder == NULL)
		return iw_wic_fail(error, IW_MALFORMED, "The image could not be decoded.");
	if (FAILED(IWICBitmapDecoder_GetFrame(s->decoder, 0, &s->frame)) || s->frame == NULL)
		return iw_wic_fail(error, IW_MALFORMED, "The image could not be decoded.");
	if (FAILED(IWICBitmapFrameDecode_GetSize(s->frame, width, height)) || *width == 0 || *height == 0)
		return iw_wic_fail(error, IW_MALFORMED, "The image could not be decoded.");
	if (*width > IW_WIC_SIDE_LIMIT || *height > IW_WIC_SIDE_LIMIT ||
	    (uint64_t)*width * (uint64_t)*height * 4u > IW_WIC_DECODED_LIMIT)
		return iw_wic_fail(error, IW_RESOURCE_LIMIT, "The image exceeds the decoded-memory limit.");
	if (FAILED(IWICBitmapFrameDecode_GetMetadataQueryReader(s->frame, &s->reader))) s->reader = NULL;
	*orientation = iw_wic_orientation(s->reader);
	if (FAILED(IWICImagingFactory_CreateFormatConverter(s->factory, &s->converter)) || s->converter == NULL)
		return iw_wic_fail(error, IW_MALFORMED, "The image could not be decoded.");
	if (FAILED(IWICFormatConverter_Initialize(s->converter, (IWICBitmapSource*)s->frame, &GUID_WICPixelFormat32bppBGRA,
	                                          WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom)))
		return iw_wic_fail(error, IW_MALFORMED, "The image could not be decoded.");
	return IW_OK;
}

iw_status iw_wic_decode(iw_view_u8 bytes, iw_progress progress, iw_image* image, iw_error* error)
{
	iw_com_scope com;
	iw_wic_session s;
	UINT width = 0, height = 0, y;
	uint32_t orientation = 1;
	iw_page page;
	iw_status status;

	memset(&s, 0, sizeof s);
	if (bytes.len == 0)
		return iw_wic_fail(error, IW_MALFORMED, "The encoded image is empty or exceeds the input limit.");
	if (bytes.len > IW_WIC_INPUT_LIMIT)
		return iw_wic_fail(error, IW_RESOURCE_LIMIT, "The encoded image is empty or exceeds the input limit.");
	if (!iw_com_enter(&com)) return iw_wic_fail(error, IW_FAILED, "COM initialization failed.");

	status = iw_wic_open(&s, bytes, &width, &height, &orientation, error);
	if (status == IW_OK)
		status = iw_page_alloc(&image->arena, IW_PF_32_ALPHA, 0, 0, (int32_t)width, (int32_t)height, &page);
	if (status == IW_OK)
	{
		/* WIC writes rows top-down at increasing addresses, and a page's rows run the other way, so each row is copied
		   into its own place in the page: the rectangle is one row, and the stride is the page's. */
		for (y = 0; y < height && status == IW_OK; ++y)
		{
			WICRect rect;

			if (iw_progress_cancelled(&progress))
			{
				status = iw_wic_fail(error, IW_CANCELLED, "Image decoding was cancelled.");
				break;
			}
			rect.X = 0;
			rect.Y = (INT)y;
			rect.Width = (INT)width;
			rect.Height = 1;
			if (FAILED(IWICBitmapSource_CopyPixels((IWICBitmapSource*)s.converter, &rect, page.stride, page.stride,
			                                       iw_page_row(&page, (int32_t)y))))
				status = iw_wic_fail(error, IW_MALFORMED, "The image could not be decoded.");
			else if (y % IW_WIC_PROGRESS_ROWS == 0) iw_progress_report(&progress, y, height);
		}
	}
	if (status == IW_OK)
	{
		status = iw_image_append_page(image, &page);
		if (status == IW_OK)
		{
			image->width = (int32_t)width;
			image->height = (int32_t)height;
			image->original_width = (int32_t)width;
			image->original_height = (int32_t)height;
			image->original_format = IW_PF_32_ALPHA;
			image->orientation = orientation;
			iw_progress_report(&progress, height, height);
		}
	}
	iw_wic_release(&s);
	iw_com_leave(&com);
	return status;
}

/* The extension names WIC reads, lower case and without the dot, sorted and unique. They are collected into static storage
   once: the process keeps them for good, so nothing is allocated for them. */
static INIT_ONCE iw_wic_once = INIT_ONCE_STATIC_INIT;
static wchar_t iw_wic_names[IW_WIC_NAMES][IW_WIC_NAME_CHARS];
static size_t iw_wic_count;
static wchar_t iw_wic_text[IW_WIC_TEXT_CHARS];
static size_t iw_wic_text_len;

static void iw_wic_add_name(const wchar_t* name, size_t len)
{
	wchar_t text[IW_WIC_NAME_CHARS];
	size_t i;

	if (len == 0 || len >= IW_WIC_NAME_CHARS || iw_wic_count == IW_WIC_NAMES) return;
	memset(text, 0, sizeof text);
	memcpy(text, name, len * sizeof(wchar_t));
	for (i = 0; i < iw_wic_count; ++i)
	{
		if (wcscmp(iw_wic_names[i], text) == 0) return;
	}
	memcpy(iw_wic_names[iw_wic_count], text, sizeof text);
	++iw_wic_count;
}

/* One codec's extension text, as GetFileExtensions gives it: names separated by commas or semicolons, each with a "*.", "*" or "."
   before it that is dropped, spaces dropped, and the text ended by the first NUL. A name too long for its slot is dropped whole. */
static void iw_wic_add_codec_extensions(const wchar_t* text, size_t length)
{
	wchar_t token[IW_WIC_NAME_CHARS];
	size_t n = 0;
	bool overflow = false;
	size_t i;

	for (i = 0; i <= length; ++i)
	{
		const wchar_t c = i < length ? text[i] : L'\0';

		if (c == L'\0' || c == L',' || c == L';')
		{
			if (n != 0 && !overflow) iw_wic_add_name(token, n);
			n = 0;
			overflow = false;
			if (c == L'\0') break;
		}
		else if (c != L'*' && !iswspace(c) && !(n == 0 && c == L'.'))
		{
			if (n + 1 >= IW_WIC_NAME_CHARS) overflow = true;
			else token[n++] = (wchar_t)towlower(c);
		}
	}
}

static void iw_wic_sort_names(void)
{
	size_t i, j;
	wchar_t swap[IW_WIC_NAME_CHARS];

	for (i = 1; i < iw_wic_count; ++i)
	{
		for (j = i; j > 0 && wcscmp(iw_wic_names[j - 1], iw_wic_names[j]) > 0; --j)
		{
			memcpy(swap, iw_wic_names[j - 1], sizeof swap);
			memcpy(iw_wic_names[j - 1], iw_wic_names[j], sizeof swap);
			memcpy(iw_wic_names[j], swap, sizeof swap);
		}
	}
}

static void iw_wic_join_names(void)
{
	size_t i, k;

	iw_wic_text_len = 0;
	for (i = 0; i < iw_wic_count; ++i)
	{
		const size_t len = wcslen(iw_wic_names[i]);

		if (i != 0 && iw_wic_text_len + 1 < IW_WIC_TEXT_CHARS) iw_wic_text[iw_wic_text_len++] = L',';
		for (k = 0; k < len && iw_wic_text_len + 1 < IW_WIC_TEXT_CHARS; ++k)
			iw_wic_text[iw_wic_text_len++] = iw_wic_names[i][k];
	}
	iw_wic_text[iw_wic_text_len] = L'\0';
}

/* Reads the installed decoders' extensions once, on the first call, as libdesktop's installed_image_extensions does. */
static BOOL CALLBACK iw_wic_build(PINIT_ONCE once, PVOID parameter, PVOID* context)
{
	iw_com_scope com;
	IWICImagingFactory* factory = NULL;
	IEnumUnknown* enumerator = NULL;
	IUnknown* component = NULL;

	(void)once;
	(void)parameter;
	(void)context;
	iw_wic_count = 0;
	if (iw_com_enter(&com))
	{
		if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
		                               (void**)&factory)) &&
		    factory != NULL)
		{
			if (SUCCEEDED(IWICImagingFactory_CreateComponentEnumerator(factory, WICDecoder,
			                                                           WICComponentEnumerateDefault, &enumerator)) &&
			    enumerator != NULL)
			{
				while (IEnumUnknown_Next(enumerator, 1, &component, NULL) == S_OK)
				{
					IWICBitmapCodecInfo* codec = NULL;

					if (component != NULL &&
					    SUCCEEDED(IUnknown_QueryInterface(component, &IID_IWICBitmapCodecInfo, (void**)&codec)) &&
					    codec != NULL)
					{
						UINT length = 0;

						if (SUCCEEDED(IWICBitmapCodecInfo_GetFileExtensions(codec, 0, NULL, &length)) && length > 1 &&
						    length <= IW_WIC_CODEC_CHARS)
						{
							wchar_t buffer[IW_WIC_CODEC_CHARS];
							UINT actual = length;

							if (SUCCEEDED(IWICBitmapCodecInfo_GetFileExtensions(codec, length, buffer, &actual)))
								iw_wic_add_codec_extensions(buffer, actual);
						}
						IWICBitmapCodecInfo_Release(codec);
					}
					if (component != NULL) IUnknown_Release(component);
					component = NULL;
				}
				IEnumUnknown_Release(enumerator);
			}
			IWICImagingFactory_Release(factory);
		}
		iw_com_leave(&com);
	}
	iw_wic_sort_names();
	iw_wic_join_names();
	return TRUE;
}

iw_wstring iw_wic_extension_list(void)
{
	if (!InitOnceExecuteOnce(&iw_wic_once, iw_wic_build, NULL, NULL)) return iw_wstring_make(NULL, 0);
	return iw_wstring_make(iw_wic_text, iw_wic_text_len);
}
