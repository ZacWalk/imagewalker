/* ImageWalker 2.0, 2.2 and 2.3 in C: the open folder, its items and their order, selection and focus, the thumbnails in their
   pools, the search state. The rules are the legacy's ViewModelItems.cpp, ViewModelFolder.h and ViewModelSearch.h, each cited at
   its function. The threads that fill the listing are in iw_folder_workers.c; this file is the only writer of the listing. */

#define COBJMACROS
#include "iw_app.h"
#include "iw_folder.h"
#include "iw_shell.h"

#include <limits.h>
#include <stddef.h>
#include <string.h>
#include <windows.h>
#include <shlguid.h>
#include <shlobj.h>

/* The arenas of a folder grow in chunks of this size. */
#define FOLDER_ARENA_CHUNK (64u * 1024u)
/* The first capacity of a listing, in items. */
#define FOLDER_INITIAL_ITEMS 64u

static volatile LONG item_hash_counter;

static uint32_t next_item_hash(void)
{
	return (uint32_t)InterlockedIncrement(&item_hash_counter);
}

static bool item_is_folder(const iw_item* item)
{
	return (item->shell_attributes & SFGAO_FOLDER) != 0;
}

static bool item_is_image(const iw_item* item)
{
	return (item->flags & IW_ITEM_IMAGE) != 0 && !item_is_folder(item);
}

static bool item_can_load(const iw_item* item)
{
	return (item->flags & (IW_ITEM_LOADED | IW_ITEM_LOADING)) == 0;
}

