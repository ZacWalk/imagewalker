/* WP3 in-app tests: the shell's COM objects. The enumerator follows ATL's CComEnum, as the legacy's formatenum.h does. The data
   object's formats and QueryGetData follow ImagingDataObject.cpp, and the drop targets follow CDropTargetImpl
   (ViewDropTarget.h), CFolderWindowDropAdapter (ViewFolderDrop.h) and the folder tree's DragEnter (shelltree.h). The shell's
   side is a test object, so these cases need no image pipeline and no window. Files are made in the run's own folder. */

#define COBJMACROS
#include "iw_shell.h"
#include "iw_test.h"
#include "wp3_test_support.h"

#include <string.h>

/* ---- A test data object: a DIB on request, nothing else ---------------------------------------------------------------- */

typedef struct wp3_fake_data
{
	const IDataObjectVtbl* lpVtbl;
	LONG refs;
	bool offers_dib;
	int dib_requests;
} wp3_fake_data;

static bool wp3_fake_is_dib(const FORMATETC* format)
{
	return format != NULL && format->cfFormat == CF_DIB && (format->tymed & TYMED_HGLOBAL) != 0;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_data_QueryInterface(IDataObject* self, REFIID riid, void** out)
{
	if (out == NULL) return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_IDataObject)) return E_NOINTERFACE;
	*out = self;
	IDataObject_AddRef(self);
	return S_OK;
}

static ULONG STDMETHODCALLTYPE wp3_fake_data_AddRef(IDataObject* self)
{
	return (ULONG)InterlockedIncrement(&((wp3_fake_data*)self)->refs);
}

