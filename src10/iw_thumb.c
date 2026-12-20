/* Folder listings and thumbnails (Thumb.h, Thumb.cpp), and the thumbnail grid the items pane lays out. */

#include "iw_app.h"

/* A listing's arena grows in chunks of this size. */
#define IW_LISTING_CHUNK_BYTES (64 * 1024)

static int32_t iw_min32(int32_t a, int32_t b)
{
	return a < b ? a : b;
}

static int32_t iw_max32(int32_t a, int32_t b)
{
	return a > b ? a : b;
}

/* A zeroed grid has no columns yet, and lays out as one. */
static int32_t iw_grid_columns(const iw_thumb_grid* grid)
{
	return grid->columns > 0 ? grid->columns : 1;
}

int32_t iw_grid_cell_width(const iw_thumb_grid* grid)
{
	return grid->edge + 4 * iw_ui_px(IW_THUMB_PADDING);
}

void iw_grid_layout(iw_thumb_grid* grid, int32_t width, int32_t count, int32_t size, int32_t caption_height)
{
	int32_t cell_width;
	grid->edge = iw_min32(size, iw_max32(1, width - 4 * iw_ui_px(IW_THUMB_PADDING)));
	cell_width = iw_grid_cell_width(grid);
	grid->row_height = cell_width + caption_height;
	grid->columns = iw_max32(1, iw_min32(count, width / cell_width));
	grid->left = iw_max32(0, (width - grid->columns * cell_width) / 2);
}

RECT iw_grid_cell(const iw_thumb_grid* grid, int32_t index)
{
	int32_t columns = iw_grid_columns(grid);
	int32_t cell_width = iw_grid_cell_width(grid);
	RECT cell;
	cell.left = grid->left + (index % columns) * cell_width;
	cell.top = (index / columns) * grid->row_height;
	cell.right = cell.left + cell_width;
	cell.bottom = cell.top + grid->row_height;
	return cell;
}

int32_t iw_grid_hit(const iw_thumb_grid* grid, POINT point, int32_t count)
{
	int32_t columns = iw_grid_columns(grid);
	int32_t cell_width = iw_grid_cell_width(grid);
	int32_t index;
	if (grid->row_height <= 0 || point.x < grid->left || point.x >= grid->left + columns * cell_width || point.y < 0 ||
	    count == 0 || point.y / grid->row_height > (count - 1) / columns)
		return -1;
	index = (point.y / grid->row_height) * columns + (point.x - grid->left) / cell_width;
	return index < count ? index : -1;
}

RECT iw_thumb_image_rect(RECT cell, SIZE size, int32_t edge)
{
	const int32_t box_left = cell.left + 2 * iw_ui_px(IW_THUMB_PADDING);
	const int32_t box_top = cell.top + 2 * iw_ui_px(IW_THUMB_PADDING);
	RECT rect;
	if (size.cx > edge || size.cy > edge)
	{
		SIZE box = {edge, edge};
		size = iw_fit_to_box(size, box);
	}
	rect.left = box_left + (edge - size.cx) / 2;
	rect.top = box_top + (edge - size.cy) / 2;
	rect.right = rect.left + size.cx;
	rect.bottom = rect.top + size.cy;
	return rect;
}

bool iw_thumb_is_folder(const iw_thumb* thumb)
{
	return (thumb->attribs & ((uint32_t)SFGAO_FOLDER | (uint32_t)SFGAO_STREAM)) == (uint32_t)SFGAO_FOLDER;
}

bool iw_thumb_loadable(const iw_thumb* thumb)
{
	return (thumb->attribs & (uint32_t)SFGAO_FILESYSTEM) != 0 && !iw_thumb_is_folder(thumb);
}

/* The three bytes after the name's last dot, lower-cased and packed high byte first, taken from the name's UTF-8
   bytes; zero when there is no dot. */