static bool item_is_offline(const iw_item* item)
{
	return (item->file_attributes &
	        (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) != 0;
}

static uint64_t filetime_value(const FILETIME* ft)
{
	return ((uint64_t)ft->dwHighDateTime << 32) | (uint64_t)ft->dwLowDateTime;
}

static void set_error(iw_error* error, iw_status status, const char* text)
{
	iw_error_set(error, status, text);
}

/* A hash of a name that agrees with the shell's comparison of names: each character is folded to upper case as CharUpperW folds
   it, so two names that IShellFolder::CompareIDs equates share a bucket. The bucket only narrows the candidates; CompareIDs
   decides. */
static uint32_t name_bucket(iw_wstring name)
{
	uint32_t hash = 2166136261u;
	size_t i;
	for (i = 0; i < name.len; ++i)
	{
		const uint32_t upper = (uint32_t)(UINT_PTR)CharUpperW((LPWSTR)(UINT_PTR)name.p[i]) & 0xFFFFu;
		hash ^= upper;
		hash *= 16777619u;
	}
	return hash;
}

/* ---- Comparison (ViewModelItems.cpp: FolderItem::Compare*, CCompare*<bReverse>, SortThumbs) --------------------------- */

/* IShellFolder::CompareIDs on the names: the low word of the result, read as a short (SCODE_CODE). */
static int compare_names(IShellFolder* parent, const iw_item* a, const iw_item* b)
{
	HRESULT hr;
	if (parent == NULL || a->pidl == NULL || b->pidl == NULL) return 0;
	hr = IShellFolder_CompareIDs(parent, 0, a->pidl, b->pidl);
	if (FAILED(hr)) return 0;
	return (int)(int16_t)(uint16_t)((uint32_t)hr & 0xFFFFu);
}

int iw_item_compare(IShellFolder* parent, const iw_item* a, const iw_item* b, iw_sort_key key)
{
	const bool folder = item_is_folder(a) || item_is_folder(b);
	int i;

	switch (key)
	{
	case IW_SORT_TYPE:
		i = a->extension_key < b->extension_key ? -1 : (a->extension_key > b->extension_key ? 1 : 0);
		break;
	case IW_SORT_SIZE: i = a->size < b->size ? -1 : (a->size > b->size ? 1 : 0); break;
	case IW_SORT_MODIFIED:
	case IW_SORT_MODIFIED_TIME:
		i = a->last_write_time < b->last_write_time ? -1 : (a->last_write_time > b->last_write_time ? 1 : 0);
		break;
	case IW_SORT_CREATED:
	case IW_SORT_CREATED_TIME:
		i = a->creation_time < b->creation_time ? -1 : (a->creation_time > b->creation_time ? 1 : 0);
		break;
	case IW_SORT_DATE_TAKEN:
	{
		/* GetTakenTime: the picture's date, else the creation time */
		const uint64_t taken_a = a->date_taken != 0 ? a->date_taken : a->creation_time;
		const uint64_t taken_b = b->date_taken != 0 ? b->date_taken : b->creation_time;
		i = taken_a < taken_b ? -1 : (taken_a > taken_b ? 1 : 0);
		break;
	}
	case IW_SORT_WIDTH: return (int)((int64_t)a->width - (int64_t)b->width);
	case IW_SORT_HEIGHT: return (int)((int64_t)a->height - (int64_t)b->height);
	case IW_SORT_NAME:
	case IW_SORT_PATH:
	case IW_SORT_DEPTH:
	default: return compare_names(parent, a, b);
	}
	if (i == 0 || folder) return compare_names(parent, a, b);
	return i;
}

typedef struct sort_run
{
	IShellFolder* parent;
	iw_sort_key key;
	bool ascending;
} sort_run;

/* SortThumbs' predicate: (bReverse ? -i : i) < 0. */
static bool sort_less(const sort_run* run, const iw_item* a, const iw_item* b)
{
	const int c = iw_item_compare(run->parent, a, b, run->key);
	return (run->ascending ? c : -c) < 0;
}

static void swap_items(iw_item* a, iw_item* b)
{
	iw_item t = *a;
	*a = *b;
	*b = t;
}

/* The sort is the MSVC STL 14.52 std::sort, ported step for step (<algorithm>: _Sort_unchecked, _Insertion_sort_unchecked,
   _Partition_by_median_guess_unchecked and the heap routines of __msvc_heap_algorithms.hpp). Equal keys keep the order the legacy
   gave them only if the same algorithm runs over the same sequence, so the port is exact, not a stable sort. Insertion sort up to
   32 items; median of three, or Tukey's ninther above 40, for the pivot; heap sort once the divisions run out. */
enum
{
	SORT_INSERTION_MAX = 32
};

static void insertion_sort(const sort_run* run, iw_item* first, iw_item* last)
{
	iw_item* mid;
	if (first == last) return;
	for (mid = first; ++mid != last;)
	{
		iw_item val = *mid;
		iw_item* hole = mid;

		if (sort_less(run, &val, first))
		{
			iw_item* p;
			for (p = mid; p != first; --p) *p = *(p - 1);
			*first = val;
		}
		else
		{
			iw_item* prev = hole;
			while (sort_less(run, &val, --prev))
			{
				*hole = *prev;
				hole = prev;
			}
			*hole = val;
		}
	}
}

static void med3(const sort_run* run, iw_item* first, iw_item* mid, iw_item* last)
{
	if (sort_less(run, mid, first)) swap_items(mid, first);
	if (sort_less(run, last, mid))
	{
		swap_items(last, mid);
		if (sort_less(run, mid, first)) swap_items(mid, first);
	}
}

/* last is the inclusive end, as the STL passes it. */
static void guess_median(const sort_run* run, iw_item* first, iw_item* mid, iw_item* last)
{
	const ptrdiff_t count = last - first;
	if (40 < count)
	{
		const ptrdiff_t step = (count + 1) >> 3;
		const ptrdiff_t two_step = step << 1;
		med3(run, first, first + step, first + two_step);
		med3(run, mid - step, mid, mid + step);
		med3(run, last - two_step, last - step, last);
		med3(run, first + step, mid, last - step);
	}
	else
	{
		med3(run, first, mid, last);
	}
}

typedef struct partition_result
{
	iw_item* first;
	iw_item* second;
} partition_result;

static partition_result partition_by_pivot(const sort_run* run, iw_item* first, iw_item* pfirst, iw_item* last)
{
	iw_item* plast = pfirst + 1;
	iw_item* gfirst;
	iw_item* glast;
	partition_result done;

	while (first < pfirst && !sort_less(run, pfirst - 1, pfirst) && !sort_less(run, pfirst, pfirst - 1)) --pfirst;
	while (plast < last && !sort_less(run, plast, pfirst) && !sort_less(run, pfirst, plast)) ++plast;

	gfirst = plast;
	glast = pfirst;

	for (;;)
	{
		iw_item* glast_prev;

		for (; gfirst < last; ++gfirst)
		{
			if (sort_less(run, pfirst, gfirst))
			{
				continue;
			}
			else if (sort_less(run, gfirst, pfirst))
			{
				break;
			}
			else if (plast != gfirst)
			{
				swap_items(plast, gfirst);
				++plast;
			}
			else
			{
				++plast;
			}
		}

		for (; first < glast; --glast)
		{
			glast_prev = glast - 1;
			if (sort_less(run, glast_prev, pfirst))
			{
				continue;
			}
			else if (sort_less(run, pfirst, glast_prev))
			{
				break;
			}
			else if (--pfirst != glast_prev)
			{
				swap_items(pfirst, glast_prev);
			}
		}

		if (glast == first && gfirst == last)
		{
			done.first = pfirst;
			done.second = plast;
			return done;
		}

		if (glast == first)
		{
			if (plast != gfirst) swap_items(pfirst, plast);
			++plast;
			swap_items(pfirst, gfirst);
			++pfirst;
			++gfirst;
		}
		else if (gfirst == last)
		{
			if (--glast != --pfirst) swap_items(glast, pfirst);
			swap_items(pfirst, --plast);
		}
		else
		{
			swap_items(gfirst, --glast);
			++gfirst;
		}
	}
}

static partition_result partition_by_median_guess(const sort_run* run, iw_item* first, iw_item* last)
{
	iw_item* mid = first + ((last - first) >> 1);
	guess_median(run, first, mid, last - 1);
	return partition_by_pivot(run, first, mid, last);
}

static void push_heap_by_index(const sort_run* run, iw_item* first, ptrdiff_t hole, ptrdiff_t top, const iw_item* val)
{
	ptrdiff_t idx = (hole - 1) >> 1;
	while (top < hole && sort_less(run, &first[idx], val))
	{
		first[hole] = first[idx];
		hole = idx;
		idx = (hole - 1) >> 1;
	}
	first[hole] = *val;
}

static void pop_heap_hole_by_index(const sort_run* run, iw_item* first, ptrdiff_t hole, ptrdiff_t bottom,
                                   const iw_item* val)
{
	const ptrdiff_t top = hole;
	ptrdiff_t idx = hole;
	const ptrdiff_t max_sequence_non_leaf = (bottom - 1) >> 1;

	while (idx < max_sequence_non_leaf)
	{
		idx = 2 * idx + 2;
		if (sort_less(run, &first[idx], &first[idx - 1])) --idx;
		first[hole] = first[idx];
		hole = idx;
	}

	if (idx == max_sequence_non_leaf && bottom % 2 == 0)
	{
		first[hole] = first[bottom - 1];
		hole = bottom - 1;
	}

	push_heap_by_index(run, first, hole, top, val);
}

static void pop_heap_unchecked(const sort_run* run, iw_item* first, iw_item* last)
{
	iw_item val;
	if (last - first < 2) return;
	--last;
	val = *last;
	*last = *first;
	pop_heap_hole_by_index(run, first, 0, last - first, &val);
}

static void sort_heap_unchecked(const sort_run* run, iw_item* first, iw_item* last)
{
	for (; last - first >= 2; --last) pop_heap_unchecked(run, first, last);
}

static void make_heap_unchecked(const sort_run* run, iw_item* first, iw_item* last)
{
	const ptrdiff_t bottom = last - first;
	ptrdiff_t hole;
	for (hole = bottom >> 1; hole > 0;)
	{
		iw_item val;
		--hole;
		val = first[hole];
		pop_heap_hole_by_index(run, first, hole, bottom, &val);
	}
}

static void sort_unchecked(const sort_run* run, iw_item* first, iw_item* last, ptrdiff_t ideal)
{
	for (;;)
	{
		partition_result mid;

		if (last - first <= SORT_INSERTION_MAX)
		{
			insertion_sort(run, first, last);
			return;
		}

		if (ideal <= 0)
		{
			make_heap_unchecked(run, first, last);
			sort_heap_unchecked(run, first, last);
			return;
		}

		mid = partition_by_median_guess(run, first, last);
		ideal = (ideal >> 1) + (ideal >> 2);

		if (mid.first - first < last - mid.second)
		{
			sort_unchecked(run, first, mid.first, ideal);
			first = mid.second;
		}
		else
		{
			sort_unchecked(run, mid.second, last, ideal);
			last = mid.first;
		}
	}
}

/* ---- Items: reading, copying and releasing ----------------------------------------------------------------------------- */

void iw_folder_item_release(iw_item* item)
{
	if (item->pidl != NULL) iw_pidl_free(item->pidl);
	if (item->parent != NULL) IShellFolder_Release(item->parent);
	item->pidl = NULL;
	item->parent = NULL;
}

/* Releases what an item holds outside its arena: its thumbnail's slot, its PIDL and its parent. Under the lock. */
static void drop_item_locked(iw_folder_state* state, iw_item* item)
{
	if (item->thumb_slot != IW_SLOT_NONE) iw_pool_release(&state->thumbs[item->thumb.pool], item->thumb_slot);
	item->thumb_slot = IW_SLOT_NONE;
	iw_folder_item_release(item);
}

static void drop_all_items_locked(iw_folder_state* state)
{
	size_t i;
	for (i = 0; i < state->item_count; ++i) drop_item_locked(state, &state->items[i]);
	state->items = NULL;
	state->item_count = 0;
	state->item_capacity = 0;
}

/* Copies the four names and the tags of item into a. False when a refuses them. */
static bool copy_item_strings(iw_item* item, iw_arena* a)
{
	item->name = iw_arena_wstring(a, item->name);
	item->path = iw_arena_wstring(a, item->path);
	item->display_name = iw_arena_wstring(a, item->display_name);
	item->display_path = iw_arena_wstring(a, item->display_path);
	item->tags = iw_arena_wstring(a, item->tags);
	return !a->failed;
}

bool iw_folder_item_read(iw_item* item, iw_arena* a, IShellFolder* parent, LPITEMIDLIST pidl)
{
	LPCITEMIDLIST child = pidl;
	SFGAOF removable = SFGAO_REMOVABLE;
	HRESULT hr;

	memset(item, 0, sizeof *item);
	item->image_index = -1;
	item->thumb_slot = IW_SLOT_NONE;
	item->hash_code = next_item_hash();
	item->name = iw_shell_name(a, parent, pidl, SHGDN_FORPARSING | SHGDN_INFOLDER);
	item->path = iw_shell_name(a, parent, pidl, SHGDN_FORPARSING);
	item->display_name = iw_shell_name(a, parent, pidl, SHGDN_NORMAL | SHGDN_INFOLDER);
	item->display_path = iw_shell_name(a, parent, pidl, SHGDN_NORMAL);
	if (a->failed) return false;

	/* RefreshItem: a removable folder is a folder and nothing else. Anything else asks for its link, folder and file system bits;
	   an item the shell refuses is skipped by the caller. */
	hr = IShellFolder_GetAttributesOf(parent, 1, &child, &removable);
	if (SUCCEEDED(hr) && (removable & SFGAO_REMOVABLE) != 0)
	{
		item->shell_attributes = SFGAO_REMOVABLE | SFGAO_FOLDER;
	}
	else
	{
		SFGAOF attributes = SFGAO_LINK | SFGAO_FOLDER | SFGAO_FILESYSTEM | SFGAO_GHOSTED;
		hr = IShellFolder_GetAttributesOf(parent, 1, &child, &attributes);
		item->shell_attributes = FAILED(hr) ? 0u : (uint32_t)attributes;
	}
	if (FAILED(hr)) return false;

	if ((item->shell_attributes & SFGAO_FILESYSTEM) != 0)
	{
		WIN32_FIND_DATAW find;
		memset(&find, 0, sizeof find);
		if (SUCCEEDED(SHGetDataFromIDListW(parent, pidl, SHGDFIL_FINDDATA, &find, (int)sizeof find)))
		{
			item->creation_time = filetime_value(&find.ftCreationTime);
			item->last_write_time = filetime_value(&find.ftLastWriteTime);
			item->size = ((uint64_t)find.nFileSizeHigh << 32) | (uint64_t)find.nFileSizeLow;
			item->file_attributes = find.dwFileAttributes;
		}
		if (item->creation_time == 0 || item->last_write_time == 0)
		{
			WIN32_FIND_DATAW ffd;
			HANDLE found = FindFirstFileW(item->path.p, &ffd);
			if (found != INVALID_HANDLE_VALUE)
			{
				item->creation_time = filetime_value(&ffd.ftCreationTime);
				item->last_write_time = filetime_value(&ffd.ftLastWriteTime);
				FindClose(found);
			}
		}
	}

	item->extension_key = iw_shell_extension_key(item->name);
	item->image_index = iw_shell_file_icon(a, item->path);
	if (a->failed) return false;

	item->pidl = pidl;
	item->parent = parent;
	IShellFolder_AddRef(parent);
	return true;
}

/* A candidate or a listing item moved into arena a: its strings are copied, and its PIDL and parent move with it. False, with src
   still holding them, when a refuses the copy. */
static bool item_move(iw_item* dst, iw_arena* a, iw_item* src)
{
	iw_item copy = *src;
	if (!copy_item_strings(&copy, a)) return false;
	copy.pidl = src->pidl;
	copy.parent = src->parent;
	src->pidl = NULL;
	src->parent = NULL;
	*dst = copy;
	return true;
}

/* ResolveLink (shell.h): the shell link's target as an absolute PIDL the caller frees. The link is loaded from the item's storage,
   or else from its parsing name, as the legacy loads it. */
static HRESULT resolve_link(IShellFolder* parent, LPCITEMIDLIST child, LPITEMIDLIST* target)
{
	iw_arena scratch;
	IStream* stream = NULL;
	IShellLinkW* link = NULL;
	IPersistStream* persist = NULL;
	HRESULT hr;

	*target = NULL;
	hr = IShellFolder_BindToStorage(parent, child, NULL, &IID_IStream, (void**)&stream);
	if (FAILED(hr)) return hr;

	hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void**)&link);
	if (SUCCEEDED(hr))
	{
		hr = IShellLinkW_QueryInterface(link, &IID_IPersistStream, (void**)&persist);
		if (SUCCEEDED(hr))
		{
			hr = IPersistStream_Load(persist, stream);
			IPersistStream_Release(persist);
		}
		else
		{
			hr = E_FAIL;
		}

		if (FAILED(hr))
		{
			IPersistFile* file = NULL;
			iw_wstring name;
			iw_arena_init_growable(&scratch, 4096);
			name = iw_shell_name(&scratch, parent, child, SHGDN_FORPARSING);
			if (name.len != 0 && SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void**)&file)))
			{
				hr = IPersistFile_Load(file, name.p, STGM_READ);
				IPersistFile_Release(file);
			}
			iw_arena_free(&scratch);
		}

		if (SUCCEEDED(hr))
		{
			LPITEMIDLIST pidl = NULL;
			hr = IShellLinkW_GetIDList(link, &pidl);
			if (SUCCEEDED(hr) && pidl != NULL) *target = pidl;
			else if (SUCCEEDED(hr)) hr = E_FAIL;
		}
		IShellLinkW_Release(link);
	}
	IStream_Release(stream);
	return hr;
}

/* ---- Listing builds: a listing is read without the lock, then installed under it ---------------------------------------- */

typedef struct listing_build
{
	iw_arena arena;
	iw_item* items;
	size_t count;
	size_t capacity;
} listing_build;

static void build_begin(listing_build* build)
{
	memset(build, 0, sizeof *build);
	iw_arena_init_growable(&build->arena, FOLDER_ARENA_CHUNK);
}

/* Releases the PIDLs and references of the items a build still holds, when the build is not installed. */
static void build_release_items(listing_build* build)
{
	size_t i;
	for (i = 0; i < build->count; ++i) iw_folder_item_release(&build->items[i]);
	build->count = 0;
}

static void build_end(listing_build* build)
{
	build_release_items(build);
	iw_arena_free(&build->arena);
	memset(build, 0, sizeof *build);
}

static bool build_reserve(listing_build* build, size_t needed)
{
	size_t capacity;
	size_t bytes;
	void* grown;

	if (needed <= build->capacity) return true;
	capacity = build->capacity == 0 ? FOLDER_INITIAL_ITEMS : build->capacity * 2;
	if (capacity < needed) capacity = needed;
	if (!iw_mul_size(capacity, sizeof(iw_item), &bytes)) return false;
	grown = iw_arena_grow(&build->arena, build->items, build->capacity * sizeof(iw_item), bytes, _Alignof(iw_item));
	if (grown == NULL) return false;
	build->items = (iw_item*)grown;
	build->capacity = capacity;
	return true;
}

