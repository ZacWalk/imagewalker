/* ImageWalker 2.0, 2.2 and 2.3 in C: the data object that carries a picture or a selection to the clipboard and to drag and drop,
   and the IEnumFORMATETC it enumerates. The reference is ImagingDataObject.cpp (CImageDataObject) and formatenum.h (the ATL
   CComEnum with the copy policy of FormatEtcCopy). The enumerator follows ATL's Next, Skip, Reset and Clone as they stand in
   atlcom.h: Clone shares the owner's copies and holds the owner alive. */

#define COBJMACROS
#include "iw_codec.h"
#include "iw_shell.h"

#include <string.h>

/* ---- Enumerator --------------------------------------------------------------------------------------------------------- */

typedef struct iw_enum_formatetc
{
	const IEnumFORMATETCVtbl* lpVtbl;
	volatile LONG refs;
	struct iw_enum_formatetc* owner; /* a clone's owner: the enumerator whose copies it shares, held with a reference */
	FORMATETC* begin;
	FORMATETC* end;
	FORMATETC* iter;
	/* An owner's copies follow the struct in the same allocation. */
} iw_enum_formatetc;

/* A FORMATETC copied with its target device copied too, as FormatEtcCopy::copy does. */
static HRESULT copy_formatetc(FORMATETC* destination, const FORMATETC* source)
{
	*destination = *source;
	destination->ptd = NULL;
	if (source->ptd == NULL) return S_OK;
	const DWORD size = source->ptd->tdSize;
	if (size < offsetof(DVTARGETDEVICE, tdData)) return DV_E_DVTARGETDEVICE;
	DVTARGETDEVICE* device = (DVTARGETDEVICE*)CoTaskMemAlloc(size);
	if (device == NULL) return E_OUTOFMEMORY;
	memcpy(device, source->ptd, size);
	destination->ptd = device;
	return S_OK;
}

static void enum_destroy(iw_enum_formatetc* e)
{
	if (e->owner != NULL)
	{
		IEnumFORMATETC_Release((IEnumFORMATETC*)e->owner);
	}
	else
	{
		for (FORMATETC* p = e->begin; p != e->end; ++p) CoTaskMemFree(p->ptd);
	}
	iw_mem_free(e);
}

static HRESULT STDMETHODCALLTYPE enum_QueryInterface(IEnumFORMATETC* self, REFIID riid, void** out)
{
	if (out == NULL) return E_POINTER;
	*out = NULL;
	if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IEnumFORMATETC))
	{
		*out = self;
		IEnumFORMATETC_AddRef(self);
		return S_OK;
	}
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE enum_AddRef(IEnumFORMATETC* self)
{
	return (ULONG)InterlockedIncrement(&((iw_enum_formatetc*)self)->refs);
}

static ULONG STDMETHODCALLTYPE enum_Release(IEnumFORMATETC* self)
{
	iw_enum_formatetc* e = (iw_enum_formatetc*)self;
	const LONG n = InterlockedDecrement(&e->refs);
	if (n == 0) enum_destroy(e);
	return (ULONG)n;
}

static HRESULT STDMETHODCALLTYPE enum_Next(IEnumFORMATETC* self, ULONG celt, FORMATETC* rgelt, ULONG* fetched)
{
	iw_enum_formatetc* e = (iw_enum_formatetc*)self;
	if (fetched != NULL) *fetched = 0;
	if (rgelt == NULL || (celt > 1 && fetched == NULL)) return E_POINTER;
	if (e->begin == NULL || e->end == NULL || e->iter == NULL) return E_FAIL;
	const size_t remaining = (size_t)(e->end - e->iter);
	HRESULT hr = S_OK;
	if (remaining < celt) hr = S_FALSE;
	const size_t n = celt < remaining ? celt : remaining;
	if (fetched != NULL) *fetched = (ULONG)n;
	for (size_t i = 0; i < n; ++i)
	{
		const HRESULT copied = copy_formatetc(&rgelt[i], e->iter);
		if (FAILED(copied))
		{
			for (size_t j = 0; j < i; ++j)
			{
				CoTaskMemFree(rgelt[j].ptd);
				rgelt[j].ptd = NULL;
			}
			if (fetched != NULL) *fetched = 0;
			return copied;
		}
		++e->iter;
	}
	return hr;
}

