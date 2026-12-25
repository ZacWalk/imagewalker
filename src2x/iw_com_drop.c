/* ImageWalker 2.0, 2.2 and 2.3 in C: the drop targets of the image pane, of the items pane and of the folder tree, the drop
   source and the drag itself. The reference is ViewDropTarget.h (CDropTargetImpl, the image
   pane), ViewFolderDrop.h (CFolderWindowDropAdapter, the items pane's drop target and drop source, and its OnBeginDrag) and
   shelltree.h (the tree's DragEnter, DragOver, DragLeave and Drop, which differ from the items pane where noted). Each object
   is a static vtable over a struct with an interlocked reference count, and its rules are a kind, so the image pane, the
   items pane and the tree share the COM code. */

#define COBJMACROS
#include "iw_shell.h"

#include <string.h>

#include "..\src10\iw_legacy_drag_badge.h"
#include "iw_style.h"

/* ---- The drop target ---------------------------------------------------------------------------------------------------- */

typedef struct iw_drop_target iw_drop_target;

/* The rules of one kind of target. */
typedef struct iw_drop_kind
{
	HRESULT (*enter)(iw_drop_target* target, IDataObject* data, DWORD keys, POINTL at, DWORD* effect);
	HRESULT (*over)(iw_drop_target* target, DWORD keys, POINTL at, DWORD* effect);
	HRESULT (*leave)(iw_drop_target* target);
	HRESULT (*drop)(iw_drop_target* target, IDataObject* data, DWORD keys, POINTL at, DWORD* effect);
} iw_drop_kind;

struct iw_drop_target
{
	const IDropTargetVtbl* lpVtbl;
	volatile LONG refs;
	const iw_drop_kind* kind;
	IDataObject* data;                 /* held from DragEnter until DragLeave or Drop */
	IDropTarget* shell;                /* the shell's target for the item under the drag, held (shell kinds) */
	const iw_bitmap_drop_host* bitmap; /* the bitmap kind's host */
	const iw_shell_drop_host* host;    /* the shell kinds' host */
	iw_drag_session* session;          /* the shell kinds' drag state */
};

static const FORMATETC bitmap_format = {(CLIPFORMAT)CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};

static void release_data(iw_drop_target* t)
{
	if (t->data != NULL)
	{
		IDataObject_Release(t->data);
		t->data = NULL;
	}
}

static void hold_data(iw_drop_target* t, IDataObject* data)
{
	release_data(t);
	IDataObject_AddRef(data);
	t->data = data;
}

static void hold_shell(iw_drop_target* t, IDropTarget* target)
{
	t->shell = target;
	if (t->session != NULL) t->session->shell_held = target != NULL;
}

/* Releases the shell target without a DragLeave, as the legacy's Drop did. */
static void drop_shell(iw_drop_target* t)
{
	if (t->shell != NULL) IDropTarget_Release(t->shell);
	hold_shell(t, NULL);
}

/* Tells the shell target the drag left, then releases it, as the legacy's DragLeave did. */
static void leave_shell(iw_drop_target* t)
{
	if (t->shell != NULL) IDropTarget_DragLeave(t->shell);
	drop_shell(t);
}

static void set_over(iw_drop_target* t, int32_t item)
{
	iw_drag_session* s = t->session;
	if (item == s->over_item) return;
	const int32_t from = s->over_item;
	s->over_item = item;
	t->host->over_changed(t->host->ctx, from, item);
}

/* ---- The image pane's bitmap rules (CDropTargetImpl) ------------------------------------------------------------------- */

static HRESULT bitmap_enter(iw_drop_target* t, IDataObject* data, DWORD keys, POINTL at, DWORD* effect)
{
	(void)keys;
	(void)at;
	FORMATETC format = bitmap_format;
	if (IDataObject_QueryGetData(data, &format) == S_OK)
	{
		hold_data(t, data);
		*effect = DROPEFFECT_COPY;
	}
	else
	{
		release_data(t);
		*effect = DROPEFFECT_NONE;
	}
	return S_OK;
}