typedef struct enumerate_context
{
	listing_build* build;
	IShellFolder* parent;
	bool failed;
} enumerate_context;

/* One child of the folder (the legacy's Refresh loop body): an item the shell reads joins the build, and one it refuses is skipped.
   The visitor owns child, so it is freed here unless the item keeps it. */
static bool enumerate_visit(void* ctx, LPITEMIDLIST child)
{
	enumerate_context* context = (enumerate_context*)ctx;
	listing_build* build = context->build;
	iw_item item;

	if (!build_reserve(build, build->count + 1))
	{
		iw_pidl_free(child);
		context->failed = true;
		return false;
	}
	if (iw_folder_item_read(&item, &build->arena, context->parent, child))
	{
		build->items[build->count++] = item;
	}
	else
	{
		iw_pidl_free(child);
	}
	return true;
}

/* The folder's files and folders, with hidden items when the settings say so (Folder::Refresh's enumeration). */
static iw_status enumerate_listing(IShellFolder* shell, listing_build* build)
{
	enumerate_context context;
	iw_status status;

	context.build = build;
	context.parent = shell;
	context.failed = false;
	status = iw_shell_enumerate(shell, false, app.settings.defaults.hidden, enumerate_visit, &context);
	if (status != IW_OK) return status;
	return context.failed ? IW_FAILED : IW_OK;
}

/* ---- Thumbnail box, counts, focus and selection flags ------------------------------------------------------------------ */

/* Frees the pools and makes them for the box, which clears every item's thumbnail. Under the lock. */
static void set_box_locked(iw_folder_state* state, int32_t box_width, int32_t box_height)
{
	state->box_width = box_width;
	state->box_height = box_height;
	if (!iw_folder_thumbs_init(state, box_width, box_height))
		iw_log_warn(&app.log, IW_WSTR("Could not size the thumbnail cache"));
	state->load_cursor = 0;
	state->evict_cursor = 0;
}

static void settings_box(int32_t* box_width, int32_t* box_height)
{
	*box_width = app.settings.defaults.thumb_cx;
	*box_height = app.settings.defaults.thumb_cy;
}

static size_t count_loaded_locked(const iw_folder_state* state)
{
	size_t i;
	size_t n = 0;
	for (i = 0; i < state->item_count; ++i)
		if ((state->items[i].flags & IW_ITEM_LOADED) != 0) ++n;
	return n;
}

static size_t count_images_locked(const iw_folder_state* state)
{
	size_t i;
	size_t n = 0;
	for (i = 0; i < state->item_count; ++i)
		if (item_is_image(&state->items[i])) ++n;
	return n;
}

static void update_selection_locked(iw_folder_state* state)
{
	size_t i;
	state->selection_level = 0;
	for (i = 0; i < state->item_count; ++i)
	{
		if ((state->items[i].flags & IW_ITEM_SELECTED) != 0 && ++state->selection_level == 2) return;
	}
}

/* WriteFocus: the focus index marks its item, and no other item keeps the marker. Returns the index. */
static int32_t write_focus_locked(iw_folder_state* state)
{
	const int32_t focus = state->focus_index;
	if (focus != -1)
	{
		size_t i;
		for (i = 0; i < state->item_count; ++i) state->items[i].flags &= ~(uint32_t)IW_ITEM_FOCUS;
		if (focus >= 0 && (size_t)focus < state->item_count) state->items[focus].flags |= IW_ITEM_FOCUS;
	}
	return focus;
}

/* ReadFocus: the index of the first marked item, whose marker is cleared; -1 when none is marked. */
static int32_t read_focus_locked(iw_folder_state* state)
{
	size_t i;
	for (i = 0; i < state->item_count; ++i)
	{
		if ((state->items[i].flags & IW_ITEM_FOCUS) != 0)
		{
			state->items[i].flags &= ~(uint32_t)IW_ITEM_FOCUS;
			return (int32_t)i;
		}
	}
	return -1;
}

/* Folder::Sort(key, asc): the items are put in order by the key and the direction. */
static void sort_items_locked(iw_folder_state* state)
{
	sort_run run;
	run.parent = state->shell;
	run.key = (iw_sort_key)state->sort_key;
	run.ascending = state->ascending;
	if (state->item_count >= 2)
		sort_unchecked(&run, state->items, state->items + state->item_count, (ptrdiff_t)state->item_count);
}

/* FolderState::Sort: the focus stays on its item across the sort. */
static void sort_now_locked(iw_folder_state* state)
{
	int32_t new_focus;
	write_focus_locked(state);
	sort_items_locked(state);
	update_selection_locked(state);
	new_focus = read_focus_locked(state);
	if (new_focus != -1) state->focus_index = new_focus;
}

static void reset_counters_locked(iw_folder_state* state)
{
	state->loaded_count = count_loaded_locked(state);
	state->image_count = count_images_locked(state);
	state->time_last = GetTickCount();
	state->time_first = state->time_last;
	state->time_remaining = INT32_MAX;
	state->load_cursor = 0;
}

/* StopLoadingThumbs (Abort): the thumbnail pass stops, a pending search is dropped, and search mode ends when it was on. */
static bool stop_work_locked(iw_folder_state* state)
{
	bool left;
	iw_flag_set(&state->abort, true);
	state->search_pending = false;
	left = state->search_mode;
	if (left)
	{
		state->search_mode = false;
		state->searching = false;
		++state->search_generation;
	}
	return left;
}

/* ---- Opening ------------------------------------------------------------------------------------------------------------- */

/* The folder's identity: its file system path when it has one, else its display name. Copied into a; file_path gets the path. */
static iw_wstring folder_key(iw_arena* a, LPCITEMIDLIST absolute, iw_wstring* file_path)
{
	if (iw_shell_file_path(a, absolute, file_path) == IW_OK) return *file_path;
	*file_path = iw_wstring_make(NULL, 0);
	return iw_shell_pidl_name(a, absolute);
}

/* Installs a built listing in place of the old one, which is dropped whole. Under the lock, after the work has stopped. The build's
   arena and array are taken; pidl and shell are taken too. */
static void install_build_locked(iw_folder_state* state, listing_build* build, LPITEMIDLIST pidl, IShellFolder* shell,
                                 iw_wstring key, iw_wstring path)
{
	drop_all_items_locked(state);
	iw_arena_free(&state->arena);
	iw_arena_free(&state->search_arena);
	iw_arena_init_growable(&state->search_arena, FOLDER_ARENA_CHUNK);
	state->arena = build->arena;
	state->items = build->items;
	state->item_count = build->count;
	state->item_capacity = build->capacity;
	state->in_search_arena = false;
	memset(&build->arena, 0, sizeof build->arena);
	build->items = NULL;
	build->count = 0;
	build->capacity = 0;

	if (state->pidl != NULL) iw_pidl_free(state->pidl);
	if (state->shell != NULL) IShellFolder_Release(state->shell);
	state->pidl = pidl;
	state->shell = shell;
	state->key = key;
	state->path = path;
	memset(&state->search, 0, sizeof state->search);
	state->search_folder = iw_wstring_make(NULL, 0);
}

/* Opens the folder at pidl (absolute; taken either way). force is the legacy's OpenFolder(pFolder) without the same-folder test,
   which OpenParent uses. IW_CANCELLED for the folder already open, which the legacy refuses without an error. */
static iw_status open_absolute(iw_folder_state* state, LPITEMIDLIST pidl, bool force, iw_error* error)
{
	iw_arena scratch;
	IShellFolder* shell = NULL;
	iw_wstring file_path = iw_wstring_make(NULL, 0);
	iw_wstring key;
	listing_build build;
	iw_status status;
	int32_t box_width;
	int32_t box_height;

	iw_folder_init(state);
	iw_arena_init_growable(&scratch, FOLDER_ARENA_CHUNK);
	status = iw_shell_folder_open(pidl, true, &shell);
	if (status != IW_OK)
	{
		iw_pidl_free(pidl);
		iw_arena_free(&scratch);
		set_error(error, IW_FAILED, "The folder cannot be read.");
		return IW_FAILED;
	}
	key = folder_key(&scratch, pidl, &file_path);

	iw_lock_enter(&state->lock);
	if (!force && state->opened && !state->search_mode && iw_wstring_eq_ci(key, state->key))
	{
		iw_lock_leave(&state->lock);
		IShellFolder_Release(shell);
		iw_pidl_free(pidl);
		iw_arena_free(&scratch);
		return IW_CANCELLED;
	}
	iw_lock_leave(&state->lock);

	build_begin(&build);
	status = enumerate_listing(shell, &build);
	if (status == IW_OK)
	{
		key = iw_arena_wstring(&build.arena, key);
		file_path = iw_arena_wstring(&build.arena, file_path);
		if (build.arena.failed) status = IW_FAILED;
	}
	if (status != IW_OK)
	{
		build_end(&build);
		IShellFolder_Release(shell);
		iw_pidl_free(pidl);
		iw_arena_free(&scratch);
		set_error(error, IW_FAILED, "The folder cannot be read.");
		return IW_FAILED;
	}

	settings_box(&box_width, &box_height);
	iw_lock_enter(&state->lock);
	stop_work_locked(state);
	if (state->box_width > 0 && state->box_height > 0)
	{
		box_width = state->box_width;
		box_height = state->box_height;
	}
	state->refresh_due = 0;
	install_build_locked(state, &build, pidl, shell, key, file_path);
	state->opened = true;
	state->focus_index = -1;
	state->visible_first = 0;
	state->visible_end = 0;
	sort_items_locked(state);
	update_selection_locked(state);
	set_box_locked(state, box_width, box_height);
	reset_counters_locked(state);
	++state->listing_generation;
	iw_lock_leave(&state->lock);

	iw_folder_thumbnails_wake(state);
	iw_folder_watch_arm(state);
	iw_arena_free(&scratch);
	return IW_OK;
}

iw_status iw_folder_open(iw_folder_state* state, iw_wstring path, iw_error* error)
{
	iw_arena scratch;
	LPITEMIDLIST pidl = NULL;
	iw_status status;

	iw_folder_init(state);
	iw_arena_init_growable(&scratch, FOLDER_ARENA_CHUNK);
	status = iw_shell_pidl_from_path(&scratch, path, &pidl);
	iw_arena_free(&scratch);
	if (status != IW_OK)
	{
		set_error(error, IW_FAILED, "The folder cannot be found.");
		return IW_FAILED;
	}
	return open_absolute(state, pidl, false, error);
}