static ULONG STDMETHODCALLTYPE wp3_fake_data_Release(IDataObject* self)
{
	const LONG n = InterlockedDecrement(&((wp3_fake_data*)self)->refs);
	if (n == 0) iw_mem_free(self);
	return (ULONG)n;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_data_GetData(IDataObject* self, FORMATETC* format, STGMEDIUM* medium)
{
	wp3_fake_data* f = (wp3_fake_data*)self;
	memset(medium, 0, sizeof *medium);
	if (!f->offers_dib || !wp3_fake_is_dib(format)) return DV_E_FORMATETC;
	HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, 4);
	if (block == NULL) return E_OUTOFMEMORY;
	f->dib_requests++;
	medium->tymed = TYMED_HGLOBAL;
	medium->hGlobal = block;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_data_GetDataHere(IDataObject* self, FORMATETC* format, STGMEDIUM* medium)
{
	(void)self;
	(void)format;
	(void)medium;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_data_QueryGetData(IDataObject* self, FORMATETC* format)
{
	const wp3_fake_data* f = (const wp3_fake_data*)self;
	return f->offers_dib && wp3_fake_is_dib(format) ? S_OK : DV_E_FORMATETC;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_data_GetCanonicalFormatEtc(IDataObject* self, FORMATETC* in, FORMATETC* out)
{
	(void)self;
	(void)in;
	(void)out;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_data_SetData(IDataObject* self, FORMATETC* format, STGMEDIUM* medium,
                                                       BOOL release)
{
	(void)self;
	(void)format;
	(void)medium;
	(void)release;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_data_EnumFormatEtc(IDataObject* self, DWORD direction, IEnumFORMATETC** out)
{
	(void)self;
	(void)direction;
	if (out != NULL) *out = NULL;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_data_DAdvise(IDataObject* self, FORMATETC* format, DWORD advf,
                                                       IAdviseSink* sink, DWORD* connection)
{
	(void)self;
	(void)format;
	(void)advf;
	(void)sink;
	(void)connection;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_data_DUnadvise(IDataObject* self, DWORD connection)
{
	(void)self;
	(void)connection;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_data_EnumDAdvise(IDataObject* self, IEnumSTATDATA** out)
{
	(void)self;
	if (out != NULL) *out = NULL;
	return E_NOTIMPL;
}

static const IDataObjectVtbl wp3_fake_data_vtbl = {wp3_fake_data_QueryInterface,
                                                   wp3_fake_data_AddRef,
                                                   wp3_fake_data_Release,
                                                   wp3_fake_data_GetData,
                                                   wp3_fake_data_GetDataHere,
                                                   wp3_fake_data_QueryGetData,
                                                   wp3_fake_data_GetCanonicalFormatEtc,
                                                   wp3_fake_data_SetData,
                                                   wp3_fake_data_EnumFormatEtc,
                                                   wp3_fake_data_DAdvise,
                                                   wp3_fake_data_DUnadvise,
                                                   wp3_fake_data_EnumDAdvise};

static wp3_fake_data* wp3_fake_data_create(bool offers_dib)
{
	wp3_fake_data* f = (wp3_fake_data*)iw_mem_alloc(sizeof *f);
	if (f == NULL) return NULL;
	f->lpVtbl = &wp3_fake_data_vtbl;
	f->refs = 1;
	f->offers_dib = offers_dib;
	return f;
}

/* ---- A test drop target: the shell's side of the folder's drop --------------------------------------------------------- */

typedef struct wp3_fake_target
{
	const IDropTargetVtbl* lpVtbl;
	LONG refs;
	HRESULT enter_result; /* what DragEnter answers; it keeps the effect it was given, as a target that accepts may */
	int enter_calls;
	int over_calls;
	int leave_calls;
	int drop_calls;
} wp3_fake_target;

static HRESULT STDMETHODCALLTYPE wp3_fake_target_QueryInterface(IDropTarget* self, REFIID riid, void** out)
{
	if (out == NULL) return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_IDropTarget)) return E_NOINTERFACE;
	*out = self;
	IDropTarget_AddRef(self);
	return S_OK;
}

static ULONG STDMETHODCALLTYPE wp3_fake_target_AddRef(IDropTarget* self)
{
	return (ULONG)InterlockedIncrement(&((wp3_fake_target*)self)->refs);
}

static ULONG STDMETHODCALLTYPE wp3_fake_target_Release(IDropTarget* self)
{
	const LONG n = InterlockedDecrement(&((wp3_fake_target*)self)->refs);
	if (n == 0) iw_mem_free(self);
	return (ULONG)n;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_target_DragEnter(IDropTarget* self, IDataObject* data, DWORD keys, POINTL at,
                                                           DWORD* effect)
{
	wp3_fake_target* t = (wp3_fake_target*)self;
	(void)data;
	(void)keys;
	(void)at;
	(void)effect;
	t->enter_calls++;
	return t->enter_result;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_target_DragOver(IDropTarget* self, DWORD keys, POINTL at, DWORD* effect)
{
	(void)keys;
	(void)at;
	(void)effect;
	((wp3_fake_target*)self)->over_calls++;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_target_DragLeave(IDropTarget* self)
{
	((wp3_fake_target*)self)->leave_calls++;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE wp3_fake_target_Drop(IDropTarget* self, IDataObject* data, DWORD keys, POINTL at,
                                                      DWORD* effect)
{
	(void)data;
	(void)keys;
	(void)at;
	(void)effect;
	((wp3_fake_target*)self)->drop_calls++;
	return S_OK;
}

static const IDropTargetVtbl wp3_fake_target_vtbl =
	{wp3_fake_target_QueryInterface, wp3_fake_target_AddRef,    wp3_fake_target_Release, wp3_fake_target_DragEnter,
     wp3_fake_target_DragOver,       wp3_fake_target_DragLeave, wp3_fake_target_Drop};

static wp3_fake_target* wp3_fake_target_create(HRESULT enter_result)
{
	wp3_fake_target* t = (wp3_fake_target*)iw_mem_alloc(sizeof *t);
	if (t == NULL) return NULL;
	t->lpVtbl = &wp3_fake_target_vtbl;
	t->refs = 1;
	t->enter_result = enter_result;
	return t;
}

/* ---- The host the drop targets call, with what it was asked and what it answers ---------------------------------------- */

typedef struct wp3_drop_state
{
	int32_t item;      /* what item_at answers for every point */
	bool selected;     /* the item is selected */
	bool shell_offers; /* shell_target answers with target; false fails, as a window with no shell target does */
	wp3_fake_target* target;
	int over_changes;
	int32_t last_to;
	int moves;
	int32_t moved_to;
	int repaints;
	int loads; /* the bitmap host's calls */
	bool load_accepts;
} wp3_drop_state;

static int32_t wp3_item_at(void* ctx, POINTL at)
{
	(void)at;
	return ((wp3_drop_state*)ctx)->item;
}

static bool wp3_no_drop(void* ctx, int32_t item)
{
	(void)ctx;
	(void)item;
	return false;
}

static bool wp3_selected(void* ctx, int32_t item)
{
	(void)item;
	return ((wp3_drop_state*)ctx)->selected;
}

static HRESULT wp3_shell_target(void* ctx, int32_t item, IDropTarget** out)
{
	wp3_drop_state* s = (wp3_drop_state*)ctx;
	(void)item;
	*out = NULL;
	if (!s->shell_offers) return E_FAIL;
	IDropTarget_AddRef((IDropTarget*)s->target);
	*out = (IDropTarget*)s->target;
	return S_OK;
}

static void wp3_over_changed(void* ctx, int32_t from, int32_t to)
{
	wp3_drop_state* s = (wp3_drop_state*)ctx;
	(void)from;
	s->over_changes++;
	s->last_to = to;
}

static void wp3_move_selection(void* ctx, int32_t item)
{
	wp3_drop_state* s = (wp3_drop_state*)ctx;
	s->moves++;
	s->moved_to = item;
}

static void wp3_repaint(void* ctx)
{
	((wp3_drop_state*)ctx)->repaints++;
}

static bool wp3_load(void* ctx, HGLOBAL dib)
{
	wp3_drop_state* s = (wp3_drop_state*)ctx;
	(void)dib;
	s->loads++;
	return s->load_accepts;
}

static void wp3_init_host(iw_shell_drop_host* host, wp3_drop_state* s)
{
	host->ctx = s;
	host->item_at = wp3_item_at;
	host->no_drop = wp3_no_drop;
	host->selected = wp3_selected;
	host->shell_target = wp3_shell_target;
	host->over_changed = wp3_over_changed;
	host->move_selection = wp3_move_selection;
	host->repaint = wp3_repaint;
}

static void wp3_new_session(iw_drag_session* session)
{
	memset(session, 0, sizeof *session);
	session->over_item = -1;
}

static const POINTL wp3_point = {0, 0};

/* ---- Helpers for the formats ------------------------------------------------------------------------------------------- */

#define WP3_MAX_FORMATS 16

typedef struct wp3_format_list
{
	size_t count;
	FORMATETC items[WP3_MAX_FORMATS]; /* ptd is not kept: the enumerator's copy is freed as each is read */
} wp3_format_list;

/* Reads every format of e into list; false if the enumerator fails or the list is longer than the test allows. */
static bool wp3_read_formats(IEnumFORMATETC* e, wp3_format_list* list)
{
	list->count = 0;
	FORMATETC format;
	while (IEnumFORMATETC_Next(e, 1, &format, NULL) == S_OK)
	{
		CoTaskMemFree(format.ptd);
		if (list->count == WP3_MAX_FORMATS) return false;
		format.ptd = NULL;
		list->items[list->count++] = format;
	}
	return true;
}

static bool wp3_same_formats(const wp3_format_list* a, const wp3_format_list* b)
{
	if (a->count != b->count) return false;
	for (size_t i = 0; i < a->count; ++i)
	{
		if (a->items[i].cfFormat != b->items[i].cfFormat || a->items[i].tymed != b->items[i].tymed) return false;
	}
	return true;
}

static CLIPFORMAT wp3_preferred_drop_effect(void)
{
	return (CLIPFORMAT)RegisterClipboardFormat(CFSTR_PREFERREDDROPEFFECT);
}

/* A file in folder, with its absolute PIDL, which the caller frees with iw_pidl_free. */
static bool wp3_make_file(iw_arena* a, iw_wstring folder, const wchar_t* name, LPITEMIDLIST* pidl)
{
	*pidl = NULL;
	const iw_wstring path = wp3_join(a, folder, name);
	if (path.p == NULL || !wp3_write(path, "com")) return false;
	return iw_shell_pidl_from_path(a, path, pidl) == IW_OK && *pidl != NULL;
}

/* ---- The enumerator --------------------------------------------------------------------------------------------------- */

static void wp3_enum_follows_atl_next_skip_reset_and_clone(iw_check_ctx* ctx)
{
	const FORMATETC formats[3] = {{CF_TEXT, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
	                              {(CLIPFORMAT)CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
	                              {CF_UNICODETEXT, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}};
	IEnumFORMATETC* e = NULL;
	IW_TEST_CHECK(ctx, iw_enum_formatetc_create(formats, 3, &e) == IW_OK && e != NULL);
	if (e == NULL) return;

	FORMATETC f;
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Skip(e, 0) == S_OK);
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Skip(e, 1) == S_OK);
	IEnumFORMATETC* clone = NULL;
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Clone(e, &clone) == S_OK && clone != NULL);
	if (clone != NULL)
	{
		/* A clone starts where its original stands, and the two then move apart. */
		IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(e, 1, &f, NULL) == S_OK && f.cfFormat == CF_DIB);
		IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(clone, 1, &f, NULL) == S_OK && f.cfFormat == CF_DIB);
		IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(clone, 1, &f, NULL) == S_OK && f.cfFormat == CF_UNICODETEXT);
		IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(clone, 1, &f, NULL) == S_FALSE);
		IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(e, 1, &f, NULL) == S_OK && f.cfFormat == CF_UNICODETEXT);
		IEnumFORMATETC_Release(clone);
	}

	IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(e, 1, &f, NULL) == S_FALSE);
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Reset(e) == S_OK);
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Skip(e, 3) == S_OK);
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(e, 1, &f, NULL) == S_FALSE);
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Reset(e) == S_OK);
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Skip(e, 4) == S_FALSE);
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Skip(e, 0xffffffffu) == S_FALSE);
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(e, 1, &f, NULL) == S_FALSE);

	/* Next with no count of what was fetched is allowed for one item, and E_POINTER for more. */
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Reset(e) == S_OK);
	FORMATETC two[2];
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(e, 2, two, NULL) == E_POINTER);
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(e, 1, NULL, NULL) == E_POINTER);
	IEnumFORMATETC_Release(e);
}

