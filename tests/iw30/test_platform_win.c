// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Windows-specific test helpers (TestSystemWin32.h): WIC photo fixtures, stored filename lookup,
// Media Foundation import check, message-loop UI pump, and unavailable-backend injection.

#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

#include "test_fixtures.h"

#include "app_theme.h"
#include "app_tools.h"
#include "av_format.h"
#include "av_host.h"
#include "iw3_async.h"
#include "libdesktop/text/utf.h"

#include <stdio.h>
#include <string.h>

static int utf8_to_wide(dd_string utf8, wchar_t* out, int cap)
{
	if (utf8.len == 0 || utf8.p == NULL)
	{
		if (cap > 0)
		{
			out[0] = L'\0';
		}
		return 0;
	}
	const int n = MultiByteToWideChar(CP_UTF8, 0, (const char*)utf8.p, (int)utf8.len, out, cap - 1);
	if (n >= 0)
	{
		out[n] = L'\0';
	}
	return n;
}

static dd_string wide_to_utf8(const wchar_t* wide, dd_slice_u8 out)
{
	if (wide == NULL || wide[0] == L'\0' || out.p == NULL || out.len == 0)
	{
		return iw3_string_empty();
	}
	const int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, (char*)out.p, (int)out.len, NULL, NULL);
	if (n <= 1)
	{
		return iw3_string_empty();
	}
	return dd_string_make(out.p, (size_t)(n - 1));
}

dd_string iw3_test_fixture_path(const char* windows_path, dd_slice_u8 out)
{
	return iw3_text_copy(out, iw3_cs(windows_path != NULL ? windows_path : ""));
}

dd_string iw3_test_stored_name(dd_string path, dd_slice_u8 out)
{
	wchar_t wpath[MAX_PATH];
	if (utf8_to_wide(path, wpath, MAX_PATH) <= 0)
	{
		return iw3_string_empty();
	}
	WIN32_FIND_DATAW found;
	memset(&found, 0, sizeof found);
	HANDLE handle = FindFirstFileW(wpath, &found);
	if (handle == INVALID_HANDLE_VALUE)
	{
		return iw3_string_empty();
	}
	FindClose(handle);
	return wide_to_utf8(found.cFileName, out);
}

bool iw3_test_names_ignore_case(void)
{
	return true;
}

bool iw3_test_held_files_are_exclusive(void)
{
	return true;
}

dd_string iw3_test_program_fixture(const char* windows_name, dd_slice_u8 out)
{
	return iw3_text_copy(out, iw3_cs(windows_name != NULL ? windows_name : ""));
}

void iw3_test_check_program_names(dd_test* t)
{
	const iw3_tool_declaration decl = {.exe = iw3_cs("run.cmd"), .invoke = iw3_cs("{exe-path} {item-path}")};
	iw3_check(t, !iw3_tools_declaration_usable(&decl), "a Windows tool is an .exe image, never a script");
}