static HRESULT bitmap_over(iw_drop_target* t, DWORD keys, POINTL at, DWORD* effect)
{
	(void)keys;
	(void)at;
	*effect = t->data != NULL ? DROPEFFECT_COPY : DROPEFFECT_NONE;
	return S_OK;
}

static HRESULT bitmap_leave(iw_drop_target* t)
{
	release_data(t);
	return S_OK;
}

static HRESULT bitmap_drop(iw_drop_target* t, IDataObject* data, DWORD keys, POINTL at, DWORD* effect)
{
	(void)keys;
	(void)at;
	const DWORD allowed = *effect;
	*effect = DROPEFFECT_NONE;
	release_data(t);
	if ((allowed & DROPEFFECT_COPY) == 0) return S_OK;

	FORMATETC format = bitmap_format;
	STGMEDIUM medium;
	memset(&medium, 0, sizeof medium);
	const HRESULT hr = IDataObject_GetData(data, &format, &medium);
	if (FAILED(hr)) return hr;
	if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal != NULL && t->bitmap->load(t->bitmap->ctx, medium.hGlobal))
		*effect = DROPEFFECT_COPY;
	ReleaseStgMedium(&medium);
	return S_OK;
}

static const iw_drop_kind bitmap_kind = {bitmap_enter, bitmap_over, bitmap_leave, bitmap_drop};

/* ---- The items pane's rules (CFolderWindowDropAdapter's IDropTarget) --------------------------------------------------- */

/* A drop onto the item, or onto the background, is refused while a drag from this window is over the selection, or while
   the folder is a search result. */
static bool refuses(const iw_drop_target* t, int32_t item)
{
	const iw_drag_session* s = t->session;
	return (s->dragging || s->searching) && (item == -1 || t->host->selected(t->host->ctx, item));
}

static HRESULT folder_over(iw_drop_target* t, DWORD keys, POINTL at, DWORD* effect)
{
	iw_drag_session* s = t->session;
	const iw_shell_drop_host* h = t->host;
	int32_t item = h->item_at(h->ctx, at);
	if (item != s->over_item)
	{
		if (item != -1 && h->no_drop(h->ctx, item)) item = -1;
		if (item != s->over_item)
		{
			set_over(t, item);
			leave_shell(t);
			IDropTarget* target = NULL;
			HRESULT hr = h->shell_target(h->ctx, s->over_item, &target);
			if (SUCCEEDED(hr) && target != NULL)
			{
				hold_shell(t, target);
				if (refuses(t, s->over_item)) *effect = DROPEFFECT_NONE;
				hr = IDropTarget_DragEnter(t->shell, t->data, keys, at, effect);
				if (SUCCEEDED(hr)) return hr;
				/* A target that refused the drag is not in a drag session, so it gets no DragOver or Drop. */
				drop_shell(t);
				set_over(t, -1);
			}
		}
	}

	if (t->shell != NULL)
	{
		if (refuses(t, s->over_item)) *effect = DROPEFFECT_NONE;
		return IDropTarget_DragOver(t->shell, keys, at, effect);
	}
	*effect = s->dragging ? DROPEFFECT_MOVE : DROPEFFECT_NONE;
	return S_OK;
}

static HRESULT folder_enter(iw_drop_target* t, IDataObject* data, DWORD keys, POINTL at, DWORD* effect)
{
	set_over(t, -2);
	hold_data(t, data);
	t->session->in_drag_over = true;
	return folder_over(t, keys, at, effect);
}

static HRESULT folder_leave(iw_drop_target* t)
{
	iw_drag_session* s = t->session;
	s->in_drag_over = false;
	leave_shell(t);
	release_data(t);
	if (s->over_item != -1) set_over(t, -1);
	return S_OK;
}

static HRESULT folder_drop(iw_drop_target* t, IDataObject* data, DWORD keys, POINTL at, DWORD* effect)
{
	iw_drag_session* s = t->session;
	if (t->shell != NULL)
	{
		const HRESULT hr = IDropTarget_Drop(t->shell, data, keys, at, effect);
		s->in_drag_over = false;
		drop_shell(t);
		release_data(t);
		if (s->over_item != -1) set_over(t, -1);
		return hr;
	}
	if (s->over_item != -1 && s->dragging)
	{
		/* A drag of this window's own items onto one of them moves the selection there. */
		t->host->move_selection(t->host->ctx, s->over_item);
		folder_leave(t);
		t->host->repaint(t->host->ctx);
		return S_OK;
	}
	return folder_leave(t);
}