static HRESULT STDMETHODCALLTYPE enum_Skip(IEnumFORMATETC* self, ULONG celt)
{
	iw_enum_formatetc* e = (iw_enum_formatetc*)self;
	const size_t remaining = (size_t)(e->end - e->iter);
	const size_t skip = celt < remaining ? celt : remaining;
	e->iter += skip;
	return skip == celt ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE enum_Reset(IEnumFORMATETC* self)
{
	iw_enum_formatetc* e = (iw_enum_formatetc*)self;
	e->iter = e->begin;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE enum_Clone(IEnumFORMATETC* self, IEnumFORMATETC** out)
{
	iw_enum_formatetc* e = (iw_enum_formatetc*)self;
	if (out == NULL) return E_POINTER;
	*out = NULL;
	iw_enum_formatetc* c = (iw_enum_formatetc*)iw_mem_alloc(sizeof *c);
	if (c == NULL) return E_OUTOFMEMORY;
	c->lpVtbl = e->lpVtbl;
	c->refs = 1;
	c->owner = e->owner != NULL ? e->owner : e;
	IEnumFORMATETC_AddRef((IEnumFORMATETC*)c->owner);
	c->begin = e->begin;
	c->end = e->end;
	c->iter = e->iter;
	*out = (IEnumFORMATETC*)c;
	return S_OK;
}

static const IEnumFORMATETCVtbl enum_vtbl = {enum_QueryInterface, enum_AddRef, enum_Release, enum_Next,
                                             enum_Skip,           enum_Reset,  enum_Clone};

iw_status iw_enum_formatetc_create(const FORMATETC* formats, size_t count, IEnumFORMATETC** out)
{
	*out = NULL;
	if (count != 0 && formats == NULL) return IW_FAILED;
	size_t items, total;
	if (!iw_mul_size(count, sizeof(FORMATETC), &items) || !iw_add_size(sizeof(iw_enum_formatetc), items, &total))
		return IW_FAILED;
	iw_enum_formatetc* e = (iw_enum_formatetc*)iw_mem_alloc(total);
	if (e == NULL) return IW_FAILED;
	e->lpVtbl = &enum_vtbl;
	e->refs = 1;
	e->owner = NULL;
	e->begin = (FORMATETC*)(e + 1);
	e->end = e->begin + count;
	e->iter = e->begin;
	for (size_t i = 0; i < count; ++i)
	{
		if (FAILED(copy_formatetc(&e->begin[i], &formats[i])))
		{
			enum_destroy(e);
			return IW_FAILED;
		}
	}
	*out = (IEnumFORMATETC*)e;
	return IW_OK;
}

/* ---- The data object ---------------------------------------------------------------------------------------------------- */

typedef struct iw_dataobject
{
	const IDataObjectVtbl* lpVtbl;
	volatile LONG refs;
	IDataObject* shell; /* the shell's data object for a selection, held: the object aggregates it */
	LPITEMIDLIST item;  /* a cached picture's PIDL, held until the picture is loaded */
	bool cached_item;   /* a picture is cached by its path */
	bool has_image;     /* the picture is in image */
	bool move;          /* the object is for a cut */
	bool set_for_move;  /* the object was set for a move or a copy; the preferred drop effect is offered */
	iw_image image;     /* the picture: copied, or loaded from the cached item */
} iw_dataobject;

static UINT preferred_drop_effect(void)
{
	static UINT format = 0;
	if (format == 0) format = RegisterClipboardFormat(CFSTR_PREFERREDDROPEFFECT);
	return format;
}

static void dataobject_destroy(iw_dataobject* d)
{
	if (d->shell != NULL) IDataObject_Release(d->shell);
	if (d->item != NULL) CoTaskMemFree(d->item);
	iw_image_free(&d->image);
	iw_mem_free(d);
}

static HRESULT STDMETHODCALLTYPE dataobject_QueryInterface(IDataObject* self, REFIID riid, void** out)
{
	if (out == NULL) return E_POINTER;
	*out = NULL;
	if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDataObject))
	{
		*out = self;
		IDataObject_AddRef(self);
		return S_OK;
	}
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dataobject_AddRef(IDataObject* self)
{
	return (ULONG)InterlockedIncrement(&((iw_dataobject*)self)->refs);
}

static ULONG STDMETHODCALLTYPE dataobject_Release(IDataObject* self)
{
	iw_dataobject* d = (iw_dataobject*)self;
	const LONG n = InterlockedDecrement(&d->refs);
	if (n == 0) dataobject_destroy(d);
	return (ULONG)n;
}

static bool no_cancel(void* ctx)
{
	(void)ctx;
	return false;
}

static void no_report(void* ctx, uint32_t done, uint32_t total)
{
	(void)ctx;
	(void)done;
	(void)total;
}

/* The cached item is decoded the first time a picture format is asked for: its path, then iw_load_file. */
static bool dataobject_load_cached(iw_dataobject* d)
{
	wchar_t path[MAX_PATH];
	path[0] = 0;
	if (!SHGetPathFromIDListW(d->item, path)) return false;

	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	iw_image loaded;
	iw_image_init(&loaded);
	iw_error error;
	memset(&error, 0, sizeof error);
	const iw_progress progress = {NULL, no_cancel, no_report};
	const iw_status status = iw_load_file(iw_wstring_cstr(path), &scratch, progress, &loaded, &error);
	iw_arena_free(&scratch);
	if (status != IW_OK)
	{
		iw_image_free(&loaded);
		return false;
	}
	iw_image_free(&d->image);
	d->image = loaded;
	d->has_image = true;
	return true;
}

static HRESULT dataobject_dib(iw_dataobject* d, STGMEDIUM* medium)
{
	HGLOBAL dib = NULL;
	if (iw_dib_from_image(&d->image, &dib) != IW_OK) return E_OUTOFMEMORY;
	medium->tymed = TYMED_HGLOBAL;
	medium->hGlobal = dib;
	medium->pUnkForRelease = NULL;
	return S_OK;
}

/* The first page's bounds, as the legacy's GetBoundingRect gives them. */
static RECT picture_bounds(const iw_image* image)
{
	RECT rect = {0, 0, 0, 0};
	if (image->page_count != 0)
	{
		rect.right = image->pages[0].width;
		rect.bottom = image->pages[0].height;
	}
	return rect;
}

/* A memory metafile of the picture on white, played through iw_draw_image as the legacy's DrawToDC did, in a METAFILEPICT. */
static HRESULT dataobject_metafile(iw_dataobject* d, STGMEDIUM* medium)
{
	const RECT rect = picture_bounds(&d->image);
	HDC metafile = CreateMetaFileW(NULL);
	if (metafile == NULL) return E_OUTOFMEMORY;

	const COLORREF previous = SetBkColor(metafile, RGB(255, 255, 255));
	ExtTextOutW(metafile, 0, 0, ETO_OPAQUE, &rect, NULL, 0, NULL);
	SetBkColor(metafile, previous);
	if (d->image.page_count != 0)
	{
		iw_draw_image(metafile, &d->image, rect);
	}

	HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_SHARE, sizeof(METAFILEPICT));
	if (memory == NULL)
	{
		DeleteMetaFile(CloseMetaFile(metafile));
		return E_OUTOFMEMORY;
	}
	METAFILEPICT* picture = (METAFILEPICT*)GlobalLock(memory);
	if (picture == NULL)
	{
		GlobalFree(memory);
		DeleteMetaFile(CloseMetaFile(metafile));
		return E_OUTOFMEMORY;
	}
	picture->mm = MM_TEXT;
	picture->xExt = rect.right - rect.left;
	picture->yExt = rect.bottom - rect.top;
	picture->hMF = CloseMetaFile(metafile);
	GlobalUnlock(memory);

	medium->tymed = TYMED_MFPICT;
	medium->hMetaFilePict = memory;
	medium->pUnkForRelease = NULL;
	return S_OK;
}