static uint32_t iw_thumb_extension_of(const WCHAR* name)
{
	char utf8[MAX_PATH * 3];
	size_t units = 0;
	int bytes;
	size_t start;
	uint32_t packed = 0;
	while (units < MAX_PATH && name[units] != 0) ++units;
	bytes = WideCharToMultiByte(CP_UTF8, 0, name, (int)units, utf8, (int)sizeof utf8, NULL, NULL);
	if (bytes <= 0) return 0;
	start = (size_t)bytes;
	while (start != 0 && utf8[start - 1] != '.') --start;
	if (start == 0) return 0;
	for (size_t i = 0; i < 3; ++i)
	{
		uint8_t ch = (uint8_t)(start + i < (size_t)bytes ? (uint8_t)utf8[start + i] : 0);
		if (ch >= 'A' && ch <= 'Z') ch = (uint8_t)(ch + ('a' - 'A'));
		packed = (packed << 8) | ch;
	}
	return packed;
}

static bool iw_thumb_refresh(iw_thumb* thumb, const iw_shell_folder* shell)
{
	SFGAOF attribs = (SFGAOF)(SFGAO_LINK | SFGAO_FOLDER | SFGAO_STREAM | SFGAO_FILESYSTEM | SFGAO_GHOSTED |
	                          SFGAO_DROPTARGET);
	LPCITEMIDLIST child = thumb->pidl;
	WIN32_FIND_DATAW find;
	if (FAILED(IShellFolder_GetAttributesOf(shell->folder, 1, &child, &attribs))) return false;
	thumb->attribs = (uint32_t)attribs;
	if ((attribs & SFGAO_FILESYSTEM) == 0) return true;
	memset(&find, 0, sizeof find);
	if (FAILED(SHGetDataFromIDListW(shell->folder, child, SHGDFIL_FINDDATA, &find, (int)sizeof find))) return false;
	thumb->time_file = find.ftLastWriteTime;
	thumb->size_file = (int64_t)(((uint64_t)find.nFileSizeHigh << 32) | find.nFileSizeLow);
	thumb->extension = iw_thumb_extension_of(find.cFileName);
	return true;
}

/* CompareIDs puts a signed 16-bit value in the HRESULT's low word: 0xFFFF is "before". */
int32_t iw_thumb_compare_name(const iw_shell_folder* folder, iw_thumb* a, iw_thumb* b)
{
	HRESULT hr = IShellFolder_CompareIDs(folder->folder, 0, a->pidl, b->pidl);
	return (int16_t)(uint16_t)((uint32_t)hr & 0xFFFFu);
}

int32_t iw_thumb_compare_size(const iw_shell_folder* folder, iw_thumb* a, iw_thumb* b)
{
	const bool folder_a = iw_thumb_is_folder(a);
	int32_t order;
	if (folder_a != iw_thumb_is_folder(b)) return folder_a ? -1 : 1;
	if (folder_a) return iw_thumb_compare_name(folder, a, b);
	order = a->size_file < b->size_file ? -1 : (a->size_file > b->size_file ? 1 : 0);
	return order == 0 ? iw_thumb_compare_name(folder, a, b) : order;
}

int32_t iw_thumb_compare_type(const iw_shell_folder* folder, iw_thumb* a, iw_thumb* b)
{
	const bool folder_a = iw_thumb_is_folder(a);
	int32_t order;
	if (folder_a != iw_thumb_is_folder(b)) return folder_a ? -1 : 1;
	if (folder_a) return iw_thumb_compare_name(folder, a, b);
	order = a->extension < b->extension ? -1 : (a->extension > b->extension ? 1 : 0);
	return order == 0 ? iw_thumb_compare_name(folder, a, b) : order;
}

int32_t iw_thumb_compare_date(const iw_shell_folder* folder, iw_thumb* a, iw_thumb* b)
{
	const bool folder_a = iw_thumb_is_folder(a);
	int32_t order;
	if (folder_a != iw_thumb_is_folder(b)) return folder_a ? -1 : 1;
	if (folder_a) return iw_thumb_compare_name(folder, a, b);
	order = CompareFileTime(&a->time_file, &b->time_file);
	return order == 0 ? iw_thumb_compare_name(folder, a, b) : order;
}