bool iw3_test_write_exif_jpeg(dd_string path)
{
	wchar_t wpath[MAX_PATH];
	if (utf8_to_wide(path, wpath, MAX_PATH) <= 0)
	{
		return false;
	}
	IWICImagingFactory* factory = NULL;
	IWICStream* stream = NULL;
	IWICBitmapEncoder* encoder = NULL;
	IWICBitmapFrameEncode* frame = NULL;
	IPropertyBag2* properties = NULL;
	IWICMetadataQueryWriter* writer = NULL;
	bool written = false;
	WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
	uint8_t pixels[8 * 8 * 3];
	memset(pixels, 0x80, sizeof pixels);
	const HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

	if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
	                               (void**)&factory)) &&
	    SUCCEEDED(IWICImagingFactory_CreateStream(factory, &stream)) &&
	    SUCCEEDED(IWICStream_InitializeFromFilename(stream, wpath, GENERIC_WRITE)) &&
	    SUCCEEDED(IWICImagingFactory_CreateEncoder(factory, &GUID_ContainerFormatJpeg, NULL, &encoder)) &&
	    SUCCEEDED(IWICBitmapEncoder_Initialize(encoder, (IStream*)stream, WICBitmapEncoderNoCache)) &&
	    SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(encoder, &frame, &properties)) &&
	    SUCCEEDED(IWICBitmapFrameEncode_Initialize(frame, properties)) &&
	    SUCCEEDED(IWICBitmapFrameEncode_SetSize(frame, 8, 8)) &&
	    SUCCEEDED(IWICBitmapFrameEncode_SetPixelFormat(frame, &format)) &&
	    IsEqualGUID(&format, &GUID_WICPixelFormat24bppBGR) &&
	    SUCCEEDED(IWICBitmapFrameEncode_GetMetadataQueryWriter(frame, &writer)))
	{
		PROPVARIANT v1;
		PROPVARIANT v2;
		PROPVARIANT v3;
		memset(&v1, 0, sizeof v1);
		memset(&v2, 0, sizeof v2);
		memset(&v3, 0, sizeof v3);
		v1.vt = VT_LPSTR;
		v1.pszVal = "TestCam";
		v2.vt = VT_LPSTR;
		v2.pszVal = "QA-9000  ";
		v3.vt = VT_LPSTR;
		v3.pszVal = "2025:07:14 10:20:30";
		if (SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, L"/app1/ifd/{ushort=271}", &v1)) &&
		    SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, L"/app1/ifd/{ushort=272}", &v2)) &&
		    SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, L"/app1/ifd/exif/{ushort=36867}", &v3)) &&
		    SUCCEEDED(IWICBitmapFrameEncode_WritePixels(frame, 8, 8 * 3, (UINT)sizeof pixels, pixels)) &&
		    SUCCEEDED(IWICBitmapFrameEncode_Commit(frame)) && SUCCEEDED(IWICBitmapEncoder_Commit(encoder)))
		{
			written = true;
		}
	}

	if (writer != NULL)
	{
		IWICMetadataQueryWriter_Release(writer);
	}
	if (properties != NULL)
	{
		IPropertyBag2_Release(properties);
	}
	if (frame != NULL)
	{
		IWICBitmapFrameEncode_Release(frame);
	}
	if (encoder != NULL)
	{
		IWICBitmapEncoder_Release(encoder);
	}
	if (stream != NULL)
	{
		IWICStream_Release(stream);
	}
	if (factory != NULL)
	{
		IWICImagingFactory_Release(factory);
	}
	if (SUCCEEDED(hr_co))
	{
		CoUninitialize();
	}
	return written;
}

void iw3_test_check_contrast_colours(dd_test* t)
{
	iw3_check(t,
	          iw3_theme_color_for(IW3_LOOK_CONTRAST, IW3_ROLE_HIGHLIGHT) ==
	                  (0xff000000u | (uint32_t)GetSysColor(COLOR_HIGHLIGHT)) &&
	              iw3_theme_color_for(IW3_LOOK_CONTRAST, IW3_ROLE_HIGHLIGHT_TEXT) ==
	                  (0xff000000u | (uint32_t)GetSysColor(COLOR_HIGHLIGHTTEXT)),
	          "contrast themes retain the Windows selection colours instead of application colours");
}

bool iw3_test_photo_writer_available(void)
{
	return true;
}

dd_string iw3_test_system_profile(const char* name, dd_slice_u8 out)
{
	wchar_t folder[MAX_PATH];
	const UINT len = GetSystemDirectoryW(folder, MAX_PATH);
	if (len == 0 || len >= MAX_PATH || name == NULL)
	{
		return iw3_string_empty();
	}
	wchar_t wname[MAX_PATH];
	if (utf8_to_wide(iw3_cs(name), wname, MAX_PATH) <= 0)
	{
		return iw3_string_empty();
	}
	wchar_t full[MAX_PATH];
	(void)_snwprintf_s(full, MAX_PATH, _TRUNCATE, L"%s\\spool\\drivers\\color\\%s", folder, wname);
	const DWORD attr = GetFileAttributesW(full);
	if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0)
	{
		return iw3_string_empty();
	}
	return wide_to_utf8(full, out);
}