static void wp3_enum_owns_copies_of_target_devices(iw_check_ctx* ctx)
{
	DVTARGETDEVICE* device = (DVTARGETDEVICE*)CoTaskMemAlloc(sizeof *device);
	IW_TEST_CHECK(ctx, device != NULL);
	if (device == NULL) return;
	memset(device, 0, sizeof *device);
	device->tdSize = sizeof *device;

	const FORMATETC formats[1] = {{CF_TEXT, device, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}};
	IEnumFORMATETC* e = NULL;
	IW_TEST_CHECK(ctx, iw_enum_formatetc_create(formats, 1, &e) == IW_OK && e != NULL);
	CoTaskMemFree(device); /* the enumerator made its own copy */
	if (e == NULL) return;

	FORMATETC f;
	IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(e, 1, &f, NULL) == S_OK);
	IW_TEST_CHECK(ctx, f.ptd != NULL && f.ptd->tdSize == sizeof(DVTARGETDEVICE));
	CoTaskMemFree(f.ptd);
	IEnumFORMATETC_Release(e);
}

/* ---- The data object -------------------------------------------------------------------------------------------------- */

static void wp3_data_object_offers_nothing_without_a_picture_or_a_shell(iw_check_ctx* ctx)
{
	IDataObject* data = NULL;
	IW_TEST_CHECK(ctx, iw_dataobject_create(NULL, &data) == IW_OK && data != NULL);
	if (data == NULL) return;

	const FORMATETC dib = {(CLIPFORMAT)CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
	const FORMATETC pde = {wp3_preferred_drop_effect(), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
	IEnumFORMATETC* e = NULL;
	IW_TEST_CHECK(ctx, IDataObject_EnumFormatEtc(data, DATADIR_GET, &e) == S_OK && e != NULL);
	if (e != NULL)
	{
		FORMATETC f;
		IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(e, 1, &f, NULL) == S_FALSE);
		IEnumFORMATETC_Release(e);
	}
	IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, (FORMATETC*)&dib) == E_NOTIMPL);
	IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, NULL) == E_INVALIDARG);
	IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, (FORMATETC*)&pde) == E_NOTIMPL);

	/* A cut offers the preferred drop effect alone, and only through HGLOBAL. A copy offers nothing. */
	iw_dataobject_set_move(data, true);
	IW_TEST_CHECK(ctx, IDataObject_EnumFormatEtc(data, DATADIR_GET, &e) == S_OK && e != NULL);
	if (e != NULL)
	{
		wp3_format_list list;
		IW_TEST_CHECK(ctx, wp3_read_formats(e, &list) && list.count == 1);
		IW_TEST_CHECK(ctx, list.count == 1 && list.items[0].cfFormat == wp3_preferred_drop_effect());
		IEnumFORMATETC_Release(e);
	}
	IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, (FORMATETC*)&pde) == S_OK);
	FORMATETC file_pde = pde;
	file_pde.tymed = TYMED_FILE;
	IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, &file_pde) == E_NOTIMPL);

	IDataObject_Release(data);

	/* A copy is set for a move as well as a cut: the drop effect is queried for it, but not offered in the list. */
	IDataObject* copy = NULL;
	IW_TEST_CHECK(ctx, iw_dataobject_create(NULL, &copy) == IW_OK && copy != NULL);
	if (copy != NULL)
	{
		iw_dataobject_set_move(copy, false);
		IW_TEST_CHECK(ctx, IDataObject_QueryGetData(copy, (FORMATETC*)&pde) == S_OK);
		IW_TEST_CHECK(ctx, IDataObject_EnumFormatEtc(copy, DATADIR_GET, &e) == S_OK && e != NULL);
		if (e != NULL)
		{
			FORMATETC f;
			IW_TEST_CHECK(ctx, IEnumFORMATETC_Next(e, 1, &f, NULL) == S_FALSE);
			IEnumFORMATETC_Release(e);
		}
		IDataObject_Release(copy);
	}
}