static size_t iw_folder_slot(uint32_t key, size_t mask)
{
	uint32_t h = key;
	h ^= h >> 16;
	h *= UINT32_C(0x85EBCA6B);
	h ^= h >> 13;
	return (size_t)h & mask;
}

/* The thumb whose key is key, or null. It only reads the listing, so the probes below can hold it as const. */
static iw_thumb* iw_folder_lookup(const iw_folder* folder, uint32_t key)
{
	size_t mask;
	size_t slot;
	if (folder->index_capacity == 0) return NULL;
	mask = folder->index_capacity - 1;
	for (slot = iw_folder_slot(key, mask);; slot = (slot + 1) & mask)
	{
		uint32_t entry = folder->index[slot];
		if (entry == 0) return NULL;
		IW_CHECK(entry <= folder->count);
		if (folder->thumbs[entry - 1].key == key) return &folder->thumbs[entry - 1];
	}
}

iw_thumb* iw_folder_find(iw_folder* folder, uint32_t key)
{
	return iw_folder_lookup(folder, key);
}

static void iw_folder_index_put(iw_folder* folder, size_t position)
{
	size_t mask;
	size_t slot;
	IW_CHECK(position < folder->count);
	mask = folder->index_capacity - 1;
	slot = iw_folder_slot(folder->thumbs[position].key, mask);
	while (folder->index[slot] != 0) slot = (slot + 1) & mask;
	folder->index[slot] = (uint32_t)(position + 1);
}

/* Keeps the index at most half full. */
static bool iw_folder_reserve_index(iw_folder* folder, size_t entries)
{
	size_t capacity;
	uint32_t* table;
	if (folder->index_capacity != 0 && entries <= folder->index_capacity / 2) return true;
	capacity = folder->index_capacity != 0 ? folder->index_capacity * 2 : 16;
	while (entries > capacity / 2) capacity *= 2;
	table = (uint32_t*)iw_arena_array(&folder->arena, capacity, sizeof(uint32_t), _Alignof(uint32_t));
	if (table == NULL) return false;
	folder->index = table;
	folder->index_capacity = capacity;
	for (size_t i = 0; i < folder->count; ++i) iw_folder_index_put(folder, i);
	return true;
}

static bool iw_folder_reserve_thumbs(iw_folder* folder, size_t need)
{
	size_t capacity = folder->capacity;
	size_t old_bytes;
	size_t new_bytes;
	iw_thumb* grown;
	if (need <= capacity) return true;
	capacity = capacity != 0 ? capacity : 16;
	while (capacity < need) capacity *= 2;
	if (!iw_mul_size(folder->capacity, sizeof(iw_thumb), &old_bytes) ||
	    !iw_mul_size(capacity, sizeof(iw_thumb), &new_bytes))
		return false;
	grown = (iw_thumb*)iw_arena_grow(&folder->arena, folder->thumbs, old_bytes, new_bytes, _Alignof(iw_thumb));
	if (grown == NULL) return false;
	folder->thumbs = grown;
	folder->capacity = capacity;
	return true;
}

static bool iw_folder_add(iw_folder* folder, const iw_thumb* thumb)
{
	size_t count = folder->count + 1;
	if (count > UINT32_MAX || !iw_folder_reserve_thumbs(folder, count) || !iw_folder_reserve_index(folder, count))
		return false;
	folder->thumbs[folder->count] = *thumb;
	folder->count = count;
	iw_folder_index_put(folder, count - 1);
	return true;
}

static void iw_thumb_swap(iw_thumb* a, iw_thumb* b)
{
	iw_thumb held = *a;
	*a = *b;
	*b = held;
}