bool iw3_test_write_photo(dd_string path, const iw3_image* stored, const iw3_test_photo* photo)
{
	if (stored == NULL || photo == NULL)
	{
		return false;
	}
	wchar_t wpath[MAX_PATH];
	if (utf8_to_wide(path, wpath, MAX_PATH) <= 0)
	{
		return false;
	}
	const GUID* container = &GUID_ContainerFormatJpeg;
	if (photo->container == IW3_TEST_CONTAINER_PNG)
	{
		container = &GUID_ContainerFormatPng;
	}
	else if (photo->container == IW3_TEST_CONTAINER_TIFF)
	{
		container = &GUID_ContainerFormatTiff;
	}

	IWICImagingFactory* factory = NULL;
	IWICBitmap* bitmap = NULL;
	IWICStream* stream = NULL;
	IWICBitmapEncoder* encoder = NULL;
	IWICBitmapFrameEncode* frame = NULL;
	IPropertyBag2* properties = NULL;
	IWICMetadataQueryWriter* writer = NULL;
	IWICColorContext* profile = NULL;

	const UINT w = (UINT)stored->pixels.width;
	const UINT h = (UINT)stored->pixels.height;
	const UINT stride = (UINT)stored->pixels.stride;
	const HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	bool written =
		SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
	                               (void**)&factory)) &&
		SUCCEEDED(IWICImagingFactory_CreateBitmapFromMemory(factory, w, h, &GUID_WICPixelFormat32bppBGRA, stride,
	                                                        stride * h, (BYTE*)stored->pixels.pixels, &bitmap)) &&
		SUCCEEDED(IWICImagingFactory_CreateStream(factory, &stream)) &&
		SUCCEEDED(IWICStream_InitializeFromFilename(stream, wpath, GENERIC_WRITE)) &&
		SUCCEEDED(IWICImagingFactory_CreateEncoder(factory, container, NULL, &encoder)) &&
		SUCCEEDED(IWICBitmapEncoder_Initialize(encoder, (IStream*)stream, WICBitmapEncoderNoCache)) &&
		SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(encoder, &frame, &properties)) &&
		SUCCEEDED(IWICBitmapFrameEncode_Initialize(frame, properties)) &&
		SUCCEEDED(IWICBitmapFrameEncode_SetSize(frame, w, h));

	const bool jpeg = photo->container == IW3_TEST_CONTAINER_JPEG;
	WICPixelFormatGUID format =
		photo->cmyk ? GUID_WICPixelFormat32bppCMYK : (jpeg ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA);
	written = written && SUCCEEDED(IWICBitmapFrameEncode_SetPixelFormat(frame, &format));

	if (written && photo->profile.len > 0)
	{
		wchar_t wprof[MAX_PATH];
		written = utf8_to_wide(photo->profile, wprof, MAX_PATH) > 0 &&
		          SUCCEEDED(IWICImagingFactory_CreateColorContext(factory, &profile)) &&
		          SUCCEEDED(IWICColorContext_InitializeFromFilename(profile, wprof)) &&
		          SUCCEEDED(IWICBitmapFrameEncode_SetColorContexts(frame, 1, &profile));
	}
	if (written && (photo->orientation != 0 || photo->camera || photo->png_text != NULL))
	{
		written = SUCCEEDED(IWICBitmapFrameEncode_GetMetadataQueryWriter(frame, &writer));
	}

	const wchar_t* ifd = jpeg ? L"/app1/ifd" : L"/ifd";
	if (written && photo->orientation != 0)
	{
		wchar_t q[128];
		(void)_snwprintf_s(q, 128, _TRUNCATE, L"%s/{ushort=274}", ifd);
		PROPVARIANT pv;
		memset(&pv, 0, sizeof pv);
		pv.vt = VT_UI2;
		pv.uiVal = (USHORT)photo->orientation;
		written = SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, q, &pv));
	}
	if (written && photo->camera)
	{
		const dd_view_u8 mn = iw3_test_maker_note();
		wchar_t q[128];
		PROPVARIANT pv;
		memset(&pv, 0, sizeof pv);

		pv.vt = VT_LPSTR;
		pv.pszVal = "TestCam";
		(void)_snwprintf_s(q, 128, _TRUNCATE, L"%s/{ushort=271}", ifd);
		written = written && SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, q, &pv));

		pv.pszVal = "QA-9000";
		(void)_snwprintf_s(q, 128, _TRUNCATE, L"%s/{ushort=272}", ifd);
		written = written && SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, q, &pv));

		pv.pszVal = "2025:07:14 10:20:30";
		(void)_snwprintf_s(q, 128, _TRUNCATE, L"%s/exif/{ushort=36867}", ifd);
		written = written && SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, q, &pv));

		pv.pszVal = "N";
		(void)_snwprintf_s(q, 128, _TRUNCATE, L"%s/gps/{ushort=1}", ifd);
		written = written && SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, q, &pv));

		PROPVARIANT note;
		memset(&note, 0, sizeof note);
		note.vt = VT_BLOB;
		note.blob.cbSize = (ULONG)mn.len;
		note.blob.pBlobData = (BYTE*)mn.p;
		(void)_snwprintf_s(q, 128, _TRUNCATE, L"%s/exif/{ushort=37500}", ifd);
		written = written && SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, q, &note));

		PROPVARIANT dim;
		memset(&dim, 0, sizeof dim);
		dim.vt = VT_UI2;
		dim.uiVal = (USHORT)w;
		(void)_snwprintf_s(q, 128, _TRUNCATE, L"%s/exif/{ushort=40962}", ifd);
		written = written && SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, q, &dim));

		dim.uiVal = (USHORT)h;
		(void)_snwprintf_s(q, 128, _TRUNCATE, L"%s/exif/{ushort=40963}", ifd);
		written = written && SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, q, &dim));

		if (written && photo->orientation != 0)
		{
			wchar_t xmp_val[16];
			(void)_snwprintf_s(xmp_val, 16, _TRUNCATE, L"%d", (int)photo->orientation);
			PROPVARIANT xmp;
			memset(&xmp, 0, sizeof xmp);
			xmp.vt = VT_LPWSTR;
			xmp.pwszVal = xmp_val;
			written = SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(
				writer, jpeg ? L"/xmp/tiff:Orientation" : L"/ifd/xmp/tiff:Orientation", &xmp));
		}
	}
	if (written && photo->png_text != NULL)
	{
		PROPVARIANT pv;
		memset(&pv, 0, sizeof pv);
		pv.vt = VT_LPSTR;
		pv.pszVal = (char*)photo->png_text;
		written = SUCCEEDED(IWICMetadataQueryWriter_SetMetadataByName(writer, L"/tEXt/{str=Author}", &pv));
	}
	written = written && SUCCEEDED(IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource*)bitmap, NULL)) &&
	          SUCCEEDED(IWICBitmapFrameEncode_Commit(frame)) && SUCCEEDED(IWICBitmapEncoder_Commit(encoder));

	if (profile != NULL)
	{
		IWICColorContext_Release(profile);
	}
	if (writer != NULL)
	{
		IWICMetadataQueryWriter_Release(writer);
	}
	if (properties != NULL)
	{
		IPropertyBag2_Release(properties);
	}
	if (frame != NULL)
	{
		IWICBitmapFrameEncode_Release(frame);
	}
	if (encoder != NULL)
	{
		IWICBitmapEncoder_Release(encoder);
	}
	if (stream != NULL)
	{
		IWICStream_Release(stream);
	}
	if (bitmap != NULL)
	{
		IWICBitmap_Release(bitmap);
	}
	if (factory != NULL)
	{
		IWICImagingFactory_Release(factory);
	}
	if (SUCCEEDED(hr_co))
	{
		CoUninitialize();
	}
	return written;
}