iw_status iw_folder_open_startup(iw_folder_state* state, iw_wstring remembered)
{
	iw_error error;
	LPITEMIDLIST pidl = NULL;
	iw_status status;
	static const int folders[3] = {CSIDL_MYPICTURES, CSIDL_PERSONAL, CSIDL_DESKTOP};
	size_t i;

	memset(&error, 0, sizeof error);
	if (remembered.len != 0 && iw_folder_open(state, remembered, &error) == IW_OK) return IW_OK;

	for (i = 0; i < sizeof folders / sizeof folders[0]; ++i)
	{
		status = iw_shell_pidl_special(app.ui.main, folders[i], &pidl);
		if (status != IW_OK) continue;
		if (open_absolute(state, pidl, false, &error) == IW_OK) return IW_OK;
	}
	return IW_FAILED;
}

iw_wstring iw_folder_parsing_name(iw_folder_state* state, iw_arena* a)
{
	iw_wstring name = iw_wstring_make(NULL, 0);
	IShellFolder* desktop = NULL;
	LPITEMIDLIST pidl = NULL;

	iw_lock_enter(&state->lock);
	if (state->pidl != NULL) pidl = iw_pidl_copy(state->pidl);
	iw_lock_leave(&state->lock);
	if (pidl == NULL) return name;
	if (iw_shell_desktop(&desktop) == IW_OK)
	{
		name = iw_shell_name(a, desktop, pidl, SHGDN_FORPARSING);
		IShellFolder_Release(desktop);
	}
	iw_pidl_free(pidl);
	return name;
}

iw_status iw_folder_open_parent(iw_folder_state* state)
{
	iw_error error;
	LPITEMIDLIST parent = NULL;

	iw_lock_enter(&state->lock);
	if (state->pidl != NULL) parent = iw_pidl_parent(state->pidl);
	iw_lock_leave(&state->lock);
	if (parent == NULL) return IW_FAILED;
	memset(&error, 0, sizeof error);
	return open_absolute(state, parent, true, &error) == IW_OK ? IW_OK : IW_FAILED;
}

/* ---- Refreshing (Folder::Refresh) -------------------------------------------------------------------------------------- */

/* The identity table of a refresh: each old item is keyed by its name's bucket (name_bucket), and the chain of a bucket lists its
   items newest first, so the first identical one found is the last old item, as the legacy's map keeps it. */
static size_t find_match(const iw_folder_state* state, const listing_build* build, size_t new_index,
                         const size_t* heads, const size_t* chain, size_t table_mask, const bool* matched)
{
	size_t candidate = heads[name_bucket(build->items[new_index].name) & table_mask];
	while (candidate != 0)
	{
		const size_t j = candidate - 1;
		if (!matched[j] && compare_names(state->shell, &state->items[j], &build->items[new_index]) == 0) return j;
		candidate = chain[j];
	}
	return SIZE_MAX;
}

/* Merges a new enumeration into the listing: an old item that matches keeps its place, flags, thumbnail, identity and metadata,
   and takes the new attributes, times and names; it loses LOADED when its write time or size changed. An old item that matches
   nothing is dropped, unless it is a search result, which a folder refresh keeps. New items are appended in scan order. Two phases,
   so a refused copy leaves the listing as it was: the first builds the new order in build's arena, the second, which cannot fail,
   moves the PIDLs and releases what the dropped items hold. Under the lock. */
static iw_status merge_locked(iw_folder_state* state, listing_build* build)
{
	iw_arena scratch;
	const size_t n_old = state->item_count;
	const size_t n_new = build->count;
	size_t table_size = 1;
	size_t* heads;
	size_t* chain;
	size_t* new_of_old;
	size_t* old_of_new;
	bool* matched;
	iw_item* out;
	size_t survivors = 0;
	size_t appended = 0;
	size_t i;
	size_t k = 0;

	iw_arena_init_growable(&scratch, FOLDER_ARENA_CHUNK);
	while (table_size < 2 * (n_old > 0 ? n_old : 1)) table_size <<= 1;
	heads = (size_t*)iw_arena_array(&scratch, table_size, sizeof(size_t), _Alignof(size_t));
	chain = (size_t*)iw_arena_array(&scratch, n_old > 0 ? n_old : 1, sizeof(size_t), _Alignof(size_t));
	new_of_old = (size_t*)iw_arena_array(&scratch, n_old > 0 ? n_old : 1, sizeof(size_t), _Alignof(size_t));
	old_of_new = (size_t*)iw_arena_array(&scratch, n_new > 0 ? n_new : 1, sizeof(size_t), _Alignof(size_t));
	matched = (bool*)iw_arena_array(&scratch, n_old > 0 ? n_old : 1, sizeof(bool), _Alignof(bool));
	if (scratch.failed || heads == NULL || chain == NULL || new_of_old == NULL || old_of_new == NULL || matched == NULL)
	{
		iw_arena_free(&scratch);
		return IW_FAILED;
	}

	for (i = 0; i < n_old; ++i)
	{
		const size_t bucket = name_bucket(state->items[i].name) & (table_size - 1);
		chain[i] = heads[bucket];
		heads[bucket] = i + 1;
		new_of_old[i] = SIZE_MAX;
	}
	for (i = 0; i < n_new; ++i)
	{
		const size_t j = find_match(state, build, i, heads, chain, table_size - 1, matched);
		old_of_new[i] = j;
		if (j != SIZE_MAX)
		{
			matched[j] = true;
			new_of_old[j] = i;
		}
	}

	for (i = 0; i < n_old; ++i)
	{
		if (matched[i] || (state->items[i].flags & IW_ITEM_IS_SEARCH_RESULT) != 0) ++survivors;
	}
	for (i = 0; i < n_new; ++i)
	{
		if (old_of_new[i] == SIZE_MAX) ++appended;
	}
	out = (iw_item*)iw_arena_array(&build->arena, survivors + appended > 0 ? survivors + appended : 1, sizeof(iw_item),
	                               _Alignof(iw_item));
	if (out == NULL || build->arena.failed)
	{
		iw_arena_free(&scratch);
		return IW_FAILED;
	}

	for (i = 0; i < n_old; ++i)
	{
		iw_item survivor;
		const iw_item* old = &state->items[i];
		const bool search_result = (old->flags & IW_ITEM_IS_SEARCH_RESULT) != 0;

		if (!matched[i] && !search_result) continue;
		survivor = *old;
		if (matched[i])
		{
			const iw_item* fresh = &build->items[new_of_old[i]];
			if (old->last_write_time != fresh->last_write_time || old->size != fresh->size)
				survivor.flags &= ~(uint32_t)IW_ITEM_LOADED;
			survivor.creation_time = fresh->creation_time;
			survivor.last_write_time = fresh->last_write_time;
			survivor.size = fresh->size;
			survivor.file_attributes = fresh->file_attributes;
			survivor.shell_attributes = fresh->shell_attributes;
			survivor.name = fresh->name;
			survivor.path = fresh->path;
			survivor.display_name = fresh->display_name;
			survivor.display_path = fresh->display_path;
			survivor.pidl = fresh->pidl;
			survivor.parent = fresh->parent;
			survivor.tags = iw_arena_wstring(&build->arena, old->tags);
		}
		else if (!copy_item_strings(&survivor, &build->arena))
		{
			iw_arena_free(&scratch);
			return IW_FAILED;
		}
		if (build->arena.failed)
		{
			iw_arena_free(&scratch);
			return IW_FAILED;
		}
		out[k++] = survivor;
	}
	for (i = 0; i < n_new; ++i)
	{
		if (old_of_new[i] == SIZE_MAX) out[k++] = build->items[i];
	}

	/* Phase two: the survivors that matched own the new PIDLs and parents; their old ones are released here, with the items that
	   nothing matched and that are not search results, whose thumbnails go back to the pools. */
	for (i = 0; i < n_old; ++i)
	{
		iw_item* old = &state->items[i];
		if (matched[i])
		{
			iw_folder_item_release(old);
		}
		else if ((old->flags & IW_ITEM_IS_SEARCH_RESULT) == 0)
		{
			drop_item_locked(state, old);
		}
	}

	build->items = out;
	build->count = k;
	build->capacity = survivors + appended;
	iw_arena_free(&scratch);
	return IW_OK;
}

iw_status iw_folder_refresh(iw_folder_state* state, bool full, iw_error* error)
{
	listing_build build;
	IShellFolder* shell = NULL;
	iw_status status;

	iw_folder_init(state);
	iw_lock_enter(&state->lock);
	if (state->shell == NULL)
	{
		iw_lock_leave(&state->lock);
		set_error(error, IW_FAILED, "There is no folder to refresh.");
		return IW_FAILED;
	}
	shell = state->shell;
	IShellFolder_AddRef(shell);
	if (state->pidl != NULL) SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_IDLIST, state->pidl, NULL);
	stop_work_locked(state);
	state->refresh_due = 0;
	write_focus_locked(state);
	iw_lock_leave(&state->lock);

	build_begin(&build);
	status = enumerate_listing(shell, &build);
	IShellFolder_Release(shell);
	if (status != IW_OK)
	{
		build_end(&build);
		set_error(error, IW_FAILED, "The folder cannot be read.");
		return IW_FAILED;
	}

	iw_lock_enter(&state->lock);
	status = merge_locked(state, &build);
	if (status == IW_OK)
	{
		/* The merged listing lives in build's arena, and the old listing and the search's matches (copied into it) go. */
		iw_arena old_arena = state->arena;
		iw_arena_free(&old_arena);
		iw_arena_free(&state->search_arena);
		iw_arena_init_growable(&state->search_arena, FOLDER_ARENA_CHUNK);
		state->arena = build.arena;
		memset(&build.arena, 0, sizeof build.arena);
		state->items = build.items;
		state->item_count = build.count;
		state->item_capacity = build.capacity;
		state->in_search_arena = false;
		state->search_mode = false;
		state->search_folder = iw_wstring_make(NULL, 0);
		memset(&state->search, 0, sizeof state->search);
		build.items = NULL;
		build.count = 0;
		build.capacity = 0;

		state->time_remaining = INT32_MAX;
		state->focus_index = read_focus_locked(state);
		if (full) sort_items_locked(state);
		const uint32_t obsolete = IW_ITEM_LOADING | (full ? IW_ITEM_LOADED : 0);
		for (size_t i = 0; i < state->item_count; ++i) state->items[i].flags &= ~obsolete;
		update_selection_locked(state);
		state->loaded_count = count_loaded_locked(state);
		state->image_count = count_images_locked(state);
		++state->listing_generation;
	}
	iw_lock_leave(&state->lock);

	if (status != IW_OK)
	{
		build_end(&build);
		set_error(error, IW_FAILED, "The folder cannot be read.");
		return IW_FAILED;
	}
	iw_folder_thumbnails_wake(state);
	iw_folder_watch_arm(state);
	return IW_OK;
}