static void wp3_data_object_offers_the_picture_formats_for_a_cached_item(iw_check_ctx* ctx)
{
	iw_wstring folder;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	if (folder.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	LPITEMIDLIST file = NULL;
	IW_TEST_CHECK(ctx, wp3_make_file(&a, folder, L"wp3-com-picture.txt", &file));
	if (file == NULL) return;

	/* The item is decoded only when a picture format is read, so asking for the formats and the queries does not load it. */
	IDataObject* data = NULL;
	IW_TEST_CHECK(ctx, iw_dataobject_create(NULL, &data) == IW_OK && data != NULL);
	IW_TEST_CHECK(ctx, data != NULL && iw_dataobject_cache_item(data, file) == IW_OK);
	if (data != NULL)
	{
		const FORMATETC dib = {(CLIPFORMAT)CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
		const FORMATETC metafile = {(CLIPFORMAT)CF_METAFILEPICT, NULL, DVASPECT_CONTENT, -1, TYMED_MFPICT};
		IEnumFORMATETC* e = NULL;
		IW_TEST_CHECK(ctx, IDataObject_EnumFormatEtc(data, DATADIR_GET, &e) == S_OK && e != NULL);
		if (e != NULL)
		{
			wp3_format_list list;
			IW_TEST_CHECK(ctx, wp3_read_formats(e, &list));
			IW_TEST_CHECK(ctx, list.count == 2 && list.items[0].cfFormat == CF_DIB &&
			                       list.items[1].cfFormat == CF_METAFILEPICT);
			IW_TEST_CHECK(ctx, list.count == 2 && list.items[1].tymed == TYMED_MFPICT);
			IEnumFORMATETC_Release(e);
		}
		IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, (FORMATETC*)&dib) == S_OK);
		IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, (FORMATETC*)&metafile) == S_OK);
		FORMATETC dib_file = dib;
		dib_file.tymed = TYMED_FILE;
		IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, &dib_file) == E_NOTIMPL);
		FORMATETC metafile_hglobal = metafile;
		metafile_hglobal.tymed = TYMED_HGLOBAL;
		IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, &metafile_hglobal) == E_NOTIMPL);

		/* A cut adds the preferred drop effect after the picture's two formats. */
		iw_dataobject_set_move(data, true);
		IW_TEST_CHECK(ctx, IDataObject_EnumFormatEtc(data, DATADIR_GET, &e) == S_OK && e != NULL);
		if (e != NULL)
		{
			wp3_format_list list;
			IW_TEST_CHECK(ctx, wp3_read_formats(e, &list));
			IW_TEST_CHECK(ctx, list.count == 3 && list.items[2].cfFormat == wp3_preferred_drop_effect());
			IEnumFORMATETC_Release(e);
		}
		IDataObject_Release(data);
	}
	iw_pidl_free(file);
	iw_arena_free(&a);
}