static const iw_drop_kind folder_kind = {folder_enter, folder_over, folder_leave, folder_drop};

/* ---- The folder tree's rules (shelltree.h) ------------------------------------------------------------------------------ */

/* The tree has no internal moves or refusals. A shell target that refuses the drag is released without a DragLeave and
   gets no DragOver or Drop; the item stays highlighted, and the drag shows no effect until it reaches another item. */
static HRESULT tree_over(iw_drop_target* t, DWORD keys, POINTL at, DWORD* effect)
{
	iw_drag_session* s = t->session;
	const iw_shell_drop_host* h = t->host;
	const int32_t item = h->item_at(h->ctx, at);
	if (item != s->over_item)
	{
		set_over(t, item);
		leave_shell(t);
		if (item != -1)
		{
			IDropTarget* target = NULL;
			if (SUCCEEDED(h->shell_target(h->ctx, item, &target)) && target != NULL) hold_shell(t, target);
		}
		if (t->shell != NULL)
		{
			const HRESULT hr = IDropTarget_DragEnter(t->shell, t->data, keys, at, effect);
			if (SUCCEEDED(hr)) return hr;
			drop_shell(t);
		}
	}
	if (t->shell != NULL) return IDropTarget_DragOver(t->shell, keys, at, effect);
	*effect = DROPEFFECT_NONE;
	return S_OK;
}

static HRESULT tree_enter(iw_drop_target* t, IDataObject* data, DWORD keys, POINTL at, DWORD* effect)
{
	t->session->over_item = -1;
	hold_data(t, data);
	return tree_over(t, keys, at, effect);
}

static HRESULT tree_leave(iw_drop_target* t)
{
	leave_shell(t);
	release_data(t);
	if (t->session->over_item != -1) set_over(t, -1);
	return S_OK;
}

static HRESULT tree_drop(iw_drop_target* t, IDataObject* data, DWORD keys, POINTL at, DWORD* effect)
{
	HRESULT hr = S_OK;
	if (t->shell != NULL)
	{
		hr = IDropTarget_Drop(t->shell, data, keys, at, effect);
		drop_shell(t);
	}
	else
	{
		*effect = DROPEFFECT_NONE;
	}
	release_data(t);
	if (t->session->over_item != -1) set_over(t, -1);
	return hr;
}

static const iw_drop_kind tree_kind = {tree_enter, tree_over, tree_leave, tree_drop};

/* ---- The vtable -------------------------------------------------------------------------------------------------------- */

static HRESULT STDMETHODCALLTYPE target_QueryInterface(IDropTarget* self, REFIID riid, void** out)
{
	if (out == NULL) return E_POINTER;
	*out = NULL;
	if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropTarget))
	{
		*out = self;
		IDropTarget_AddRef(self);
		return S_OK;
	}
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE target_AddRef(IDropTarget* self)
{
	return (ULONG)InterlockedIncrement(&((iw_drop_target*)self)->refs);
}

static ULONG STDMETHODCALLTYPE target_Release(IDropTarget* self)
{
	iw_drop_target* t = (iw_drop_target*)self;
	const LONG n = InterlockedDecrement(&t->refs);
	if (n == 0)
	{
		drop_shell(t);
		release_data(t);
		iw_mem_free(t);
	}
	return (ULONG)n;
}

static HRESULT STDMETHODCALLTYPE target_DragEnter(IDropTarget* self, IDataObject* data, DWORD keys, POINTL at,
                                                  DWORD* effect)
{
	iw_drop_target* t = (iw_drop_target*)self;
	return t->kind->enter(t, data, keys, at, effect);
}