bool iw_folder_refresh_due(iw_folder_state* state)
{
	bool due;
	iw_lock_enter(&state->lock);
	due = state->refresh_due != 0 && state->refresh_due < GetTickCount64();
	iw_lock_leave(&state->lock);
	return due;
}

void iw_folder_refresh_in_second(iw_folder_state* state)
{
	iw_lock_enter(&state->lock);
	if (!state->search_mode) state->refresh_due = GetTickCount64() + 1000;
	iw_lock_leave(&state->lock);
}

bool iw_folder_watch_path(iw_folder_state* state, wchar_t* out, size_t capacity)
{
	bool ok = false;
	iw_lock_enter(&state->lock);
	if (state->path.len != 0 && state->path.len < capacity)
	{
		memcpy(out, state->path.p, state->path.len * sizeof(wchar_t));
		out[state->path.len] = 0;
		ok = true;
	}
	iw_lock_leave(&state->lock);
	return ok;
}

void iw_folder_set_thumbnail_box(iw_folder_state* state, int32_t box_width, int32_t box_height)
{
	iw_folder_init(state);
	iw_lock_enter(&state->lock);
	const bool changed = state->box_width != box_width || state->box_height != box_height;
	if (changed)
	{
		set_box_locked(state, box_width, box_height);
		++state->listing_generation;
	}
	iw_lock_leave(&state->lock);
	if (changed) iw_folder_thumbnails_wake(state);
}

void iw_folder_set_visible_thumbs(iw_folder_state* state, size_t first, size_t end)
{
	iw_lock_enter(&state->lock);
	const bool moved = first != state->visible_first || end != state->visible_end;
	state->visible_first = first;
	state->visible_end = end;
	iw_lock_leave(&state->lock);
	if (moved) iw_folder_thumbnails_wake(state);
}

/* ---- Lifetime --------------------------------------------------------------------------------------------------------- */

void iw_folder_init(iw_folder_state* state)
{
	if (state->lock.ready) return;
	iw_lock_init(&state->lock);
	iw_arena_init_growable(&state->arena, FOLDER_ARENA_CHUNK);
	iw_arena_init_growable(&state->search_arena, FOLDER_ARENA_CHUNK);
	state->focus_index = -1;
	state->sort_key = IW_SORT_NAME;
	state->ascending = true;
	state->time_remaining = INT32_MAX;
	state->search_type = IW_SEARCH_CURRENT;
}

void iw_folder_close(iw_folder_state* state)
{
	if (!state->lock.ready) return;
	iw_lock_enter(&state->lock);
	drop_all_items_locked(state);
	iw_folder_thumbs_free(state);
	iw_arena_free(&state->arena);
	iw_arena_free(&state->search_arena);
	memset(&state->arena, 0, sizeof state->arena);
	memset(&state->search_arena, 0, sizeof state->search_arena);
	if (state->shell != NULL) IShellFolder_Release(state->shell);
	if (state->pidl != NULL) iw_pidl_free(state->pidl);
	state->shell = NULL;
	state->pidl = NULL;
	state->search_mode = false;
	state->searching = false;
	iw_lock_leave(&state->lock);
	iw_lock_free(&state->lock);
}

/* ---- Items, drawing and flags ----------------------------------------------------------------------------------------- */

size_t iw_folder_count(iw_folder_state* state)
{
	size_t n;
	iw_lock_enter(&state->lock);
	n = state->item_count;
	iw_lock_leave(&state->lock);
	return n;
}

bool iw_folder_item(iw_folder_state* state, size_t index, iw_item* out)
{
	bool ok = false;
	iw_lock_enter(&state->lock);
	if (index < state->item_count)
	{
		*out = state->items[index];
		ok = true;
	}
	iw_lock_leave(&state->lock);
	return ok;
}

uint32_t iw_folder_item_flags(iw_folder_state* state, size_t index)
{
	uint32_t flags = 0;
	iw_lock_enter(&state->lock);
	if (index < state->item_count) flags = state->items[index].flags;
	iw_lock_leave(&state->lock);
	return flags;
}

void iw_folder_modify_flags(iw_folder_state* state, size_t index, uint32_t remove, uint32_t add)
{
	iw_lock_enter(&state->lock);
	if (index < state->item_count) state->items[index].flags = (state->items[index].flags & ~remove) | add;
	iw_lock_leave(&state->lock);
}

bool iw_folder_thumb_draw(iw_folder_state* state, size_t index, HDC dc, RECT destination)
{
	bool drawn = false;
	iw_lock_enter(&state->lock);
	if (index < state->item_count && state->items[index].thumb_slot != IW_SLOT_NONE)
	{
		const iw_item* item = &state->items[index];
		const iw_page page = iw_thumb_page(&item->thumb,
		                                   iw_pool_slot(&state->thumbs[item->thumb.pool], item->thumb_slot));
		if (destination.right - destination.left > page.width || destination.bottom - destination.top > page.height)
			iw_draw_placeholder(dc, &page, destination);
		else iw_draw_page(dc, &page, destination);
		drawn = true;
	}
	iw_lock_leave(&state->lock);
	return drawn;
}

iw_status iw_folder_thumb_image(iw_folder_state* state, size_t index, iw_image* out)
{
	iw_status status = IW_FAILED;
	iw_lock_enter(&state->lock);
	if (index < state->item_count && state->items[index].thumb_slot != IW_SLOT_NONE)
	{
		const iw_item* item = &state->items[index];
		const iw_page source = iw_thumb_page(&item->thumb,
		                                     iw_pool_slot(&state->thumbs[item->thumb.pool], item->thumb_slot));
		iw_page page;
		status = iw_page_alloc(&out->arena, source.format, 0, 0, source.width, source.height, &page);
		if (status == IW_OK)
		{
			const size_t bytes = source.bits_len < page.bits_len ? source.bits_len : page.bits_len;
			if (bytes != 0) memcpy(page.bits, source.bits, bytes);
			if (source.palette != NULL && page.palette != NULL)
				memcpy(page.palette, source.palette, iw_palette_entries(source.format) * sizeof(uint32_t));
			page.flags = source.flags;
			page.background = source.background;
			page.transparent = source.transparent;
			status = iw_image_append_page(out, &page);
			if (status == IW_OK) iw_image_size_from_pages(out);
		}
	}
	iw_lock_leave(&state->lock);
	return status;
}

bool iw_folder_item_refuses_drop(iw_folder_state* state, size_t index)
{
	bool refuses = false;
	iw_lock_enter(&state->lock);
	if (index < state->item_count)
	{
		const iw_item* item = &state->items[index];
		LPCITEMIDLIST child = item->pidl;
		SFGAOF u = SFGAO_LINK | SFGAO_DROPTARGET;
		IShellFolder_GetAttributesOf(item->parent, 1, &child, &u);
		if ((u & SFGAO_LINK) != 0)
		{
			LPITEMIDLIST target = NULL;
			if (FAILED(resolve_link(item->parent, child, &target)))
			{
				u = 0;
			}
			else
			{
				IShellFolder* desktop = NULL;
				LPCITEMIDLIST resolved = target;
				SFGAOF target_attributes = SFGAO_DROPTARGET;
				u = 0;
				if (iw_shell_desktop(&desktop) == IW_OK)
				{
					IShellFolder_GetAttributesOf(desktop, 1, &resolved, &target_attributes);
					u = (SFGAOF)target_attributes;
					IShellFolder_Release(desktop);
				}
				iw_pidl_free(target);
			}
		}
		refuses = (u & SFGAO_DROPTARGET) == 0;
	}
	iw_lock_leave(&state->lock);
	return refuses;
}

bool iw_folder_item_browsable(iw_folder_state* state, size_t index)
{
	bool browsable = false;
	iw_lock_enter(&state->lock);
	if (index < state->item_count)
	{
		const iw_item* item = &state->items[index];
		if ((iw_shell_attributes(item->parent, item->pidl, SFGAO_REMOVABLE) & SFGAO_REMOVABLE) != 0)
		{
			browsable = true;
		}
		else if ((iw_shell_attributes(item->parent, item->pidl, SFGAO_FOLDER) & SFGAO_FOLDER) != 0)
		{
			/* Shell ZIP folders are not browsable without archive support: the legacy's IsBrowsable test of the extension. */
			const iw_wstring name = item->name;
			size_t dot = name.len;
			size_t p;
			for (p = name.len; p > 0; --p)
			{
				if (name.p[p - 1] == L'.')
				{
					dot = p - 1;
					break;
				}
			}
			browsable = !(dot < name.len &&
			              iw_wstring_eq_ci(iw_wstring_sub(name, dot, name.len - dot), IW_WSTR(".zip")));
		}
	}
	iw_lock_leave(&state->lock);
	return browsable;
}

/* ---- Sorting (FolderState::SetSortOrder, Sort) ------------------------------------------------------------------------- */

void iw_folder_set_sort(iw_folder_state* state, iw_sort_key key, bool ascending)
{
	iw_lock_enter(&state->lock);
	state->sort_key = (uint32_t)key;
	state->ascending = ascending;
	sort_now_locked(state);
	iw_lock_leave(&state->lock);
}

void iw_folder_click_sort(iw_folder_state* state, iw_sort_key key)
{
	bool ascending = true;
	iw_lock_enter(&state->lock);
	if (state->sort_key == (uint32_t)key) ascending = !state->ascending;
	state->sort_key = (uint32_t)key;
	state->ascending = ascending;
	sort_now_locked(state);
	iw_lock_leave(&state->lock);
}

void iw_folder_sort_now(iw_folder_state* state)
{
	iw_lock_enter(&state->lock);
	sort_now_locked(state);
	iw_lock_leave(&state->lock);
}

/* ---- Selection and focus (Folder::Select and its helpers) -------------------------------------------------------------- */