dd_string iw3_test_property_text(dd_string path, const char* query, dd_slice_u8 out)
{
	wchar_t wpath[MAX_PATH];
	wchar_t wquery[256];
	if (utf8_to_wide(path, wpath, MAX_PATH) <= 0 || utf8_to_wide(iw3_cs(query), wquery, 256) <= 0)
	{
		return iw3_string_empty();
	}
	IWICImagingFactory* factory = NULL;
	IWICBitmapDecoder* decoder = NULL;
	IWICBitmapFrameDecode* frame = NULL;
	IWICMetadataQueryReader* reader = NULL;
	PROPVARIANT value;
	PropVariantInit(&value);
	dd_string result = iw3_string_empty();
	const HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

	if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
	                               (void**)&factory)) &&
	    SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(factory, wpath, NULL, GENERIC_READ,
	                                                           WICDecodeMetadataCacheOnDemand, &decoder)) &&
	    SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame)) &&
	    SUCCEEDED(IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &reader)) &&
	    SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(reader, wquery, &value)))
	{
		if (value.vt == VT_UI2)
		{
			char buf[32];
			const int n = snprintf(buf, sizeof buf, "%u", (unsigned int)value.uiVal);
			if (n > 0)
			{
				result = iw3_text_copy(out, dd_string_make((const uint8_t*)buf, (size_t)n));
			}
		}
		else if (value.vt == VT_UI4)
		{
			char buf[32];
			const int n = snprintf(buf, sizeof buf, "%lu", (unsigned long)value.ulVal);
			if (n > 0)
			{
				result = iw3_text_copy(out, dd_string_make((const uint8_t*)buf, (size_t)n));
			}
		}
		else if (value.vt == VT_LPWSTR && value.pwszVal != NULL)
		{
			result = wide_to_utf8(value.pwszVal, out);
		}
		else if (value.vt == VT_LPSTR && value.pszVal != NULL)
		{
			result = iw3_text_copy(out, iw3_cs(value.pszVal));
		}
		else if (value.vt == VT_BLOB)
		{
			result = iw3_test_hex(dd_view_of(value.blob.pBlobData, value.blob.cbSize), out);
		}
		else
		{
			result = iw3_text_copy(out, iw3_cs("(present)"));
		}
	}

	PropVariantClear(&value);
	if (reader != NULL)
	{
		IWICMetadataQueryReader_Release(reader);
	}
	if (frame != NULL)
	{
		IWICBitmapFrameDecode_Release(frame);
	}
	if (decoder != NULL)
	{
		IWICBitmapDecoder_Release(decoder);
	}
	if (factory != NULL)
	{
		IWICImagingFactory_Release(factory);
	}
	if (SUCCEEDED(hr_co))
	{
		CoUninitialize();
	}
	return result;
}