static void wp3_data_object_appends_the_shell_formats_after_its_own(iw_check_ctx* ctx)
{
	iw_wstring folder;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	if (folder.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	LPITEMIDLIST file = NULL;
	IW_TEST_CHECK(ctx, wp3_make_file(&a, folder, L"wp3-com-shell.txt", &file));
	if (file == NULL)
	{
		iw_arena_free(&a);
		return;
	}

	/* The shell's own data object for the file, and the formats it offers. */
	LPITEMIDLIST parent = iw_pidl_parent(file);
	IShellFolder* parent_folder = NULL;
	IW_TEST_CHECK(ctx, parent != NULL && iw_shell_folder_open(parent, true, &parent_folder) == IW_OK);
	IDataObject* shell = NULL;
	if (parent_folder != NULL)
	{
		LPCITEMIDLIST items[1] = {iw_pidl_last(file)};
		IW_TEST_CHECK(ctx, SUCCEEDED(IShellFolder_GetUIObjectOf(parent_folder, NULL, 1, items, &IID_IDataObject, NULL,
		                                                        (void**)&shell)));
	}
	wp3_format_list shell_list;
	shell_list.count = 0;
	if (shell != NULL)
	{
		IEnumFORMATETC* e = NULL;
		IW_TEST_CHECK(ctx, IDataObject_EnumFormatEtc(shell, DATADIR_GET, &e) == S_OK && e != NULL);
		if (e != NULL)
		{
			IW_TEST_CHECK(ctx, wp3_read_formats(e, &shell_list) && shell_list.count > 0);
			IEnumFORMATETC_Release(e);
		}

		/* Without a picture or a cut, the list is the shell's own. */
		IDataObject* plain = NULL;
		IW_TEST_CHECK(ctx, iw_dataobject_create(shell, &plain) == IW_OK && plain != NULL);
		if (plain != NULL)
		{
			IEnumFORMATETC* ours = NULL;
			IW_TEST_CHECK(ctx, IDataObject_EnumFormatEtc(plain, DATADIR_GET, &ours) == S_OK && ours != NULL);
			if (ours != NULL)
			{
				wp3_format_list list;
				IW_TEST_CHECK(ctx, wp3_read_formats(ours, &list) && wp3_same_formats(&list, &shell_list));
				IEnumFORMATETC_Release(ours);
			}
			const FORMATETC hdrop = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
			IW_TEST_CHECK(ctx, IDataObject_QueryGetData(plain, (FORMATETC*)&hdrop) == S_OK);
			IDataObject_Release(plain);
		}

		/* With a cached item, the picture's two formats come first, then the shell's, in the shell's order. */
		IDataObject* picture = NULL;
		IW_TEST_CHECK(ctx, iw_dataobject_create(shell, &picture) == IW_OK && picture != NULL);
		if (picture != NULL)
		{
			IW_TEST_CHECK(ctx, iw_dataobject_cache_item(picture, file) == IW_OK);
			IEnumFORMATETC* ours = NULL;
			IW_TEST_CHECK(ctx, IDataObject_EnumFormatEtc(picture, DATADIR_GET, &ours) == S_OK && ours != NULL);
			if (ours != NULL)
			{
				wp3_format_list list;
				IW_TEST_CHECK(ctx, wp3_read_formats(ours, &list));
				IW_TEST_CHECK(ctx, list.count == shell_list.count + 2 && list.items[0].cfFormat == CF_DIB &&
				                       list.items[1].cfFormat == CF_METAFILEPICT);
				bool tail_same = list.count == shell_list.count + 2;
				for (size_t i = 0; tail_same && i < shell_list.count; ++i)
				{
					tail_same = list.items[i + 2].cfFormat == shell_list.items[i].cfFormat &&
					            list.items[i + 2].tymed == shell_list.items[i].tymed;
				}
				IW_TEST_CHECK(ctx, tail_same);
				IEnumFORMATETC_Release(ours);
			}
			IDataObject_Release(picture);
		}
		IDataObject_Release(shell);
	}
	if (parent_folder != NULL) IShellFolder_Release(parent_folder);
	iw_pidl_free(parent);
	iw_pidl_free(file);
	iw_arena_free(&a);
}

static void wp3_data_object_gives_a_dib_and_a_metafile_for_a_picture(iw_check_ctx* ctx)
{
	iw_image picture;
	IW_TEST_CHECK(ctx, wp3_make_picture(&picture, IW_PF_24, 3, 2));
	if (picture.page_count == 0)
	{
		iw_image_free(&picture);
		return;
	}

	IDataObject* data = NULL;
	IW_TEST_CHECK(ctx, iw_dataobject_create(NULL, &data) == IW_OK && data != NULL);
	IW_TEST_CHECK(ctx, data != NULL && iw_dataobject_cache_image(data, &picture) == IW_OK);
	if (data != NULL)
	{
		const FORMATETC dib = {(CLIPFORMAT)CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
		const FORMATETC metafile = {(CLIPFORMAT)CF_METAFILEPICT, NULL, DVASPECT_CONTENT, -1, TYMED_MFPICT};
		IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, (FORMATETC*)&dib) == S_OK);
		IW_TEST_CHECK(ctx, IDataObject_QueryGetData(data, (FORMATETC*)&metafile) == S_OK);

		STGMEDIUM medium;
		memset(&medium, 0, sizeof medium);
		IW_TEST_CHECK(ctx,
		              IDataObject_GetData(data, (FORMATETC*)&dib, &medium) == S_OK && medium.tymed == TYMED_HGLOBAL);
		if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal != NULL)
		{
			const BITMAPINFOHEADER* header = (const BITMAPINFOHEADER*)GlobalLock(medium.hGlobal);
			IW_TEST_CHECK(ctx,
			              header != NULL && header->biWidth == 3 && header->biHeight == 2 && header->biBitCount == 24);
			if (header != NULL) GlobalUnlock(medium.hGlobal);
		}
		ReleaseStgMedium(&medium);

		memset(&medium, 0, sizeof medium);
		IW_TEST_CHECK(ctx, IDataObject_GetData(data, (FORMATETC*)&metafile, &medium) == S_OK &&
		                       medium.tymed == TYMED_MFPICT);
		if (medium.tymed == TYMED_MFPICT && medium.hMetaFilePict != NULL)
		{
			const METAFILEPICT* picture_metafile = (const METAFILEPICT*)GlobalLock(medium.hMetaFilePict);
			IW_TEST_CHECK(ctx, picture_metafile != NULL && picture_metafile->mm == MM_TEXT &&
			                       picture_metafile->xExt == 3 && picture_metafile->yExt == 2 &&
			                       picture_metafile->hMF != NULL);
			if (picture_metafile != NULL) GlobalUnlock(medium.hMetaFilePict);
		}
		ReleaseStgMedium(&medium);
		IDataObject_Release(data);
	}
	iw_image_free(&picture);
}

/* ---- The bitmap target (CDropTargetImpl) ------------------------------------------------------------------------------ */