static void iw_thumb_sift_down(iw_thumb* thumbs, size_t root, size_t count)
{
	for (;;)
	{
		size_t child = 2 * root + 1;
		if (child >= count) return;
		if (child + 1 < count && thumbs[child].key < thumbs[child + 1].key) ++child;
		if (thumbs[root].key >= thumbs[child].key) return;
		iw_thumb_swap(&thumbs[root], &thumbs[child]);
		root = child;
	}
}

/* An in-place heap sort by key: keys are unique, so the order is the one the old map iterated. */
static void iw_thumb_sort_by_key(iw_thumb* thumbs, size_t count)
{
	for (size_t i = count / 2; i-- > 0;) iw_thumb_sift_down(thumbs, i, count);
	for (size_t end = count; end-- > 1;)
	{
		iw_thumb_swap(&thumbs[0], &thumbs[end]);
		iw_thumb_sift_down(thumbs, 0, end);
	}
}

/* The listing is kept in key order: the old map's iteration order, which the items' stable sort starts from. */
static void iw_folder_sort(iw_folder* folder)
{
	iw_thumb_sort_by_key(folder->thumbs, folder->count);
	if (folder->index_capacity == 0) return;
	memset(folder->index, 0, folder->index_capacity * sizeof(uint32_t));
	for (size_t i = 0; i < folder->count; ++i) iw_folder_index_put(folder, i);
}

static void iw_folder_set_delete_flags(iw_folder* folder, bool value)
{
	for (size_t i = 0; i < folder->count; ++i) folder->thumbs[i].delete_flag = value;
}

/* The listing's copy of an item's PIDL, in its arena. */
static LPCITEMIDLIST iw_folder_listing_pidl(iw_folder* fresh, LPCITEMIDLIST pidl, uint32_t size)
{
	uint8_t* copy = (uint8_t*)iw_arena_alloc_uninit(&fresh->arena, size, _Alignof(USHORT));
	if (copy == NULL) return NULL;
	memcpy(copy, pidl, size);
	return (LPCITEMIDLIST)copy;
}

/* FindItemKey over the map the old code probed: the fresh listing and the old one together, old may be null. */
static uint32_t iw_folder_probe_key(const iw_folder* fresh, const iw_folder* old, const iw_item* probe, uint32_t size)
{
	uint32_t key = iw_item_hash_key(probe);
	for (;; ++key)
	{
		const iw_thumb* taken = iw_folder_lookup(fresh, key);
		if (taken == NULL && old != NULL) taken = iw_folder_lookup(old, key);
		if (taken == NULL || (taken->pidl_size == size && memcmp(taken->pidl, probe->pidl, size) == 0)) return key;
	}
}

/* The key an item takes in an open listing: its hash, moved on past any key another item holds (FindItemKey). */
uint32_t iw_folder_key_of(const iw_folder* folder, const iw_item* item)
{
	return iw_folder_probe_key(folder, NULL, item, iw_item_size(item));
}

/* Lists one enumerated item in the fresh listing, moving its thumbnail from the old one when it has one. Takes
   ownership of pidl. */
static bool iw_folder_admit(iw_folder* fresh, iw_folder* old, const iw_shell_folder* shell, LPITEMIDLIST pidl)
{
	iw_item probe = {pidl};
	uint32_t size = iw_item_size(&probe);
	uint32_t key = iw_folder_probe_key(fresh, old, &probe, size);
	bool ok = true;
	if (iw_folder_find(fresh, key) == NULL)
	{
		iw_thumb thumb = {0};
		iw_thumb* kept = iw_folder_find(old, key);
		LPCITEMIDLIST stored = iw_folder_listing_pidl(fresh, pidl, size);
		ok = stored != NULL;
		if (ok)
		{
			thumb.key = key;
			thumb.pidl = stored;
			thumb.pidl_size = size;
			const bool read = iw_thumb_refresh(&thumb, shell);
			const bool unchanged = read && kept != NULL && thumb.attribs == kept->attribs &&
			                       thumb.size_file == kept->size_file && thumb.extension == kept->extension &&
			                       CompareFileTime(&thumb.time_file, &kept->time_file) == 0;
			if (unchanged)
			{
				thumb.dib = kept->dib;
				thumb.decoded_edge = kept->decoded_edge;
			}
			ok = iw_folder_add(fresh, &thumb);
			if (ok && unchanged) kept->delete_flag = false;
		}
	}
	CoTaskMemFree(pidl);
	return ok;
}