bool iw_folder_select(iw_folder_state* state, int32_t index, uint32_t modifiers)
{
	bool focus_changed = false;
	size_t n;

	iw_lock_enter(&state->lock);
	n = state->item_count;
	if (index >= 0 && (size_t)index < n)
	{
		const int32_t old_focus = state->focus_index;
		if (index != old_focus)
		{
			if (old_focus >= 0 && (size_t)old_focus < n) state->items[old_focus].flags |= IW_ITEM_INVALIDATE;
			state->focus_index = index;
			state->items[index].flags |= IW_ITEM_INVALIDATE;
			focus_changed = true;
		}
		const bool control = (modifiers & MK_CONTROL) != 0;
		const bool shift = (modifiers & MK_SHIFT) != 0;
		size_t anchor = (size_t)index;
		for (size_t j = 0; j < n; ++j)
		{
			uint32_t* flags = &state->items[j].flags;
			if ((*flags & IW_ITEM_ANCHOR) != 0)
			{
				if (shift) anchor = j;
				else *flags &= ~(uint32_t)IW_ITEM_ANCHOR;
			}
			if (!control && (*flags & IW_ITEM_SELECTED) != 0)
				*flags = (*flags & ~(uint32_t)IW_ITEM_SELECTED) | IW_ITEM_INVALIDATE;
		}
		state->items[anchor].flags |= IW_ITEM_ANCHOR;
		if (shift)
		{
			const size_t pos = (size_t)index;
			const size_t lo = pos < anchor ? pos : anchor;
			const size_t hi = pos < anchor ? anchor : pos;
			for (size_t j = lo; j <= hi; ++j) state->items[j].flags |= IW_ITEM_SELECTED | IW_ITEM_INVALIDATE;
		}
		else
		{
			if ((modifiers & MK_CONTROL) != 0) state->items[index].flags ^= IW_ITEM_SELECTED;
			else state->items[index].flags |= IW_ITEM_SELECTED;
			state->items[index].flags |= IW_ITEM_INVALIDATE;
		}
		update_selection_locked(state);
	}
	iw_lock_leave(&state->lock);
	return focus_changed;
}

void iw_folder_select_none(iw_folder_state* state, bool reset_anchor)
{
	iw_lock_enter(&state->lock);
	for (size_t i = 0; i < state->item_count; ++i)
	{
		state->items[i].flags &= ~(uint32_t)(IW_ITEM_SELECTED | (reset_anchor ? IW_ITEM_ANCHOR : 0));
	}
	state->selection_level = 0;
	iw_lock_leave(&state->lock);
}

void iw_folder_band_begin(iw_folder_state* state)
{
	iw_lock_enter(&state->lock);
	for (size_t i = 0; i < state->item_count; ++i)
	{
		uint32_t* flags = &state->items[i].flags;
		*flags = (*flags & ~(uint32_t)IW_ITEM_BAND_BASE) | IW_ITEM_BAND_MEMBER;
		if ((*flags & IW_ITEM_SELECTED) != 0) *flags |= IW_ITEM_BAND_BASE;
	}
	iw_lock_leave(&state->lock);
}

int32_t iw_folder_band_update(iw_folder_state* state, uint32_t mods, bool (*intersects)(void*, size_t), void* ctx)
{
	int32_t last = -1;
	iw_lock_enter(&state->lock);
	state->selection_level = 0;
	for (size_t i = 0; i < state->item_count; ++i)
	{
		uint32_t* flags = &state->items[i].flags;
		const bool inside = intersects(ctx, i);
		const bool base = (*flags & IW_ITEM_BAND_BASE) != 0;
		const bool selected = (mods & MK_SHIFT) != 0 ? base || inside : (mods & MK_CONTROL) != 0 ? base != inside : inside;
		if (inside) last = (int32_t)i;
		if (selected)
		{
			*flags |= IW_ITEM_SELECTED;
			if (state->selection_level < 2) ++state->selection_level;
		}
		else *flags &= ~(uint32_t)IW_ITEM_SELECTED;
	}
	iw_lock_leave(&state->lock);
	return last;
}

bool iw_folder_band_end(iw_folder_state* state, int32_t last_hit, bool cancel)
{
	iw_lock_enter(&state->lock);
	const bool set_anchor = !cancel && state->selection_level != 0 && last_hit >= 0 && (size_t)last_hit < state->item_count;
	const bool focus_changed = set_anchor && state->focus_index != last_hit;
	for (size_t i = 0; i < state->item_count; ++i)
	{
		uint32_t* flags = &state->items[i].flags;
		if (cancel && (*flags & IW_ITEM_BAND_MEMBER) != 0)
		{
			*flags &= ~(uint32_t)IW_ITEM_SELECTED;
			if ((*flags & IW_ITEM_BAND_BASE) != 0) *flags |= IW_ITEM_SELECTED;
		}
		*flags &= ~(uint32_t)(IW_ITEM_BAND_BASE | IW_ITEM_BAND_MEMBER | (set_anchor ? IW_ITEM_ANCHOR : 0));
	}
	if (set_anchor)
	{
		state->focus_index = last_hit;
		state->items[last_hit].flags |= IW_ITEM_ANCHOR;
	}
	update_selection_locked(state);
	iw_lock_leave(&state->lock);
	return focus_changed;
}

void iw_folder_select_all(iw_folder_state* state)
{
	size_t i;
	iw_lock_enter(&state->lock);
	for (i = 0; i < state->item_count; ++i) state->items[i].flags |= IW_ITEM_SELECTED;
	update_selection_locked(state);
	iw_lock_leave(&state->lock);
}

void iw_folder_select_inverse(iw_folder_state* state)
{
	size_t i;
	iw_lock_enter(&state->lock);
	for (i = 0; i < state->item_count; ++i) state->items[i].flags ^= IW_ITEM_SELECTED;
	update_selection_locked(state);
	iw_lock_leave(&state->lock);
}

void iw_folder_select_images(iw_folder_state* state)
{
	size_t i;
	iw_lock_enter(&state->lock);
	for (i = 0; i < state->item_count; ++i)
	{
		if (item_is_image(&state->items[i])) state->items[i].flags |= IW_ITEM_SELECTED;
		else state->items[i].flags &= ~(uint32_t)IW_ITEM_SELECTED;
	}
	update_selection_locked(state);
	iw_lock_leave(&state->lock);
}

static bool is_tag_space(wchar_t c)
{
	return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
}

/* The legacy's Split: the keywords are separated by ';', each trimmed of white space, and a keyword equal to tag, ignoring case,
   matches (SelectTagAdapter). */
static bool item_has_tag(iw_wstring tags, iw_wstring tag)
{
	size_t start = 0;
	size_t i;
	for (i = 0; i <= tags.len; ++i)
	{
		if (i == tags.len || tags.p[i] == L';')
		{
			size_t from = start;
			size_t to = i;
			while (from < to && is_tag_space(tags.p[from])) ++from;
			while (to > from && is_tag_space(tags.p[to - 1])) --to;
			if (to > from && iw_wstring_eq_ci(iw_wstring_sub(tags, from, to - from), tag)) return true;
			start = i + 1;
		}
	}
	return false;
}

size_t iw_folder_select_tag(iw_folder_state* state, iw_wstring tag)
{
	size_t i;
	size_t matched = 0;
	iw_lock_enter(&state->lock);
	for (i = 0; i < state->item_count; ++i)
	{
		iw_item* item = &state->items[i];
		if (item_has_tag(item->tags, tag))
		{
			item->flags |= IW_ITEM_SELECTED;
			++matched;
		}
		else
		{
			item->flags &= ~(uint32_t)IW_ITEM_SELECTED;
		}
	}
	update_selection_locked(state);
	iw_lock_leave(&state->lock);
	return matched;
}

int32_t iw_folder_find_name(iw_folder_state* state, iw_wstring name, bool select)
{
	int32_t found = -1;
	size_t i;
	iw_lock_enter(&state->lock);
	for (i = 0; i < state->item_count; ++i)
	{
		if (iw_wstring_eq_ci(state->items[i].name, name))
		{
			found = (int32_t)i;
			break;
		}
	}
	iw_lock_leave(&state->lock);
	if (found >= 0 && select) iw_folder_select(state, found, 0);
	return found;
}

int32_t iw_folder_find_child(iw_folder_state* state, LPCITEMIDLIST child)
{
	int32_t found = -1;
	size_t i;
	iw_lock_enter(&state->lock);
	for (i = 0; i < state->item_count && found < 0; ++i)
	{
		const iw_item* item = &state->items[i];
		HRESULT hr;
		if (item->pidl == NULL || state->shell == NULL) continue;
		hr = IShellFolder_CompareIDs(state->shell, 0, item->pidl, child);
		if (SUCCEEDED(hr) && (hr & 0xFFFF) == 0) found = (int32_t)i;
	}
	iw_lock_leave(&state->lock);
	return found;
}

int32_t iw_folder_focus(iw_folder_state* state)
{
	int32_t focus;
	iw_lock_enter(&state->lock);
	focus = state->focus_index;
	iw_lock_leave(&state->lock);
	return focus;
}

void iw_folder_set_focus(iw_folder_state* state, int32_t index)
{
	iw_lock_enter(&state->lock);
	state->focus_index = index;
	iw_lock_leave(&state->lock);
}

bool iw_folder_has_selection(iw_folder_state* state)
{
	bool any;
	iw_lock_enter(&state->lock);
	any = state->selection_level != 0;
	iw_lock_leave(&state->lock);
	return any;
}

bool iw_folder_has_multiple_selection(iw_folder_state* state)
{
	iw_lock_enter(&state->lock);
	const bool multiple = state->selection_level > 1;
	iw_lock_leave(&state->lock);
	return multiple;
}

size_t iw_folder_selected_count(iw_folder_state* state)
{
	size_t i;
	size_t n = 0;
	iw_lock_enter(&state->lock);
	for (i = 0; i < state->item_count; ++i)
		if ((state->items[i].flags & IW_ITEM_SELECTED) != 0) ++n;
	iw_lock_leave(&state->lock);
	return n;
}

void iw_folder_selection_status(iw_folder_state* state, size_t* count, size_t* images, uint64_t* bytes)
{
	size_t i;
	*count = 0;
	*images = 0;
	*bytes = 0;
	iw_lock_enter(&state->lock);
	for (i = 0; i < state->item_count; ++i)
	{
		const iw_item* item = &state->items[i];
		if ((item->flags & IW_ITEM_SELECTED) == 0) continue;
		++*count;
		*bytes += item->size;
		if (item_is_image(item)) ++*images;
	}
	iw_lock_leave(&state->lock);
}