static HRESULT dataobject_drop_effect(iw_dataobject* d, STGMEDIUM* medium)
{
	HGLOBAL memory = GlobalAlloc(GMEM_ZEROINIT | GMEM_MOVEABLE | GMEM_DDESHARE, sizeof(DWORD));
	if (memory == NULL) return E_OUTOFMEMORY;
	DWORD* effect = (DWORD*)GlobalLock(memory);
	if (effect == NULL)
	{
		GlobalFree(memory);
		return E_OUTOFMEMORY;
	}
	*effect = d->move ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
	GlobalUnlock(memory);
	medium->tymed = TYMED_HGLOBAL;
	medium->hGlobal = memory;
	medium->pUnkForRelease = NULL;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE dataobject_GetData(IDataObject* self, FORMATETC* format, STGMEDIUM* medium)
{
	iw_dataobject* d = (iw_dataobject*)self;
	if (format->cfFormat == CF_DIB || format->cfFormat == CF_METAFILEPICT)
	{
		if (d->cached_item && !d->has_image) dataobject_load_cached(d);
		if (d->has_image)
		{
			if (format->cfFormat == CF_DIB)
			{
				if ((format->tymed & TYMED_HGLOBAL) == 0) return DV_E_TYMED;
				return dataobject_dib(d, medium);
			}
			if ((format->tymed & TYMED_MFPICT) == 0) return DV_E_TYMED;
			return dataobject_metafile(d, medium);
		}
	}

	if (d->set_for_move && format->cfFormat == preferred_drop_effect())
	{
		if ((format->tymed & TYMED_HGLOBAL) == 0) return DV_E_TYMED;
		return dataobject_drop_effect(d, medium);
	}

	if (d->shell != NULL) return IDataObject_GetData(d->shell, format, medium);
	return DV_E_FORMATETC;
}

static HRESULT STDMETHODCALLTYPE dataobject_GetDataHere(IDataObject* self, FORMATETC* format, STGMEDIUM* medium)
{
	iw_dataobject* d = (iw_dataobject*)self;
	if (d->shell != NULL) return IDataObject_GetDataHere(d->shell, format, medium);
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dataobject_QueryGetData(IDataObject* self, FORMATETC* format)
{
	iw_dataobject* d = (iw_dataobject*)self;
	if (format == NULL) return E_INVALIDARG;

	if (d->cached_item || d->has_image)
	{
		if (format->cfFormat == CF_DIB && (format->tymed & TYMED_HGLOBAL)) return S_OK;
		if (format->cfFormat == CF_METAFILEPICT && (format->tymed & TYMED_MFPICT)) return S_OK;
	}

	if (d->set_for_move && format->cfFormat == preferred_drop_effect() && (format->tymed & TYMED_HGLOBAL)) return S_OK;

	if (d->shell != NULL) return IDataObject_QueryGetData(d->shell, format);
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dataobject_GetCanonicalFormatEtc(IDataObject* self, FORMATETC* in, FORMATETC* out)
{
	iw_dataobject* d = (iw_dataobject*)self;
	if (d->shell != NULL) return IDataObject_GetCanonicalFormatEtc(d->shell, in, out);
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dataobject_SetData(IDataObject* self, FORMATETC* format, STGMEDIUM* medium,
                                                    BOOL release)
{
	iw_dataobject* d = (iw_dataobject*)self;
	if (d->shell != NULL) return IDataObject_SetData(d->shell, format, medium, release);
	return E_NOTIMPL;
}

/* A growing list of FORMATETC in the call's scratch arena. */
typedef struct iw_format_list
{
	FORMATETC* items;
	size_t count;
	size_t capacity;
} iw_format_list;

static bool format_list_push(iw_arena* a, iw_format_list* list, const FORMATETC* format)
{
	if (list->count == list->capacity)
	{
		const size_t next = list->capacity != 0 ? list->capacity * 2 : 8;
		FORMATETC* grown = (FORMATETC*)iw_arena_grow(a, list->items, list->capacity * sizeof(FORMATETC),
		                                             next * sizeof(FORMATETC), _Alignof(FORMATETC));
		if (grown == NULL) return false;
		list->items = grown;
		list->capacity = next;
	}
	list->items[list->count++] = *format;
	return true;
}

/* The formats the object offers, in the legacy's order: the picture's DIB and metafile, the preferred drop effect for a cut,
   then the shell's own formats. The shell's target devices are copied by the enumerator, so these are freed after it. */
static HRESULT STDMETHODCALLTYPE dataobject_EnumFormatEtc(IDataObject* self, DWORD direction, IEnumFORMATETC** out)
{
	iw_dataobject* d = (iw_dataobject*)self;
	if (out == NULL) return E_POINTER;
	*out = NULL;
	if (direction != DATADIR_GET) return E_NOTIMPL;

	const FORMATETC dib = {(CLIPFORMAT)CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
	const FORMATETC metafile = {(CLIPFORMAT)CF_METAFILEPICT, NULL, DVASPECT_CONTENT, -1, TYMED_MFPICT};
	const FORMATETC drop_effect = {(CLIPFORMAT)preferred_drop_effect(), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};

	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	iw_format_list list = {NULL, 0, 0};
	bool ok = true;
	if (d->cached_item || d->has_image)
		ok = format_list_push(&scratch, &list, &dib) && format_list_push(&scratch, &list, &metafile);
	if (ok && d->set_for_move && d->move) ok = format_list_push(&scratch, &list, &drop_effect);

	const size_t shell_start = list.count;
	if (ok && d->shell != NULL)
	{
		IEnumFORMATETC* shell_formats = NULL;
		if (SUCCEEDED(IDataObject_EnumFormatEtc(d->shell, DATADIR_GET, &shell_formats)) && shell_formats != NULL)
		{
			FORMATETC format;
			while (IEnumFORMATETC_Next(shell_formats, 1, &format, NULL) == S_OK)
			{
				if (!format_list_push(&scratch, &list, &format))
				{
					CoTaskMemFree(format.ptd);
					break;
				}
			}
			IEnumFORMATETC_Release(shell_formats);
		}
	}

	HRESULT hr = ok ? S_OK : E_OUTOFMEMORY;
	if (ok)
	{
		if (iw_enum_formatetc_create(list.items, list.count, out) != IW_OK)
		{
			*out = NULL;
			hr = E_OUTOFMEMORY;
		}
	}
	for (size_t i = shell_start; i < list.count; ++i) CoTaskMemFree(list.items[i].ptd);
	iw_arena_free(&scratch);
	return hr;
}

static HRESULT STDMETHODCALLTYPE dataobject_DAdvise(IDataObject* self, FORMATETC* format, DWORD advf, IAdviseSink* sink,
                                                    DWORD* connection)
{
	iw_dataobject* d = (iw_dataobject*)self;
	if (d->shell != NULL) return IDataObject_DAdvise(d->shell, format, advf, sink, connection);
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dataobject_DUnadvise(IDataObject* self, DWORD connection)
{
	iw_dataobject* d = (iw_dataobject*)self;
	if (d->shell != NULL) return IDataObject_DUnadvise(d->shell, connection);
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE dataobject_EnumDAdvise(IDataObject* self, IEnumSTATDATA** out)
{
	iw_dataobject* d = (iw_dataobject*)self;
	if (d->shell != NULL) return IDataObject_EnumDAdvise(d->shell, out);
	return E_NOTIMPL;
}

static const IDataObjectVtbl dataobject_vtbl = {dataobject_QueryInterface,
                                                dataobject_AddRef,
                                                dataobject_Release,
                                                dataobject_GetData,
                                                dataobject_GetDataHere,
                                                dataobject_QueryGetData,
                                                dataobject_GetCanonicalFormatEtc,
                                                dataobject_SetData,
                                                dataobject_EnumFormatEtc,
                                                dataobject_DAdvise,
                                                dataobject_DUnadvise,
                                                dataobject_EnumDAdvise};

static iw_dataobject* as_dataobject(IDataObject* data)
{
	IW_CHECK(data != NULL && data->lpVtbl == &dataobject_vtbl);
	return (iw_dataobject*)data;
}

iw_status iw_dataobject_create(IDataObject* shell, IDataObject** out)
{
	*out = NULL;
	iw_dataobject* d = (iw_dataobject*)iw_mem_alloc(sizeof *d);
	if (d == NULL) return IW_FAILED;
	d->lpVtbl = &dataobject_vtbl;
	d->refs = 1;
	if (shell != NULL)
	{
		IDataObject_AddRef(shell);
		d->shell = shell;
	}
	iw_image_init(&d->image);
	*out = (IDataObject*)d;
	return IW_OK;
}

void iw_dataobject_set_move(IDataObject* data, bool move)
{
	iw_dataobject* d = as_dataobject(data);
	d->move = move;
	d->set_for_move = true;
}

iw_status iw_dataobject_cache_item(IDataObject* data, LPCITEMIDLIST item)
{
	iw_dataobject* d = as_dataobject(data);
	LPITEMIDLIST copy = iw_pidl_copy(item);
	if (copy == NULL) return IW_FAILED;
	iw_pidl_free(d->item);
	d->item = copy;
	d->cached_item = true;
	return IW_OK;
}

iw_status iw_dataobject_cache_image(IDataObject* data, const iw_image* image)
{
	iw_dataobject* d = as_dataobject(data);
	iw_image_free(&d->image);
	iw_image_init(&d->image);
	const iw_status status = iw_image_copy(&d->image, image);
	if (status != IW_OK) return status;
	d->has_image = true;
	return IW_OK;
}