static HRESULT STDMETHODCALLTYPE target_DragOver(IDropTarget* self, DWORD keys, POINTL at, DWORD* effect)
{
	iw_drop_target* t = (iw_drop_target*)self;
	return t->kind->over(t, keys, at, effect);
}

static HRESULT STDMETHODCALLTYPE target_DragLeave(IDropTarget* self)
{
	iw_drop_target* t = (iw_drop_target*)self;
	return t->kind->leave(t);
}

static HRESULT STDMETHODCALLTYPE target_Drop(IDropTarget* self, IDataObject* data, DWORD keys, POINTL at, DWORD* effect)
{
	iw_drop_target* t = (iw_drop_target*)self;
	return t->kind->drop(t, data, keys, at, effect);
}

static const IDropTargetVtbl target_vtbl = {target_QueryInterface, target_AddRef,    target_Release, target_DragEnter,
                                            target_DragOver,       target_DragLeave, target_Drop};

iw_status iw_drop_target_bitmap(const iw_bitmap_drop_host* host, IDropTarget** out)
{
	*out = NULL;
	IW_CHECK(host != NULL && host->load != NULL);
	iw_drop_target* t = (iw_drop_target*)iw_mem_alloc(sizeof *t);
	if (t == NULL) return IW_FAILED;
	t->lpVtbl = &target_vtbl;
	t->refs = 1;
	t->kind = &bitmap_kind;
	t->bitmap = host;
	*out = (IDropTarget*)t;
	return IW_OK;
}

iw_status iw_drop_target_shell(const iw_shell_drop_host* host, iw_drag_session* session, bool tree, IDropTarget** out)
{
	*out = NULL;
	IW_CHECK(host != NULL && session != NULL);
	IW_CHECK(host->item_at != NULL && host->no_drop != NULL && host->selected != NULL);
	IW_CHECK(host->shell_target != NULL && host->over_changed != NULL && host->move_selection != NULL);
	IW_CHECK(host->repaint != NULL);
	iw_drop_target* t = (iw_drop_target*)iw_mem_alloc(sizeof *t);
	if (t == NULL) return IW_FAILED;
	t->lpVtbl = &target_vtbl;
	t->refs = 1;
	t->kind = tree ? &tree_kind : &folder_kind;
	t->host = host;
	t->session = session;
	*out = (IDropTarget*)t;
	return IW_OK;
}

bool iw_drop_register(HWND window, IDropTarget* target, bool lock_external)
{
	IW_CHECK(target != NULL);
	if (lock_external && CoLockObjectExternal((IUnknown*)target, TRUE, FALSE) != S_OK)
	{
		IDropTarget_Release(target);
		return false;
	}
	if (RegisterDragDrop(window, target) != S_OK)
	{
		if (lock_external) CoLockObjectExternal((IUnknown*)target, FALSE, FALSE);
		IDropTarget_Release(target);
		return false;
	}
	IDropTarget_Release(target);
	return true;
}

void iw_drop_revoke(HWND window, IDropTarget* target, bool lock_external)
{
	/* The lock goes first: RevokeDragDrop releases the registration's reference, which may free the target. */
	if (lock_external) CoLockObjectExternal((IUnknown*)target, FALSE, FALSE);
	RevokeDragDrop(window);
}

/* ---- The drop source --------------------------------------------------------------------------------------------------- */

typedef struct iw_drop_source
{
	const IDropSourceVtbl* lpVtbl;
	volatile LONG refs;
	iw_drag_session* session;
} iw_drop_source;

static HRESULT STDMETHODCALLTYPE source_QueryInterface(IDropSource* self, REFIID riid, void** out)
{
	if (out == NULL) return E_POINTER;
	*out = NULL;
	if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropSource))
	{
		*out = self;
		IDropSource_AddRef(self);
		return S_OK;
	}
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE source_AddRef(IDropSource* self)
{
	return (ULONG)InterlockedIncrement(&((iw_drop_source*)self)->refs);
}

static ULONG STDMETHODCALLTYPE source_Release(IDropSource* self)
{
	iw_drop_source* source = (iw_drop_source*)self;
	const LONG n = InterlockedDecrement(&source->refs);
	if (n == 0) iw_mem_free(source);
	return (ULONG)n;
}

