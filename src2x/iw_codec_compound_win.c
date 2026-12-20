/* ImageWalker 2.0, 2.2 and 2.3 in C: the metafile thumbnail of a compound document (iw_codec.h's iw_compound_decode).
   Fenced: the OLE storage and property calls are made from this file alone.

   The route is the legacy's CLoadCompoundDoc over libdesktop's load_compound_preview (platform/win/compound_preview.cpp).
   The bytes are copied into a memory storage, the summary information's thumbnail is read, and the packed clipboard
   metafile in it, after its twelve-byte header, is played by iw_metafile_decode: the playback a metafile file gets. An
   EMF keeps the size its frame and device give, unclamped, as libdesktop states it. */

#define COBJMACROS

#include "iw_codec.h"

#include <limits.h>
#include <objbase.h>
#include <propidl.h>
#include <string.h>

/* The thumbnail's packed header (8 bytes) and its 32-bit length come before the metafile. */
#define IW_COMPOUND_METAFILE_OFFSET 12
#define IW_COMPOUND_PIXEL_LIMIT (UINT64_C(1) << 28)
#define IW_COMPOUND_EMF_DEFAULT 640
#define IW_COMPOUND_EMF_DEFAULT_HEIGHT 480

static iw_status iw_compound_fail(iw_error* error, iw_status status, const char* text)
{
	iw_error_set(error, status, text);
	return status;
}