uint32_t iw_folder_selection_attributes(iw_folder_state* state)
{
	const SFGAOF mask = SFGAO_CANRENAME | SFGAO_CANMOVE | SFGAO_CANDELETE | SFGAO_CANCOPY | SFGAO_HASPROPSHEET |
	                    SFGAO_READONLY;
	SFGAOF attributes = mask;
	bool any = false;
	size_t i;

	iw_lock_enter(&state->lock);
	for (i = 0; i < state->item_count; ++i)
	{
		const iw_item* item = &state->items[i];
		SFGAOF item_attributes = mask;
		LPCITEMIDLIST child = item->pidl;
		if ((item->flags & IW_ITEM_SELECTED) == 0) continue;
		any = true;
		if (FAILED(IShellFolder_GetAttributesOf(item->parent, 1, &child, &item_attributes)))
		{
			iw_lock_leave(&state->lock);
			return 0;
		}
		attributes &= item_attributes;
	}
	iw_lock_leave(&state->lock);
	return any ? (uint32_t)attributes : 0;
}

iw_status iw_folder_selected_paths(iw_folder_state* state, iw_arena* a, iw_wstring* out)
{
	size_t i;
	size_t total = 1;
	wchar_t* text;
	size_t at = 0;

	iw_lock_enter(&state->lock);
	for (i = 0; i < state->item_count; ++i)
	{
		if ((state->items[i].flags & IW_ITEM_SELECTED) != 0) total += state->items[i].path.len + 1;
	}
	text = (wchar_t*)iw_arena_array(a, total + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (text == NULL)
	{
		iw_lock_leave(&state->lock);
		*out = iw_wstring_make(NULL, 0);
		return IW_FAILED;
	}
	for (i = 0; i < state->item_count; ++i)
	{
		const iw_item* item = &state->items[i];
		if ((item->flags & IW_ITEM_SELECTED) == 0) continue;
		if (item->path.len != 0) memcpy(text + at, item->path.p, item->path.len * sizeof(wchar_t));
		at += item->path.len;
		text[at++] = L'\n';
	}
	text[at++] = L'\n';
	text[at] = 0;
	iw_lock_leave(&state->lock);
	*out = iw_wstring_make(text, at);
	return IW_OK;
}

void iw_folder_drag_selection(iw_folder_state* state, int32_t index)
{
	iw_item* order;
	size_t count;
	size_t insert;
	size_t i;
	size_t k = 0;

	iw_lock_enter(&state->lock);
	count = state->item_count;
	if (count == 0)
	{
		iw_lock_leave(&state->lock);
		return;
	}
	insert = index < 0 ? 0 : ((size_t)index > count ? count : (size_t)index);
	order = (iw_item*)iw_arena_array(&state->arena, count, sizeof(iw_item), _Alignof(iw_item));
	if (order == NULL)
	{
		iw_lock_leave(&state->lock);
		return;
	}
	/* The legacy's loop writes the selection when it reaches the insert position among the items. An insert position equal to the
	   count is never reached, so the selected items are not written back: they leave the listing (the legacy's DragSelection). */
	for (i = 0; i < count; ++i)
	{
		if (i == insert)
		{
			size_t j;
			for (j = 0; j < count; ++j)
			{
				if ((state->items[j].flags & IW_ITEM_SELECTED) != 0) order[k++] = state->items[j];
			}
		}
		if ((state->items[i].flags & IW_ITEM_SELECTED) == 0) order[k++] = state->items[i];
	}
	if (k != count)
	{
		for (i = 0; i < count; ++i)
		{
			if ((state->items[i].flags & IW_ITEM_SELECTED) != 0) drop_item_locked(state, &state->items[i]);
		}
	}
	if (k != 0) memcpy(state->items, order, k * sizeof(iw_item));
	state->item_count = k;
	update_selection_locked(state);
	iw_lock_leave(&state->lock);
}

/* ---- Progress (Folder::GetPercentComplete, GetTimeRemaining, ResetCounters) -------------------------------------------- */

int32_t iw_folder_percent_loaded(iw_folder_state* state)
{
	int32_t percent;
	iw_lock_enter(&state->lock);
	if (state->item_count == 0)
	{
		percent = 100;
	}
	else
	{
		percent = iw_mul_div((int32_t)state->loaded_count, 100, (int32_t)state->item_count);
		if (percent > 100) percent = 100;
	}
	iw_lock_leave(&state->lock);
	return percent;
}

int32_t iw_folder_time_remaining(iw_folder_state* state)
{
	int32_t remaining = 0;
	iw_lock_enter(&state->lock);
	if (state->item_count > 0)
	{
		const int32_t percent_complete = iw_mul_div((int32_t)state->loaded_count, 100, (int32_t)state->item_count);
		if (percent_complete > 0)
		{
			const uint32_t elapsed_ms = state->time_last - state->time_first;
			const int32_t seconds_times_ten = (int32_t)(elapsed_ms / 100u);
			const int32_t percent_remaining = percent_complete >= 100 ? 0 : 100 - percent_complete;
			int32_t time_remaining = iw_mul_div(seconds_times_ten, percent_remaining, percent_complete);
			if (time_remaining < 1) time_remaining = 1;
			state->time_remaining = state->time_remaining == INT32_MAX
			                            ? time_remaining
			                            : (int32_t)(((int64_t)time_remaining + state->time_remaining) / 2);
			remaining = state->time_remaining;
		}
	}
	iw_lock_leave(&state->lock);
	return remaining;
}

void iw_folder_reset_counters(iw_folder_state* state)
{
	iw_lock_enter(&state->lock);
	reset_counters_locked(state);
	iw_lock_leave(&state->lock);
}

/* ---- Search (FolderState::Search, Abort, and the publication rules of AppThreadFolder.h) ------------------------------ */

bool iw_folder_is_search_mode(iw_folder_state* state)
{
	bool on;
	iw_lock_enter(&state->lock);
	on = state->search_mode;
	iw_lock_leave(&state->lock);
	return on;
}

bool iw_folder_is_searching(iw_folder_state* state)
{
	bool on;
	iw_lock_enter(&state->lock);
	on = state->searching;
	iw_lock_leave(&state->lock);
	return on;
}

iw_status iw_folder_search_begin(iw_folder_state* state, iw_search_type type, const iw_search_spec* spec,
                                 iw_error* error)
{
	iw_folder_init(state);
	iw_lock_enter(&state->lock);
	if (state->shell == NULL)
	{
		iw_lock_leave(&state->lock);
		set_error(error, IW_FAILED, "There is no folder to search.");
		return IW_FAILED;
	}
	stop_work_locked(state);
	drop_all_items_locked(state);
	iw_arena_free(&state->search_arena);
	iw_arena_init_growable(&state->search_arena, FOLDER_ARENA_CHUNK);
	state->in_search_arena = true;
	state->search = *spec;
	state->search.text = iw_arena_wstring(&state->search_arena, spec->text);
	if (state->search_arena.failed)
	{
		iw_lock_leave(&state->lock);
		set_error(error, IW_RESOURCE_LIMIT, "The search text is too long.");
		return IW_RESOURCE_LIMIT;
	}
	state->search_folder = iw_wstring_make(NULL, 0);
	state->search_type = type;
	++state->search_generation;
	state->search_mode = true;
	state->searching = true;
	state->search_pending = true;
	state->refresh_due = 0;
	state->focus_index = -1;
	state->loaded_count = 0;
	state->image_count = 0;
	state->selection_level = 0;
	for (size_t i = 0; i < state->item_count; ++i) state->items[i].flags &= ~(uint32_t)IW_ITEM_LOADING;
	++state->listing_generation;
	iw_lock_leave(&state->lock);
	iw_folder_thumbnails_wake(state);
	return IW_OK;
}

bool iw_folder_stop_work(iw_folder_state* state)
{
	bool left;
	iw_lock_enter(&state->lock);
	left = stop_work_locked(state);
	state->searching = false;
	iw_lock_leave(&state->lock);
	return left;
}

/* ---- WP6 internal: the calls the workers make ------------------------------------------------------------------------- */

bool iw_folder_pass_current(iw_folder_state* state, uint32_t generation)
{
	bool current;
	iw_lock_enter(&state->lock);
	current = generation == state->listing_generation && !iw_flag_get(&state->abort);
	iw_lock_leave(&state->lock);
	return current;
}

uint32_t iw_folder_pass_begin(iw_folder_state* state)
{
	uint32_t generation;
	iw_lock_enter(&state->lock);
	iw_flag_set(&state->abort, false);
	state->thumbnailing = true;
	generation = state->listing_generation;
	iw_lock_leave(&state->lock);
	return generation;
}

void iw_folder_pass_end(iw_folder_state* state)
{
	iw_lock_enter(&state->lock);
	state->thumbnailing = false;
	iw_lock_leave(&state->lock);
}

static bool visible_thumb_needed(const iw_item* item)
{
	return (item->flags & IW_ITEM_LOADING) == 0 && ((item->flags & IW_ITEM_THUMB_MISSING) != 0 || item_can_load(item));
}

/* Focus first, then the visible cells, then the rest of the listing for metadata. */
bool iw_folder_next_job(iw_folder_state* state, uint32_t generation, iw_arena* scratch, iw_folder_job* job)
{
	size_t index = 0;
	bool found = false;

	iw_lock_enter(&state->lock);
	if (generation == state->listing_generation && !iw_flag_get(&state->abort) && state->item_count != 0)
	{
		const size_t count = state->item_count;
		if (state->focus_index >= 0 && (size_t)state->focus_index < count &&
		    visible_thumb_needed(&state->items[state->focus_index]))
		{
			index = (size_t)state->focus_index;
			found = true;
		}
		for (size_t i = state->visible_first; !found && i < state->visible_end && i < count; ++i)
		{
			if (visible_thumb_needed(&state->items[i]))
			{
				index = i;
				found = true;
			}
		}
		if (!found)
		{
			size_t i;
			for (i = 0; i < count; ++i)
			{
				const size_t k = (state->load_cursor + i) % count;
				if (item_can_load(&state->items[k]))
				{
					index = k;
					found = true;
					break;
				}
			}
		}
	}
	if (found)
	{
		iw_item* item = &state->items[index];
		state->load_cursor = index;
		job->generation = generation;
		job->box_width = state->box_width;
		job->box_height = state->box_height;
		job->hash_code = item->hash_code;
		job->index = index;
		job->folder = item_is_folder(item);
		job->offline = item_is_offline(item);
		job->path = iw_arena_wstring(scratch, item->path);
		found = !scratch->failed;
		if (found) item->flags |= IW_ITEM_LOADING;
	}
	iw_lock_leave(&state->lock);
	return found;
}

/* The item with this identity: the hint's index when it still holds it, else a scan. SIZE_MAX when the listing no longer has it. */
static size_t index_of_hash_locked(const iw_folder_state* state, uint32_t hash_code, size_t hint)
{
	size_t i;
	if (hint < state->item_count && state->items[hint].hash_code == hash_code) return hint;
	for (i = 0; i < state->item_count; ++i)
		if (state->items[i].hash_code == hash_code) return i;
	return SIZE_MAX;
}

static bool thumbnail_wanted(const iw_folder_state* state, size_t index)
{
	return (index >= state->visible_first && index < state->visible_end) ||
	       (state->focus_index >= 0 && index == (size_t)state->focus_index);
}

/* The pixel cache is soft-capped: a large viewport can keep all the thumbnails it actually shows. */
static bool thumbnail_room_locked(iw_folder_state* state, size_t index, uint32_t pool)
{
	const uint64_t budget = 64u * 1024u * 1024u;
	uint64_t used = state->thumbs[pool].stride;
	for (uint32_t i = 0; i < IW_THUMB_POOL_COUNT; ++i)
		used += (uint64_t)state->thumbs[i].in_use * state->thumbs[i].stride;
	if (used <= budget) return true;
	if (!thumbnail_wanted(state, index)) return false;
	const size_t count = state->item_count;
	for (size_t i = 0; i < count && used > budget; ++i)
	{
		const size_t k = state->evict_cursor % count;
		state->evict_cursor = k + 1;
		iw_item* other = &state->items[k];
		if (thumbnail_wanted(state, k) || other->thumb_slot == IW_SLOT_NONE) continue;
		iw_pool* storage = &state->thumbs[other->thumb.pool];
		used -= storage->stride;
		iw_pool_release(storage, other->thumb_slot);
		other->thumb_slot = IW_SLOT_NONE;
		other->flags |= IW_ITEM_THUMB_MISSING;
	}
	return true;
}

static void install_thumbnail_locked(iw_folder_state* state, size_t index, iw_item* item,
                                     const iw_folder_picture* picture)
{
	uint32_t slot;
	const uint32_t pool = (uint32_t)picture->shape.pool;
	iw_slice_u8 dst;

	if (!picture->has_thumb || pool >= IW_THUMB_POOL_COUNT || picture->box_width != state->box_width ||
	    picture->box_height != state->box_height || picture->byte_count != state->thumbs[pool].slot_size ||
	    picture->bytes == NULL)
		return;
	if (item->thumb_slot == IW_SLOT_NONE && !thumbnail_room_locked(state, index, pool))
	{
		item->flags |= IW_ITEM_THUMB_MISSING;
		return;
	}
	if (!iw_pool_alloc(&state->thumbs[pool], &slot))
	{
		iw_log_warn(&app.log, IW_WSTR("Could not allocate a thumbnail slot"));
		return;
	}
	dst = iw_pool_slot(&state->thumbs[pool], slot);
	memcpy(dst.p, picture->bytes, picture->byte_count);
	if (item->thumb_slot != IW_SLOT_NONE) iw_pool_release(&state->thumbs[item->thumb.pool], item->thumb_slot);
	item->thumb = picture->shape;
	item->thumb_slot = slot;
	item->flags |= picture->folder_picture ? IW_ITEM_IMAGE_ICON : IW_ITEM_IMAGE;
}

/* The arena the listing's strings of the items live in: the search's while a search is shown. */
static iw_arena* item_arena_locked(iw_folder_state* state)
{
	return state->in_search_arena ? &state->search_arena : &state->arena;
}

/* SyncThumb: a picture's thumbnail and facts go to the item; a folder takes its count of pictures. */
static void sync_picture_locked(iw_folder_state* state, size_t index, iw_item* item, const iw_folder_picture* picture)
{
	item->flags &= ~(uint32_t)IW_ITEM_THUMB_MISSING;
	install_thumbnail_locked(state, index, item, picture);
	if (picture->has_thumb) item->flags |= picture->folder_picture ? IW_ITEM_IMAGE_ICON : IW_ITEM_IMAGE;
	if (picture->has_thumb && !picture->folder_picture)
	{
		item->width = (int32_t)picture->width;
		item->height = (int32_t)picture->height;
		item->depth = picture->depth;
		item->page_count = picture->page_count;
		item->image_flags = picture->image_flags;
		item->date_taken = picture->date_taken;
		if (item->tags.len != picture->tags.len ||
		    (item->tags.len != 0 && wmemcmp(item->tags.p, picture->tags.p, item->tags.len) != 0))
			item->tags = picture->tags.len != 0 ? iw_arena_wstring(item_arena_locked(state), picture->tags)
			                                    : iw_wstring_make(NULL, 0);
	}
	item->sub_item_count = picture->sub_item_count;
	if (picture->has_thumb && (picture->box_width != state->box_width || picture->box_height != state->box_height))
		item->flags |= IW_ITEM_THUMB_MISSING;
	if (picture->loaded) item->flags |= IW_ITEM_LOADED;
	item->flags |= IW_ITEM_INVALIDATE;
}

/* Folder::LoadJobEnd: the job's item, found by identity, takes the picture; LOADING is released whether or not the item is found. */
void iw_folder_job_end(iw_folder_state* state, const iw_folder_job* job, const iw_folder_picture* picture)
{
	size_t index;
	iw_lock_enter(&state->lock);
	index = job->generation == state->listing_generation ? index_of_hash_locked(state, job->hash_code, job->index)
	                                                     : SIZE_MAX;
	if (index != SIZE_MAX)
	{
		iw_item* item = &state->items[index];
		const bool was_image = item_is_image(item);
		item->flags &= ~(uint32_t)IW_ITEM_LOADING;
		if (!iw_flag_get(&state->abort))
		{
			const bool was_loaded = (item->flags & IW_ITEM_LOADED) != 0;
			sync_picture_locked(state, index, item, picture);
			if (item_is_image(item) && !was_image) ++state->image_count;
			if (!was_loaded && (item->flags & IW_ITEM_LOADED) != 0) ++state->loaded_count;
			state->time_last = GetTickCount();
		}
	}
	iw_lock_leave(&state->lock);
}

void iw_folder_box(iw_folder_state* state, int32_t* box_width, int32_t* box_height)
{
	iw_lock_enter(&state->lock);
	*box_width = state->box_width;
	*box_height = state->box_height;
	iw_lock_leave(&state->lock);
}

IShellFolder* iw_folder_search_root(iw_folder_state* state, iw_arena* a, iw_wstring* key)
{
	IShellFolder* shell = NULL;
	iw_lock_enter(&state->lock);
	if (state->shell != NULL)
	{
		shell = state->shell;
		IShellFolder_AddRef(shell);
		*key = iw_arena_wstring(a, state->key);
	}
	else
	{
		*key = iw_wstring_make(NULL, 0);
	}
	iw_lock_leave(&state->lock);
	return shell;
}

uint32_t iw_folder_search_take(iw_folder_state* state, iw_arena* scratch, iw_search_spec* spec, iw_search_type* type)
{
	uint32_t generation = 0;
	iw_lock_enter(&state->lock);
	if (state->search_pending)
	{
		state->search_pending = false;
		*spec = state->search;
		spec->text = iw_arena_wstring(scratch, state->search.text);
		*type = state->search_type;
		iw_flag_set(&state->abort, false);
		generation = state->search_generation;
	}
	iw_lock_leave(&state->lock);
	return generation;
}

bool iw_folder_search_current(iw_folder_state* state, uint32_t generation)
{
	bool current;
	iw_lock_enter(&state->lock);
	current = generation != 0 && generation == state->search_generation && state->search_mode;
	iw_lock_leave(&state->lock);
	return current;
}

bool iw_folder_search_set_folder(iw_folder_state* state, uint32_t generation, iw_wstring folder)
{
	bool current;
	iw_lock_enter(&state->lock);
	current = generation == state->search_generation && state->search_mode;
	if (current) state->search_folder = iw_arena_wstring(&state->search_arena, folder);
	iw_lock_leave(&state->lock);
	return current;
}

iw_wstring iw_folder_search_folder(iw_folder_state* state)
{
	iw_wstring folder;
	iw_lock_enter(&state->lock);
	folder = state->search_folder;
	iw_lock_leave(&state->lock);
	return folder;
}

/* Makes room in the search's array (in search_arena) for needed items. Under the lock. */
static bool items_reserve_search(iw_folder_state* state, size_t needed)
{
	size_t capacity;
	size_t bytes;
	void* grown;

	if (needed <= state->item_capacity) return true;
	capacity = state->item_capacity == 0 ? FOLDER_INITIAL_ITEMS : state->item_capacity * 2;
	if (capacity < needed) capacity = needed;
	if (!iw_mul_size(capacity, sizeof(iw_item), &bytes)) return false;
	grown = iw_arena_grow(&state->search_arena, state->items, state->item_capacity * sizeof(iw_item), bytes,
	                      _Alignof(iw_item));
	if (grown == NULL) return false;
	state->items = (iw_item*)grown;
	state->item_capacity = capacity;
	return true;
}

bool iw_folder_publish_match(iw_folder_state* state, uint32_t generation, iw_item* candidate,
                             const iw_folder_picture* picture, uint32_t* count)
{
	bool published = false;
	iw_lock_enter(&state->lock);
	if (generation == state->search_generation && state->search_mode && state->in_search_arena &&
	    items_reserve_search(state, state->item_count + 1))
	{
		iw_item kept;
		if (item_move(&kept, &state->search_arena, candidate))
		{
			kept.flags |= IW_ITEM_IS_SEARCH_RESULT;
			kept.thumb_slot = IW_SLOT_NONE;
			sync_picture_locked(state, state->item_count, &kept, picture);
			state->items[state->item_count++] = kept;
			*count = (uint32_t)state->item_count;
			published = true;
		}
	}
	iw_lock_leave(&state->lock);
	return published;
}

bool iw_folder_search_finish(iw_folder_state* state, uint32_t generation, uint32_t* count)
{
	bool finished = false;
	iw_lock_enter(&state->lock);
	if (generation == state->search_generation)
	{
		state->searching = false;
		*count = (uint32_t)state->item_count;
		finished = true;
	}
	iw_lock_leave(&state->lock);
	return finished;
}