void iw3_test_profile_spaces(dd_string path, iw3_array* out_spaces)
{
	iw3_array_clear(out_spaces);
	wchar_t wpath[MAX_PATH];
	if (utf8_to_wide(path, wpath, MAX_PATH) <= 0)
	{
		return;
	}
	IWICImagingFactory* factory = NULL;
	IWICBitmapDecoder* decoder = NULL;
	IWICBitmapFrameDecode* frame = NULL;
	UINT count = 0;
	const HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

	if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
	                               (void**)&factory)) &&
	    SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(factory, wpath, NULL, GENERIC_READ,
	                                                           WICDecodeMetadataCacheOnDemand, &decoder)) &&
	    SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame)) &&
	    SUCCEEDED(IWICBitmapFrameDecode_GetColorContexts(frame, 0, NULL, &count)) && count > 0 && count < 16)
	{
		IWICColorContext* contexts[16] = {0};
		bool created = true;
		for (UINT i = 0; i < count; ++i)
		{
			created = created && SUCCEEDED(IWICImagingFactory_CreateColorContext(factory, &contexts[i]));
		}
		if (created && SUCCEEDED(IWICBitmapFrameDecode_GetColorContexts(frame, count, contexts, &count)))
		{
			for (UINT i = 0; i < count; ++i)
			{
				WICColorContextType type = WICColorContextUninitialized;
				UINT size = 0;
				if (FAILED(IWICColorContext_GetType(contexts[i], &type)) || type != WICColorContextProfile ||
				    FAILED(IWICColorContext_GetProfileBytes(contexts[i], 0, NULL, &size)) || size < 20)
				{
					continue;
				}
				uint8_t* buf = (uint8_t*)dd_alloc(iw3_alloc(), size);
				if (buf != NULL)
				{
					if (SUCCEEDED(IWICColorContext_GetProfileBytes(contexts[i], size, buf, &size)))
					{
						dd_string* slot = iw3_array_push(out_spaces);
						if (slot != NULL)
						{
							*slot = iw3_intern(dd_string_make(buf + 16, 4));
						}
					}
					dd_free(iw3_alloc(), buf, size);
				}
			}
		}
		for (UINT i = 0; i < 16; ++i)
		{
			if (contexts[i] != NULL)
			{
				IWICColorContext_Release(contexts[i]);
			}
		}
	}

	if (frame != NULL)
	{
		IWICBitmapFrameDecode_Release(frame);
	}
	if (decoder != NULL)
	{
		IWICBitmapDecoder_Release(decoder);
	}
	if (factory != NULL)
	{
		IWICImagingFactory_Release(factory);
	}
	if (SUCCEEDED(hr_co))
	{
		CoUninitialize();
	}
}