/* "<operation> failed (0x........)." for an HRESULT, as libdesktop's hresult_diagnostic words it. */
static iw_status iw_compound_fail_hr(iw_error* error, iw_status status, const char* operation, HRESULT hr)
{
	static const char hex[] = "0123456789abcdef";
	char text[sizeof error->text];
	iw_string_buf b = iw_string_buf_make(iw_slice_u8_make((uint8_t*)text, sizeof text));
	const uint32_t value = (uint32_t)hr;
	int shift;

	iw_string_buf_add(&b, iw_string_cstr(operation));
	iw_string_buf_add(&b, IW_STR(" failed (0x"));
	for (shift = 28; shift >= 0; shift -= 4)
		iw_string_buf_add(&b, iw_string_make((const uint8_t*)&hex[(value >> shift) & 0xFu], 1));
	iw_string_buf_add(&b, IW_STR(")."));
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

/* The storage and its summary information, held until the metafile has been played. The thumbnail's bytes stay in value
   until iw_compound_release clears it. */
typedef struct iw_compound_storage
{
	HGLOBAL memory;
	ILockBytes* lock_bytes;
	IStorage* storage;
	IPropertySetStorage* sets;
	IPropertyStorage* properties;
	PROPVARIANT value;
} iw_compound_storage;

static void iw_compound_release(iw_compound_storage* c)
{
	PropVariantClear(&c->value);
	if (c->properties != NULL) IPropertyStorage_Release(c->properties);
	if (c->sets != NULL) IPropertySetStorage_Release(c->sets);
	if (c->storage != NULL) IStorage_Release(c->storage);
	if (c->lock_bytes != NULL) ILockBytes_Release(c->lock_bytes);
	if (c->memory != NULL) GlobalFree(c->memory);
	memset(c, 0, sizeof *c);
}

/* Copies the bytes into a memory storage and reads the summary information's thumbnail into c->value. The metafile is
   the view that follows the thumbnail's header, valid until c is released. */
static iw_status iw_compound_open(iw_compound_storage* c, iw_view_u8 bytes, iw_error* error)
{
	void* locked;
	HRESULT hr;
	PROPSPEC spec;
	CLIPDATA* clip;

	memset(c, 0, sizeof *c);
	PropVariantInit(&c->value);
	c->memory = GlobalAlloc(GMEM_MOVEABLE, bytes.len);
	if (c->memory == NULL)
		return iw_compound_fail(error, IW_RESOURCE_LIMIT, "The compound document input could not be allocated.");
	locked = GlobalLock(c->memory);
	if (locked == NULL) return iw_compound_fail(error, IW_FAILED, "The compound document input could not be locked.");
	memcpy(locked, bytes.p, bytes.len);
	GlobalUnlock(c->memory);

	hr = CreateILockBytesOnHGlobal(c->memory, TRUE, &c->lock_bytes);
	if (FAILED(hr)) return iw_compound_fail_hr(error, IW_FAILED, "CreateILockBytesOnHGlobal", hr);
	c->memory = NULL; /* the lock bytes frees it when they are released */

	hr = StgOpenStorageOnILockBytes(c->lock_bytes, NULL, STGM_DIRECT | STGM_READ | STGM_SHARE_EXCLUSIVE, NULL, 0,
	                                &c->storage);
	if (FAILED(hr)) return iw_compound_fail_hr(error, IW_MALFORMED, "StgOpenStorageOnILockBytes", hr);

	hr = IUnknown_QueryInterface((IUnknown*)c->storage, &IID_IPropertySetStorage, (void**)&c->sets);
	if (FAILED(hr)) return iw_compound_fail_hr(error, IW_MALFORMED, "IStorage::QueryInterface", hr);

	hr = IPropertySetStorage_Open(c->sets, &FMTID_SummaryInformation, STGM_READ | STGM_SHARE_EXCLUSIVE, &c->properties);
	if (FAILED(hr)) return iw_compound_fail_hr(error, IW_MALFORMED, "IPropertySetStorage::Open", hr);

	memset(&spec, 0, sizeof spec);
	spec.ulKind = PRSPEC_PROPID;
	spec.propid = PIDSI_THUMBNAIL;
	hr = IPropertyStorage_ReadMultiple(c->properties, 1, &spec, &c->value);
	if (FAILED(hr)) return iw_compound_fail_hr(error, IW_MALFORMED, "IPropertyStorage::ReadMultiple", hr);

	clip = c->value.vt == VT_CF ? c->value.pclipdata : NULL;
	if (clip == NULL || clip->cbSize < sizeof clip->ulClipFmt)
		return iw_compound_fail(error, IW_MALFORMED, "The compound document has no metafile thumbnail.");
	if (clip->pClipData == NULL || clip->cbSize - sizeof clip->ulClipFmt <= IW_COMPOUND_METAFILE_OFFSET)
		return iw_compound_fail(error, IW_MALFORMED, "The compound document thumbnail is incomplete.");
	return IW_OK;
}

/* The metafile in the thumbnail: the bytes after the header, as the clip data holds them. */
static iw_view_u8 iw_compound_metafile(const iw_compound_storage* c)
{
	const CLIPDATA* clip = c->value.pclipdata;
	const size_t total = (size_t)(clip->cbSize - sizeof clip->ulClipFmt);

	return iw_view_u8_make(clip->pClipData + IW_COMPOUND_METAFILE_OFFSET, total - IW_COMPOUND_METAFILE_OFFSET);
}

/* libdesktop's mul_div_positive: value * multiplier / divisor rounded half up, false when a factor is not positive. */
static bool iw_compound_mul_div(int64_t value, int64_t multiplier, int64_t divisor, int64_t* result)
{
	int64_t product, quotient;

	if (value <= 0 || multiplier <= 0 || divisor <= 0 || value > INT64_MAX / multiplier) return false;
	product = value * multiplier;
	quotient = product / divisor;
	if (product % divisor >= divisor / 2 + divisor % 2) ++quotient;
	*result = quotient;
	return quotient > 0;
}

/* The size libdesktop's describe_emf states for an EMF: its frame at its device size, through its millimetres, or 640 by
   480 when those are not all positive. Returns false when the bytes are not an EMF. */
static bool iw_compound_emf_size(iw_view_u8 metafile, int64_t* width, int64_t* height)
{
	ENHMETAHEADER header;
	int64_t frame_width, frame_height, computed;

	if (metafile.len < sizeof header) return false;
	memcpy(&header, metafile.p, sizeof header);
	if (header.dSignature != ENHMETA_SIGNATURE) return false;

	*width = IW_COMPOUND_EMF_DEFAULT;
	*height = IW_COMPOUND_EMF_DEFAULT_HEIGHT;
	frame_width = (int64_t)header.rclFrame.right - header.rclFrame.left;
	frame_height = (int64_t)header.rclFrame.bottom - header.rclFrame.top;
	if (frame_width > 0 && frame_height > 0 && header.szlDevice.cx > 0 && header.szlDevice.cy > 0 &&
	    header.szlMillimeters.cx > 0 && header.szlMillimeters.cy > 0)
	{
		if (iw_compound_mul_div(frame_width, header.szlDevice.cx, (int64_t)header.szlMillimeters.cx * 100, &computed))
			*width = computed;
		if (iw_compound_mul_div(frame_height, header.szlDevice.cy, (int64_t)header.szlMillimeters.cy * 100, &computed))
			*height = computed;
	}
	return true;
}

iw_status iw_compound_decode(iw_view_u8 bytes, iw_progress progress, iw_image* image, iw_error* error)
{
	iw_com_scope com;
	iw_compound_storage c;
	iw_view_u8 metafile = iw_view_u8_make(NULL, 0);
	int64_t emf_width = 0, emf_height = 0;
	iw_status status;

	if (bytes.len == 0)
		return iw_compound_fail(error, IW_MALFORMED, "The compound document is empty or exceeds the input limit.");
	if (bytes.len > (size_t)INT_MAX)
		return iw_compound_fail(error, IW_RESOURCE_LIMIT, "The compound document is empty or exceeds the input limit.");
	if (!iw_com_enter(&com)) return iw_compound_fail(error, IW_FAILED, "COM initialization failed.");

	status = iw_compound_open(&c, bytes, error);
	if (status == IW_OK)
	{
		metafile = iw_compound_metafile(&c);
		if (iw_progress_cancelled(&progress))
			status = iw_compound_fail(error, IW_CANCELLED, "Compound preview decoding was cancelled.");
		else if (metafile.len == 0)
			status = iw_compound_fail(error, IW_MALFORMED, "The compound document thumbnail is not a valid metafile.");
		else
		{
			status = iw_metafile_decode(metafile, progress, image, error);
			if (status == IW_MALFORMED || status == IW_FAILED)
				status = iw_compound_fail(error, IW_MALFORMED,
				                          "The compound document thumbnail could not be rasterised.");
		}
	}
	/* The legacy's compound loader states the thumbnail's rendered size; an EMF's stated size replaces it below. */
	if (status == IW_OK)
	{
		image->original_width = image->width;
		image->original_height = image->height;
		image->original_format = IW_PF_32;
	}
	if (status == IW_OK && iw_compound_emf_size(metafile, &emf_width, &emf_height))
	{
		/* libdesktop keeps an EMF's stated size unclamped; the page itself is limited to 2000 pixels a side. */
		image->original_width = emf_width > INT32_MAX ? INT32_MAX : (int32_t)emf_width;
		image->original_height = emf_height > INT32_MAX ? INT32_MAX : (int32_t)emf_height;
	}
	if (status == IW_OK && (uint64_t)image->original_width * (uint64_t)image->original_height > IW_COMPOUND_PIXEL_LIMIT)
		status = iw_compound_fail(error, IW_RESOURCE_LIMIT, "The compound preview exceeds the source pixel limit.");
	if (status == IW_OK) image->orientation = 1;
	iw_compound_release(&c);
	iw_com_leave(&com);
	return status;
}