bool iw_folder_refresh(iw_folder* folder)
{
	iw_folder fresh = {0};
	iw_shell_items items = {NULL};
	HRESULT result;
	bool ok;
	iw_arena_init_growable(&fresh.arena, IW_LISTING_CHUNK_BYTES);
	iw_folder_set_delete_flags(folder, true);
	result = iw_shell_items_create(&items, folder->owner, &folder->shell,
	                               SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN);
	if (SUCCEEDED(result))
	{
		for (;;)
		{
			LPITEMIDLIST pidl = NULL;
			result = iw_shell_items_next(&items, &pidl);
			if (result != S_OK) break;
			if (pidl == NULL)
			{
				result = E_FAIL;
				break;
			}
			if (!iw_folder_admit(&fresh, folder, &folder->shell, pidl))
			{
				result = E_OUTOFMEMORY;
				break;
			}
		}
	}
	iw_shell_items_close(&items);
	ok = SUCCEEDED(result);

	/* A kept thumb's DIB now belongs to the fresh listing, so only the thumbs left behind close theirs. */
	if (ok)
	{
		for (size_t i = 0; i < folder->count; ++i)
		{
			if (folder->thumbs[i].delete_flag) iw_dib_close(&folder->thumbs[i].dib);
		}
		iw_folder_sort(&fresh);
		iw_arena_free(&folder->arena);
		folder->arena = fresh.arena;
		folder->thumbs = fresh.thumbs;
		folder->count = fresh.count;
		folder->capacity = fresh.capacity;
		folder->index = fresh.index;
		folder->index_capacity = fresh.index_capacity;
	}
	else
	{
		iw_arena_free(&fresh.arena);
		iw_folder_set_delete_flags(folder, false);
	}
	return ok;
}

bool iw_folder_open(iw_folder* folder, HWND owner, const iw_item* item)
{
	IW_CHECK(!folder->open);
	*folder = (iw_folder){0};
	folder->owner = owner;
	folder->item = iw_item_clone(item->pidl);
	iw_arena_init_growable(&folder->arena, IW_LISTING_CHUNK_BYTES);
	if (iw_item_is_null(&folder->item) || FAILED(iw_shell_folder_open(&folder->shell, &folder->item)) ||
	    !iw_folder_refresh(folder))
	{
		iw_folder_close(folder);
		return false;
	}
	folder->open = true;
	return true;
}

void iw_folder_close(iw_folder* folder)
{
	for (size_t i = 0; i < folder->count; ++i) iw_dib_close(&folder->thumbs[i].dib);
	iw_arena_free(&folder->arena);
	iw_item_free(&folder->item);
	iw_shell_folder_close(&folder->shell);
	*folder = (iw_folder){0};
}

/* The path is copied into the folder's arena, which keeps it until the folder closes or its listing is replaced. */
bool iw_folder_path(iw_folder* folder, iw_string* out)
{
	iw_string path;
	if (!iw_item_path(&folder->arena, &folder->item, &path)) return false;
	if (path.p[path.len - 1] != '\\')
	{
		iw_slice_u8 with = iw_arena_bytes(&folder->arena, path.len + 2);
		if (with.p == NULL) return false;
		iw_slice_u8_copy(with, iw_string_bytes(path));
		with.p[path.len] = '\\';
		path = iw_string_make(with.p, path.len + 1);
	}
	*out = path;
	return true;
}