static void wp3_bitmap_target_takes_a_dib_and_refuses_the_rest(iw_check_ctx* ctx)
{
	wp3_drop_state s;
	memset(&s, 0, sizeof s);
	iw_bitmap_drop_host host = {&s, wp3_load};
	IDropTarget* target = NULL;
	IW_TEST_CHECK(ctx, iw_drop_target_bitmap(&host, &target) == IW_OK && target != NULL);
	if (target == NULL) return;

	wp3_fake_data* with_dib = wp3_fake_data_create(true);
	wp3_fake_data* without = wp3_fake_data_create(false);
	IW_TEST_CHECK(ctx, with_dib != NULL && without != NULL);
	if (with_dib != NULL && without != NULL)
	{
		DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
		IW_TEST_CHECK(ctx,
		              IDropTarget_DragEnter(target, (IDataObject*)with_dib, MK_LBUTTON, wp3_point, &effect) == S_OK);
		IW_TEST_CHECK(ctx, effect == DROPEFFECT_COPY);
		effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
		IW_TEST_CHECK(ctx, IDropTarget_DragOver(target, MK_LBUTTON, wp3_point, &effect) == S_OK);
		IW_TEST_CHECK(ctx, effect == DROPEFFECT_COPY);
		IW_TEST_CHECK(ctx, IDropTarget_DragLeave(target) == S_OK);
		effect = DROPEFFECT_COPY;
		IW_TEST_CHECK(ctx, IDropTarget_DragOver(target, MK_LBUTTON, wp3_point, &effect) == S_OK);
		IW_TEST_CHECK(ctx, effect == DROPEFFECT_NONE);

		effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
		IW_TEST_CHECK(ctx,
		              IDropTarget_DragEnter(target, (IDataObject*)without, MK_LBUTTON, wp3_point, &effect) == S_OK);
		IW_TEST_CHECK(ctx, effect == DROPEFFECT_NONE);
		effect = DROPEFFECT_COPY;
		IW_TEST_CHECK(ctx, IDropTarget_DragOver(target, MK_LBUTTON, wp3_point, &effect) == S_OK);
		IW_TEST_CHECK(ctx, effect == DROPEFFECT_NONE);
	}
	if (with_dib != NULL) IDataObject_Release((IDataObject*)with_dib);
	if (without != NULL) IDataObject_Release((IDataObject*)without);
	IDropTarget_Release(target);
}