static bool has_no_normal_media_imports(void)
{
	const uint8_t* image = (const uint8_t*)GetModuleHandleW(NULL);
	if (image == NULL)
	{
		return false;
	}
	const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)image;
	if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0)
	{
		return false;
	}
	const IMAGE_NT_HEADERS* header = (const IMAGE_NT_HEADERS*)(image + dos->e_lfanew);
	if (header->Signature != IMAGE_NT_SIGNATURE || header->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR_MAGIC)
	{
		return false;
	}
	const DWORD size = header->OptionalHeader.SizeOfImage;
	const IMAGE_DATA_DIRECTORY dir = header->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (dir.VirtualAddress == 0)
	{
		return true;
	}
	if (dir.VirtualAddress >= size || dir.Size > size - dir.VirtualAddress)
	{
		return false;
	}
	const IMAGE_IMPORT_DESCRIPTOR* imports = (const IMAGE_IMPORT_DESCRIPTOR*)(image + dir.VirtualAddress);
	const size_t count = dir.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR);
	for (size_t i = 0; i < count; ++i)
	{
		const DWORD name_rva = imports[i].Name;
		if (name_rva == 0)
		{
			return true;
		}
		if (name_rva >= size)
		{
			return false;
		}
		const char* name = (const char*)(image + name_rva);
		if (memchr(name, '\0', size - name_rva) == NULL)
		{
			return false;
		}
		static const char* const optional_dlls[4] = {"mfplat.dll", "mfreadwrite.dll", "mfplay.dll", "mf.dll"};
		for (size_t d = 0; d < 4; ++d)
		{
			if (_stricmp(name, optional_dlls[d]) == 0)
			{
				return false;
			}
		}
	}
	return false;
}

void iw3_test_check_media_imports(dd_test* t)
{
	iw3_check(t, has_no_normal_media_imports(),
	          "the executable has no normal imports from optional Windows Media Foundation DLLs");
}

bool iw3_test_wait_until(iw3_test_ready_fn* ready, void* ctx, uint32_t timeout_ms)
{
	const ULONGLONG end = GetTickCount64() + (ULONGLONG)timeout_ms;
	do
	{
		MSG message;
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
		{
			if (message.message == WM_QUIT)
			{
				PostQuitMessage((int)message.wParam);
				return false;
			}
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		(void)iw3_async_drain(1024);
		if (ready != NULL && ready(ctx))
		{
			return true;
		}
		Sleep(10);
	} while (GetTickCount64() < end);
	return ready != NULL && ready(ctx);
}

void iw3_test_without_system_media_begin(void)
{
	iw3_av_host_set_unavailable(true);
}

void iw3_test_without_system_media_end(void)
{
	iw3_av_host_set_unavailable(false);
}

void iw3_test_check_unavailable_injection(dd_test* t)
{
	iw3_check(t, !iw3_av_host_available(), "unavailable-backend injection blocks native API acquisition");
	{
		const bool prev = iw3_media_native_scoped_unavailable_begin();
		iw3_check(t, !iw3_av_host_available(), "nested availability overrides remain unavailable");
		iw3_media_native_scoped_unavailable_end(prev);
	}
	iw3_check(t, !iw3_av_host_available(), "nested availability override restores its prior state");
}