static HRESULT STDMETHODCALLTYPE source_QueryContinueDrag(IDropSource* self, BOOL escape, DWORD keys)
{
	iw_drag_session* s = ((iw_drop_source*)self)->session;
	if (escape || (keys & s->button_cancel) != 0)
	{
		s->started = false;
		return DRAGDROP_S_CANCEL;
	}
	if ((keys & s->button_drop) == 0) return s->started ? DRAGDROP_S_DROP : DRAGDROP_S_CANCEL;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE source_GiveFeedback(IDropSource* self, DWORD effect)
{
	(void)effect;
	const iw_drag_session* s = ((iw_drop_source*)self)->session;
	iw_legacy_drag_badge_follow(s->badge);
	if (s->started && !s->shell_held && s->over_item != -1 && s->dragging)
	{
		SetCursor(iw_style_cursor(IW_CURSOR_INSERT));
		return S_OK;
	}
	return s->started ? DRAGDROP_S_USEDEFAULTCURSORS : S_OK;
}

static const IDropSourceVtbl source_vtbl = {source_QueryInterface, source_AddRef, source_Release,
                                            source_QueryContinueDrag, source_GiveFeedback};

iw_status iw_drop_source_create(iw_drag_session* session, IDropSource** out)
{
	*out = NULL;
	iw_drop_source* source = (iw_drop_source*)iw_mem_alloc(sizeof *source);
	if (source == NULL) return IW_FAILED;
	source->lpVtbl = &source_vtbl;
	source->refs = 1;
	source->session = session;
	*out = (IDropSource*)source;
	return IW_OK;
}

/* ---- The drag ------------------------------------------------------------------------------------------------------------ */

HRESULT iw_drag_run(iw_drag_session* session, IDataObject* data, DWORD* effect)
{
	*effect = DROPEFFECT_NONE;
	IDropSource* source = NULL;
	if (iw_drop_source_create(session, &source) != IW_OK) return E_OUTOFMEMORY;
	session->dragging = true;
	const HRESULT hr = DoDragDrop(data, source, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, effect);
	session->dragging = false;
	IDropSource_Release(source);
	return hr;
}

HRESULT iw_drop_paths_object(iw_wstring list, IDataObject** out)
{
	*out = NULL;
	if (list.len < 3 || list.p == NULL || list.p[list.len - 2] != L'\n' || list.p[list.len - 1] != L'\n' ||
	    list.len > (SIZE_MAX - sizeof(DROPFILES)) / sizeof(wchar_t))
		return E_INVALIDARG;
	for (size_t i = 0; i < list.len - 1; ++i)
	{
		if (list.p[i] == 0 || (list.p[i] == L'\n' && (i == 0 || list.p[i - 1] == L'\n'))) return E_INVALIDARG;
	}
	IDataObject* object = NULL;
	HRESULT hr = SHCreateDataObject(NULL, 0, NULL, NULL, &IID_IDataObject, (void**)&object);
	if (FAILED(hr)) return hr;
	HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, sizeof(DROPFILES) + list.len * sizeof(wchar_t));
	DROPFILES* header = memory != NULL ? GlobalLock(memory) : NULL;
	if (header == NULL)
	{
		if (memory != NULL) GlobalFree(memory);
		IDataObject_Release(object);
		return E_OUTOFMEMORY;
	}
	*header = (DROPFILES){.pFiles = sizeof *header, .fWide = TRUE};
	wchar_t* text = (wchar_t*)(header + 1);
	for (size_t i = 0; i < list.len; ++i) text[i] = list.p[i] == L'\n' ? L'\0' : list.p[i];
	(void)GlobalUnlock(memory);
	FORMATETC format = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
	STGMEDIUM data = {.tymed = TYMED_HGLOBAL, .hGlobal = memory};
	hr = IDataObject_SetData(object, &format, &data, TRUE);
	if (FAILED(hr))
	{
		GlobalFree(memory);
		IDataObject_Release(object);
		return hr;
	}
	*out = object;
	return S_OK;
}