static void wp3_bitmap_drop_loads_the_dib_only_when_copy_is_allowed(iw_check_ctx* ctx)
{
	wp3_drop_state s;
	memset(&s, 0, sizeof s);
	s.load_accepts = true;
	iw_bitmap_drop_host host = {&s, wp3_load};
	IDropTarget* target = NULL;
	IW_TEST_CHECK(ctx, iw_drop_target_bitmap(&host, &target) == IW_OK && target != NULL);
	wp3_fake_data* data = wp3_fake_data_create(true);
	IW_TEST_CHECK(ctx, data != NULL);
	if (target == NULL || data == NULL)
	{
		if (data != NULL) IDataObject_Release((IDataObject*)data);
		if (target != NULL) IDropTarget_Release(target);
		return;
	}

	/* Copy allowed: the DIB is read and loaded, and the drop is a copy. */
	DWORD effect = DROPEFFECT_COPY;
	IW_TEST_CHECK(ctx, IDropTarget_DragEnter(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
	effect = DROPEFFECT_COPY;
	IW_TEST_CHECK(ctx, IDropTarget_Drop(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
	IW_TEST_CHECK(ctx, effect == DROPEFFECT_COPY && s.loads == 1 && data->dib_requests == 1);

	/* Only a move allowed: nothing is read or loaded, and the drop is refused. */
	IW_TEST_CHECK(ctx, IDropTarget_DragEnter(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
	effect = DROPEFFECT_MOVE;
	IW_TEST_CHECK(ctx, IDropTarget_Drop(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
	IW_TEST_CHECK(ctx, effect == DROPEFFECT_NONE && s.loads == 1 && data->dib_requests == 1);

	/* The host refuses the picture: the drop reads as refused. */
	s.load_accepts = false;
	effect = DROPEFFECT_COPY;
	IW_TEST_CHECK(ctx, IDropTarget_DragEnter(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
	effect = DROPEFFECT_COPY;
	IW_TEST_CHECK(ctx, IDropTarget_Drop(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
	IW_TEST_CHECK(ctx, effect == DROPEFFECT_NONE && s.loads == 2 && data->dib_requests == 2);

	IDataObject_Release((IDataObject*)data);
	IDropTarget_Release(target);
}

/* ---- The items pane's and the tree's target (CFolderWindowDropAdapter, shelltree.h) ----------------------------------- */

static void wp3_folder_drop_moves_the_selection_when_no_shell_target(iw_check_ctx* ctx)
{
	wp3_drop_state s;
	memset(&s, 0, sizeof s);
	s.item = 2;
	s.shell_offers = false;
	iw_drag_session session;
	wp3_new_session(&session);
	session.dragging = true;
	iw_shell_drop_host host;
	wp3_init_host(&host, &s);
	IDropTarget* target = NULL;
	IW_TEST_CHECK(ctx, iw_drop_target_shell(&host, &session, false, &target) == IW_OK && target != NULL);
	if (target == NULL) return;

	wp3_fake_data* data = wp3_fake_data_create(false);
	IW_TEST_CHECK(ctx, data != NULL);
	if (data == NULL)
	{
		IDropTarget_Release(target);
		return;
	}
	/* A drag of the window's own items over an item with no shell target offers a move, and the drop moves the selection. */
	DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
	IW_TEST_CHECK(ctx, IDropTarget_DragEnter(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
	IW_TEST_CHECK(ctx, effect == DROPEFFECT_MOVE && session.in_drag_over && s.last_to == 2 && s.over_changes >= 1);
	effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
	IW_TEST_CHECK(ctx, IDropTarget_Drop(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
	IW_TEST_CHECK(ctx, s.moves == 1 && s.moved_to == 2 && s.repaints == 1);
	IW_TEST_CHECK(ctx, !session.in_drag_over && session.over_item == -1 && !session.shell_held);

	IDataObject_Release((IDataObject*)data);
	IDropTarget_Release(target);
}

static void wp3_folder_drop_on_nothing_moves_nothing_without_a_drag(iw_check_ctx* ctx)
{
	wp3_drop_state s;
	memset(&s, 0, sizeof s);
	s.item = 2;
	s.shell_offers = false;
	iw_drag_session session;
	wp3_new_session(&session);
	iw_shell_drop_host host;
	wp3_init_host(&host, &s);
	IDropTarget* target = NULL;
	IW_TEST_CHECK(ctx, iw_drop_target_shell(&host, &session, false, &target) == IW_OK && target != NULL);
	if (target == NULL) return;

	wp3_fake_data* data = wp3_fake_data_create(false);
	IW_TEST_CHECK(ctx, data != NULL);
	if (data == NULL)
	{
		IDropTarget_Release(target);
		return;
	}
	/* Not dragging, so nothing is offered and the drop moves nothing. */
	DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
	IW_TEST_CHECK(ctx, IDropTarget_DragEnter(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
	IW_TEST_CHECK(ctx, effect == DROPEFFECT_NONE);
	effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
	IW_TEST_CHECK(ctx, IDropTarget_Drop(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
	IW_TEST_CHECK(ctx, s.moves == 0 && s.repaints == 0);

	IDataObject_Release((IDataObject*)data);
	IDropTarget_Release(target);
}

static void wp3_folder_hands_drops_to_the_shell_target_and_not_to_a_refusing_one(iw_check_ctx* ctx)
{
	wp3_drop_state s;
	memset(&s, 0, sizeof s);
	s.item = 2;
	s.shell_offers = true;
	iw_shell_drop_host host;
	wp3_init_host(&host, &s);
	wp3_fake_data* data = wp3_fake_data_create(false);
	IW_TEST_CHECK(ctx, data != NULL);
	if (data == NULL) return;

	/* A target that accepts the drag gets its enter, over and drop, and the window lets go of it after the drop. */
	wp3_fake_target* accepting = wp3_fake_target_create(S_OK);
	IW_TEST_CHECK(ctx, accepting != NULL);
	if (accepting != NULL)
	{
		iw_drag_session session;
		wp3_new_session(&session);
		s.target = accepting;
		IDropTarget* target = NULL;
		IW_TEST_CHECK(ctx, iw_drop_target_shell(&host, &session, false, &target) == IW_OK && target != NULL);
		if (target != NULL)
		{
			DWORD effect = DROPEFFECT_COPY;
			IW_TEST_CHECK(ctx,
			              IDropTarget_DragEnter(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
			effect = DROPEFFECT_COPY;
			IW_TEST_CHECK(ctx, IDropTarget_DragOver(target, MK_LBUTTON, wp3_point, &effect) == S_OK);
			IW_TEST_CHECK(ctx, accepting->enter_calls == 1 && accepting->over_calls == 1);
			effect = DROPEFFECT_COPY;
			IW_TEST_CHECK(ctx, IDropTarget_Drop(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
			IW_TEST_CHECK(ctx, accepting->drop_calls == 1 && !session.shell_held);
			IDropTarget_Release(target);
		}
		IDropTarget_Release((IDropTarget*)accepting);
	}

	/* A target that refuses the drag is not in a drag: it gets no over and no drop, and the item reads as none. */
	wp3_fake_target* refusing = wp3_fake_target_create(E_FAIL);
	IW_TEST_CHECK(ctx, refusing != NULL);
	if (refusing != NULL)
	{
		iw_drag_session session;
		wp3_new_session(&session);
		s.target = refusing;
		IDropTarget* target = NULL;
		IW_TEST_CHECK(ctx, iw_drop_target_shell(&host, &session, false, &target) == IW_OK && target != NULL);
		if (target != NULL)
		{
			DWORD effect = DROPEFFECT_COPY;
			IW_TEST_CHECK(ctx,
			              IDropTarget_DragEnter(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
			IW_TEST_CHECK(ctx, refusing->enter_calls == 1 && !session.shell_held && session.over_item == -1);
			effect = DROPEFFECT_COPY;
			IW_TEST_CHECK(ctx, IDropTarget_Drop(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
			IW_TEST_CHECK(ctx, refusing->over_calls == 0 && refusing->drop_calls == 0);
			IDropTarget_Release(target);
		}
		IDropTarget_Release((IDropTarget*)refusing);
	}
	IDataObject_Release((IDataObject*)data);
}

static void wp3_folder_offers_none_over_a_selection_while_dragging_and_in_a_search(iw_check_ctx* ctx)
{
	wp3_drop_state s;
	memset(&s, 0, sizeof s);
	s.shell_offers = true;
	wp3_fake_target* target_obj = wp3_fake_target_create(S_OK);
	IW_TEST_CHECK(ctx, target_obj != NULL);
	if (target_obj == NULL) return;
	s.target = target_obj;
	iw_shell_drop_host host;
	wp3_init_host(&host, &s);
	wp3_fake_data* data = wp3_fake_data_create(false);
	IW_TEST_CHECK(ctx, data != NULL);
	if (data == NULL)
	{
		IDropTarget_Release((IDropTarget*)target_obj);
		return;
	}

	/* A drag from this window over a selected item: the shell target is given NONE, and keeps it. */
	iw_drag_session session;
	wp3_new_session(&session);
	session.dragging = true;
	s.item = 3;
	s.selected = true;
	IDropTarget* target = NULL;
	IW_TEST_CHECK(ctx, iw_drop_target_shell(&host, &session, false, &target) == IW_OK && target != NULL);
	if (target != NULL)
	{
		DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
		IW_TEST_CHECK(ctx, IDropTarget_DragEnter(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
		IW_TEST_CHECK(ctx, effect == DROPEFFECT_NONE);
		IDropTarget_Release(target);
	}

	/* A search result refuses drops on the background as well. */
	iw_drag_session search;
	wp3_new_session(&search);
	search.searching = true;
	s.item = -1;
	s.selected = false;
	target = NULL;
	IW_TEST_CHECK(ctx, iw_drop_target_shell(&host, &search, false, &target) == IW_OK && target != NULL);
	if (target != NULL)
	{
		DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
		IW_TEST_CHECK(ctx, IDropTarget_DragEnter(target, (IDataObject*)data, MK_LBUTTON, wp3_point, &effect) == S_OK);
		IW_TEST_CHECK(ctx, effect == DROPEFFECT_NONE);
		IDropTarget_Release(target);
	}

	IDataObject_Release((IDataObject*)data);
	IDropTarget_Release((IDropTarget*)target_obj);
}

/* ---- The drop source (CFolderWindowDropAdapter's IDropSource) and the drag's end ---------------------------------------- */

static void wp3_drop_source_follows_escape_and_the_buttons(iw_check_ctx* ctx)
{
	iw_drag_session session;
	wp3_new_session(&session);
	session.started = true;
	session.button_drop = MK_LBUTTON;
	session.button_cancel = MK_RBUTTON;
	IDropSource* source = NULL;
	IW_TEST_CHECK(ctx, iw_drop_source_create(&session, &source) == IW_OK && source != NULL);
	if (source == NULL) return;

	IW_TEST_CHECK(ctx, IDropSource_QueryContinueDrag(source, FALSE, MK_LBUTTON) == S_OK);
	IW_TEST_CHECK(ctx, IDropSource_QueryContinueDrag(source, FALSE, MK_RBUTTON) == DRAGDROP_S_CANCEL);
	IW_TEST_CHECK(ctx, !session.started);
	session.started = true;
	IW_TEST_CHECK(ctx, IDropSource_QueryContinueDrag(source, FALSE, 0) == DRAGDROP_S_DROP);
	IW_TEST_CHECK(ctx, IDropSource_QueryContinueDrag(source, TRUE, MK_LBUTTON) == DRAGDROP_S_CANCEL);
	IW_TEST_CHECK(ctx, !session.started);
	IW_TEST_CHECK(ctx, IDropSource_QueryContinueDrag(source, FALSE, 0) == DRAGDROP_S_CANCEL);

	/* A drag that never started is not dropped when the button is released. */
	IW_TEST_CHECK(ctx, IDropSource_GiveFeedback(source, DROPEFFECT_COPY) == S_OK);
	session.started = true;
	IW_TEST_CHECK(ctx, IDropSource_GiveFeedback(source, DROPEFFECT_COPY) == DRAGDROP_S_USEDEFAULTCURSORS);
	IDropSource_Release(source);
}

static void wp3_drop_exports_paths_from_different_folders(iw_check_ctx* ctx)
{
	const HRESULT ole = OleInitialize(NULL);
	IW_TEST_CHECK(ctx, SUCCEEDED(ole));
	if (FAILED(ole)) return;
	IDataObject* object = NULL;
	IW_TEST_CHECK(ctx, iw_drop_paths_object(IW_WSTR("C:\\one\\a.jpg\nD:\\two\\b.jpg\n\n"), &object) == S_OK);
	if (object != NULL)
	{
		FORMATETC format = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
		STGMEDIUM data = {0};
		IW_TEST_CHECK(ctx, IDataObject_GetData(object, &format, &data) == S_OK);
		if (data.tymed == TYMED_HGLOBAL)
		{
			const HDROP drop = (HDROP)data.hGlobal;
			wchar_t name[64];
			IW_TEST_CHECK(ctx, DragQueryFileW(drop, UINT_MAX, NULL, 0) == 2);
			IW_TEST_CHECK(ctx, DragQueryFileW(drop, 0, name, 64) != 0 && wcscmp(name, L"C:\\one\\a.jpg") == 0);
			IW_TEST_CHECK(ctx, DragQueryFileW(drop, 1, name, 64) != 0 && wcscmp(name, L"D:\\two\\b.jpg") == 0);
			ReleaseStgMedium(&data);
		}
		IDataObject_Release(object);
	}
	OleUninitialize();
}

static const iw_test_case wp3_com_cases[] = {
	{"EnumFormatEtcFollowsAtlNextSkipResetAndClone", wp3_enum_follows_atl_next_skip_reset_and_clone},
	{"EnumFormatEtcOwnsCopiesOfTargetDevices", wp3_enum_owns_copies_of_target_devices},
	{"DataObjectOffersNothingWithoutAPictureOrAShell", wp3_data_object_offers_nothing_without_a_picture_or_a_shell},
	{"DataObjectOffersThePictureFormatsForACachedItem", wp3_data_object_offers_the_picture_formats_for_a_cached_item},
	{"DataObjectAppendsTheShellFormatsAfterItsOwn", wp3_data_object_appends_the_shell_formats_after_its_own},
	{"DataObjectGivesADibAndAMetafileForAPicture", wp3_data_object_gives_a_dib_and_a_metafile_for_a_picture},
	{"BitmapTargetTakesADibAndRefusesTheRest", wp3_bitmap_target_takes_a_dib_and_refuses_the_rest},
	{"BitmapDropLoadsTheDibOnlyWhenCopyIsAllowed", wp3_bitmap_drop_loads_the_dib_only_when_copy_is_allowed},
	{"FolderDropMovesTheSelectionWhenNoShellTargetTakesIt", wp3_folder_drop_moves_the_selection_when_no_shell_target},
	{"FolderDropOnNothingMovesNothingWithoutADrag", wp3_folder_drop_on_nothing_moves_nothing_without_a_drag},
	{"FolderDropHandsDropsToTheShellAndNotToARefusingTarget",
     wp3_folder_hands_drops_to_the_shell_target_and_not_to_a_refusing_one},
	{"FolderOffersNoneOverASelectionWhileDraggingAndInASearch",
     wp3_folder_offers_none_over_a_selection_while_dragging_and_in_a_search},
	{"DropSourceFollowsEscapeAndTheButtons", wp3_drop_source_follows_escape_and_the_buttons},
	{"DropExportsPathsFromDifferentFolders", wp3_drop_exports_paths_from_different_folders},
};

const iw_test_suite iw2x_wp3_com = IW_TEST_SUITE("wp3 com", wp3_com_cases);
