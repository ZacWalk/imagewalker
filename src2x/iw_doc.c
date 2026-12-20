/* ImageWalker 2.0, 2.2 and 2.3 in C: the shown document, its undo history and the save rules (iw_doc.h).

   The rules are the legacy's ImageState (ViewModelImage.h) and its stream commit (FileStreams.h). An in-place save checks
   the stamp taken when the file was read: a file that changed, or a document with no stamp, refuses the write before any
   byte is written, and the commit replaces the file only while it is still the one expected (iw_file.c keeps the original
   under "<stem>-original<ext>"). Save As never replaces a file. An undo snapshot is the picture serialised into one byte
   stream, deflated at zlib's best level, and packed into one block with its action text and its dirty flag. */

#include "iw_doc.h"
#include "iw_ui.h"

#include <zlib.h>

#include <string.h>

#define IW_DOC_SNAPSHOT_MAGIC 0x32445749u /* "IWD2": a serialised picture */
#define IW_DOC_UNDO_MAGIC 0x4F554449u     /* the undo block: "IDUO" */
#define IW_DOC_UNDO_VERSION 1u
#define IW_DOC_HEADER_BYTES 44u      /* the snapshot's magic and the image's ten values */
#define IW_DOC_PAGE_HEADER_BYTES 44u /* a page's values, and its palette count */

/* What one undo block is packed from. */
typedef struct iw_undo_draft
{
	iw_wstring action; /* what the Undo prompt names, in UTF-16 as the prompt shows it */
	iw_view_u8 data;   /* the deflated snapshot */
	uint32_t dirty;
	uint32_t raw_size; /* the serialised snapshot's size, which inflate reproduces */
} iw_undo_draft;

static iw_status iw_doc_fail(iw_error* error, iw_status status, const char* text)
{
	iw_error_set(error, status, text);
	return status;
}

/* A NUL-terminated copy of s in arena, for the system calls. Null for an empty string or when the arena refuses it. */
static iw_wstring iw_doc_wcopy(iw_arena* arena, iw_wstring s)
{
	wchar_t* copy = iw_arena_alloc_uninit(arena, (s.len + 1) * sizeof(wchar_t), sizeof(wchar_t));

	if (copy == NULL) return iw_wstring_make(NULL, 0);
	if (s.len != 0) memcpy(copy, s.p, s.len * sizeof(wchar_t));
	copy[s.len] = L'\0';
	return iw_wstring_make(copy, s.len);
}

/* The bytes a snapshot of image takes, false when they do not fit a 32-bit size. */
static bool iw_doc_snapshot_size(const iw_image* image, uint32_t* total)
{
	size_t sum = IW_DOC_HEADER_BYTES;
	uint32_t k, p;

	for (k = 0; k < IW_META_COUNT; ++k)
	{
		if (!iw_add_size(sum, 4, &sum) || !iw_add_size(sum, image->metadata[k].len, &sum)) return false;
	}
	if (!iw_add_size(sum, 4, &sum) || !iw_add_size(sum, image->raw_bytes.len, &sum)) return false;
	for (p = 0; p < image->page_count; ++p)
	{
		const iw_page* page = &image->pages[p];
		size_t palette = (size_t)iw_palette_entries(page->format) * 4;

		if (!iw_add_size(sum, IW_DOC_PAGE_HEADER_BYTES, &sum) || !iw_add_size(sum, palette, &sum) ||
		    !iw_add_size(sum, 4, &sum) || !iw_add_size(sum, page->bits_len, &sum))
			return false;
	}
	return iw_size_to_u32(sum, total);
}

/* Writes image's values, its metadata copies, its JPEG or PNG bytes and each page: format, rectangle, stride, flags,
   background, transparent index, delay, palette and bitmap. The order is the reader's. */
static void iw_doc_snapshot_write(iw_writer* w, const iw_image* image)
{
	uint32_t k, p, n;

	iw_write_u32le(w, IW_DOC_SNAPSHOT_MAGIC);
	iw_write_u32le(w, image->flags);
	iw_write_u32le(w, image->orientation);
	iw_write_u32le(w, (uint32_t)image->width);
	iw_write_u32le(w, (uint32_t)image->height);
	iw_write_u32le(w, (uint32_t)image->original_width);
	iw_write_u32le(w, (uint32_t)image->original_height);
	iw_write_u32le(w, (uint32_t)image->original_format);
	iw_write_u32le(w, (uint32_t)image->x_pels_per_meter);
	iw_write_u32le(w, (uint32_t)image->y_pels_per_meter);
	iw_write_u32le(w, image->page_count);
	for (k = 0; k < IW_META_COUNT; ++k)
	{
		iw_write_u32le(w, (uint32_t)image->metadata[k].len);
		iw_write_bytes(w, image->metadata[k]);
	}
	iw_write_u32le(w, (uint32_t)image->raw_bytes.len);
	iw_write_bytes(w, image->raw_bytes);
	for (p = 0; p < image->page_count; ++p)
	{
		const iw_page* page = &image->pages[p];
		const uint32_t entries = iw_palette_entries(page->format);

		iw_write_u32le(w, (uint32_t)page->format);
		iw_write_u32le(w, (uint32_t)page->left);
		iw_write_u32le(w, (uint32_t)page->top);
		iw_write_u32le(w, (uint32_t)page->width);
		iw_write_u32le(w, (uint32_t)page->height);
		iw_write_u32le(w, page->stride);
		iw_write_u32le(w, page->flags);
		iw_write_u32le(w, page->background);
		iw_write_u32le(w, page->transparent);
		iw_write_u32le(w, page->time_delay_ms);
		iw_write_u32le(w, entries);
		for (n = 0; n < entries; ++n) iw_write_u32le(w, page->palette[n]);
		iw_write_u32le(w, (uint32_t)page->bits_len);
		iw_write_bytes(w, iw_view_u8_make(page->bits, page->bits_len));
	}
}

/* A length-prefixed block read from r, copied into arena. */
static iw_status iw_doc_read_block(iw_reader* r, iw_arena* arena, iw_view_u8* out)
{
	const uint32_t len = iw_read_u32le(r);
	const iw_view_u8 src = iw_read_bytes(r, len);
	uint8_t* copy;

	if (r->failed) return IW_MALFORMED;
	if (len == 0)
	{
		*out = iw_view_u8_make(NULL, 0);
		return IW_OK;
	}
	copy = iw_arena_alloc_uninit(arena, len, 1);
	if (copy == NULL) return IW_RESOURCE_LIMIT;
	memcpy(copy, src.p, len);
	*out = iw_view_u8_make(copy, len);
	return IW_OK;
}

/* Reads a snapshot back into out, which must be initialised. Every size is checked against the page's own layout. */
static iw_status iw_doc_snapshot_read(iw_view_u8 bytes, iw_image* out, iw_error* error)
{
	iw_reader r = iw_reader_make(bytes);
	uint32_t k, p, n, page_count;
	iw_status status;

	if (iw_read_u32le(&r) != IW_DOC_SNAPSHOT_MAGIC)
		return iw_doc_fail(error, IW_MALFORMED, "The undo picture is damaged.");
	out->flags = iw_read_u32le(&r);
	out->orientation = iw_read_u32le(&r);
	out->width = (int32_t)iw_read_u32le(&r);
	out->height = (int32_t)iw_read_u32le(&r);
	out->original_width = (int32_t)iw_read_u32le(&r);
	out->original_height = (int32_t)iw_read_u32le(&r);
	const uint32_t source_format = iw_read_u32le(&r);
	if (source_format >= IW_PF_COUNT)
		return iw_doc_fail(error, IW_MALFORMED, "The undo picture is damaged.");
	out->original_format = (iw_pixel_format)source_format;
	out->x_pels_per_meter = (int32_t)iw_read_u32le(&r);
	out->y_pels_per_meter = (int32_t)iw_read_u32le(&r);
	page_count = iw_read_u32le(&r);
	for (k = 0; k < IW_META_COUNT; ++k)
	{
		status = iw_doc_read_block(&r, &out->arena, &out->metadata[k]);
		if (status != IW_OK) return iw_doc_fail(error, status, "The undo picture is damaged.");
	}
	status = iw_doc_read_block(&r, &out->arena, &out->raw_bytes);
	if (status != IW_OK) return iw_doc_fail(error, status, "The undo picture is damaged.");
	for (p = 0; p < page_count; ++p)
	{
		const uint32_t format = iw_read_u32le(&r);
		const int32_t left = (int32_t)iw_read_u32le(&r);
		const int32_t top = (int32_t)iw_read_u32le(&r);
		const int32_t width = (int32_t)iw_read_u32le(&r);
		const int32_t height = (int32_t)iw_read_u32le(&r);
		const uint32_t stride = iw_read_u32le(&r);
		const uint32_t flags = iw_read_u32le(&r);
		const uint32_t background = iw_read_u32le(&r);
		const uint32_t transparent = iw_read_u32le(&r);
		const uint32_t time_delay = iw_read_u32le(&r);
		const uint32_t entries = iw_read_u32le(&r);
		iw_page page;
		iw_view_u8 bits;
		uint32_t bits_len;

		if (r.failed || format >= IW_PF_COUNT || entries != iw_palette_entries((iw_pixel_format)format))
			return iw_doc_fail(error, IW_MALFORMED, "The undo picture is damaged.");
		status = iw_page_alloc(&out->arena, (iw_pixel_format)format, left, top, width, height, &page);
		if (status != IW_OK) return iw_doc_fail(error, status, "The undo picture is damaged.");
		if (page.stride != stride) return iw_doc_fail(error, IW_MALFORMED, "The undo picture is damaged.");
		for (n = 0; n < entries; ++n) page.palette[n] = iw_read_u32le(&r);
		bits_len = iw_read_u32le(&r);
		if (bits_len != page.bits_len) return iw_doc_fail(error, IW_MALFORMED, "The undo picture is damaged.");
		bits = iw_read_bytes(&r, bits_len);
		if (r.failed) return iw_doc_fail(error, IW_MALFORMED, "The undo picture is damaged.");
		memcpy(page.bits, bits.p, bits_len);
		page.flags = flags;
		page.background = background;
		page.transparent = transparent;
		page.time_delay_ms = time_delay;
		status = iw_image_append_page(out, &page);
		if (status != IW_OK) return iw_doc_fail(error, status, "The undo picture is damaged.");
	}
	if (r.failed) return iw_doc_fail(error, IW_MALFORMED, "The undo picture is damaged.");
	return IW_OK;
}

/* Deflates raw into scratch at zlib's best level. */
static iw_status iw_doc_deflate(iw_arena* scratch, iw_view_u8 raw, iw_view_u8* out)
{
	const uLong bound = compressBound((uLong)raw.len);
	uint8_t* dest = iw_arena_alloc_uninit(scratch, bound, 1);
	uLongf dest_len = bound;

	if (dest == NULL) return IW_RESOURCE_LIMIT;
	if (compress2(dest, &dest_len, raw.p, (uLong)raw.len, Z_BEST_COMPRESSION) != Z_OK) return IW_FAILED;
	*out = iw_view_u8_make(dest, dest_len);
	return IW_OK;
}

/* Inflates a snapshot of raw_size bytes into scratch. */
static iw_status iw_doc_inflate(iw_arena* scratch, iw_view_u8 packed, uint32_t raw_size, iw_view_u8* out)
{
	uint8_t* dest = iw_arena_alloc_uninit(scratch, raw_size == 0 ? 1 : raw_size, 1);
	uLongf dest_len = raw_size;

	if (dest == NULL) return IW_RESOURCE_LIMIT;
	if (uncompress(dest, &dest_len, packed.p, (uLong)packed.len) != Z_OK || dest_len != raw_size) return IW_MALFORMED;
	*out = iw_view_u8_make(dest, raw_size);
	return IW_OK;
}

/* The undo block's layout: the struct first, then the action text (UTF-16, aligned for wchar_t) and the deflated data. */
static void iw_undo_layout(iw_packer* p, const void* draft_ptr)
{
	const iw_undo_draft* d = draft_ptr;
	const iw_ref head = iw_pack_space(p, sizeof(iw_undo_block), 8);
	iw_undo_block* out = iw_packer_at(p, head);
	const iw_ref action = iw_pack_space(p, d->action.len * sizeof(wchar_t), sizeof(wchar_t));
	const iw_ref data = iw_pack_bytes(p, d->data);

	if (out != NULL)
	{
		if (d->action.len != 0) memcpy(iw_packer_at(p, action), d->action.p, d->action.len * sizeof(wchar_t));
		out->action = action;
		out->data = data;
		out->dirty = d->dirty;
		out->raw_size = d->raw_size;
	}
}

/* Records the picture doc holds now as the newest undo snapshot, with its action and dirty flag. The oldest is dropped
   when the list holds its limit. False when the snapshot cannot be kept; the picture is then replaced all the same. */
static bool iw_doc_record(iw_doc_state* doc, iw_wstring action, bool dirty)
{
	uint32_t size = 0;
	iw_arena scratch;
	iw_writer w;
	iw_view_u8 raw, packed;
	iw_undo_draft draft;
	const iw_block* block;
	iw_status status;
	uint8_t* buffer;

	if (!iw_doc_snapshot_size(&doc->image, &size)) return false;
	iw_arena_init_growable(&scratch, (size_t)1 << 20);
	buffer = iw_arena_alloc_uninit(&scratch, size, 4);
	if (buffer == NULL)
	{
		iw_arena_free(&scratch);
		return false;
	}
	w = iw_writer_make(iw_slice_u8_make(buffer, size));
	iw_doc_snapshot_write(&w, &doc->image);
	if (w.failed || w.pos != size)
	{
		iw_arena_free(&scratch);
		return false;
	}
	raw = iw_view_u8_make(buffer, size);
	status = iw_doc_deflate(&scratch, raw, &packed);
	if (status != IW_OK)
	{
		iw_arena_free(&scratch);
		return false;
	}
	draft.action = action;
	draft.data = packed;
	draft.dirty = dirty ? 1u : 0u;
	draft.raw_size = size;
	block = iw_pack(iw_undo_layout, &draft, IW_DOC_UNDO_MAGIC, IW_DOC_UNDO_VERSION);
	iw_arena_free(&scratch);
	if (block == NULL) return false;

	/* The legacy trims the list to ten before it adds one, so eleven snapshots at most are held. */
	while (doc->undo_count >= IW_UNDO_LIMIT)
	{
		uint32_t i;

		iw_block_free((const iw_block*)doc->undo[0]);
		for (i = 0; i + 1 < doc->undo_count; ++i) doc->undo[i] = doc->undo[i + 1];
		doc->undo[doc->undo_count - 1] = NULL;
		doc->undo_count--;
	}
	doc->undo[doc->undo_count++] = (const iw_undo_block*)block;
	return true;
}

/* Shows an error the save could not make, in the owner's window. */
static void iw_doc_show_error(HWND owner, const iw_error* error)
{
	wchar_t text[sizeof error->text];

	if (MultiByteToWideChar(CP_UTF8, 0, error->text, -1, text, (int)(sizeof text / sizeof text[0])) <= 0)
		text[0] = L'\0';
	MessageBoxW(owner, text, L"ImageWalker", MB_OK | MB_ICONERROR);
}

/* The loader an in-place save writes with: the one the file was saved or opened as, else the one its name gives. */
static const iw_loader* iw_doc_save_loader(const iw_doc_state* doc)
{
	const iw_loader* loader = doc->saved_key.len != 0 ? iw_loader_find(doc->saved_key) : NULL;

	if (loader == NULL) loader = iw_loader_for_extension(iw_path_extension(doc->path));
	return loader;
}

iw_status iw_doc_open(iw_doc_state* doc, iw_wstring path, const iw_file_stamp* stamp, iw_image* image, iw_error* error)
{
	iw_doc_close(doc);
	iw_arena_init_growable(&doc->arena, 1024);
	doc->path = iw_doc_wcopy(&doc->arena, path);
	if (doc->path.p == NULL && path.len != 0)
	{
		iw_arena_free(&doc->arena);
		return iw_doc_fail(error, IW_RESOURCE_LIMIT, "Not enough memory to open the picture.");
	}
	doc->image = *image;
	iw_image_init(image);
	if (stamp != NULL) doc->loaded_stamp = *stamp;
	else memset(&doc->loaded_stamp, 0, sizeof doc->loaded_stamp);
	doc->saved_key = iw_wstring_make(NULL, 0);
	doc->dirty = false;
	doc->placeholder = false;
	doc->saving = false;
	return IW_OK;
}

bool iw_doc_can_replace(iw_doc_state* doc, HWND owner, const iw_codec_settings* settings, iw_progress progress)
{
	iw_error error;
	iw_status status;
	int answer;

	if (!doc->dirty || doc->image.page_count == 0) return true;
	answer = iw_dlg_save_changes_doc(owner, doc);
	if (answer == IDNO) return true;
	if (answer != IDYES) return false;
	memset(&error, 0, sizeof error);
	status = iw_doc_save(doc, settings, progress, &error);
	if (status == IW_OK) return true;
	if (status != IW_CANCELLED) iw_doc_show_error(owner, &error);
	return false;
}

iw_status iw_doc_save(iw_doc_state* doc, const iw_codec_settings* settings, iw_progress progress, iw_error* error)
{
	iw_file_temp temp;
	iw_file_stamp now;
	const iw_loader* loader;
	iw_status status;

	if (doc->placeholder) return iw_doc_fail(error, IW_FAILED, "Open the full picture before saving.");
	if (!doc->dirty)
	{
		iw_error_set(error, IW_CANCELLED, "");
		return IW_CANCELLED;
	}
	if (!doc->loaded_stamp.valid)
		return iw_doc_fail(error, IW_FAILED, "The original cannot be verified. Use Save As to keep it unchanged.");
	status = iw_file_stamp_take(&now, doc->path, true);
	if (status != IW_OK)
		return iw_doc_fail(error, IW_FAILED, "The original cannot be verified. Use Save As to keep it unchanged.");
	if (!iw_file_stamp_equal(&now, &doc->loaded_stamp))
		return iw_doc_fail(error, IW_CHANGED,
		                   "That file changed after it was opened or approved. Save a new copy instead.");
	loader = iw_doc_save_loader(doc);
	if (loader == NULL) return iw_doc_fail(error, IW_UNSUPPORTED, "The picture has no format it can be saved as.");

	memset(&temp, 0, sizeof temp);
	status = iw_file_temp_create_replacing(&temp, doc->path, &doc->loaded_stamp);
	if (status != IW_OK)
	{
		if (temp.error.status != IW_OK) *error = temp.error;
		else iw_error_set(error, status, "");
		return status;
	}
	doc->saving = true;
	status = iw_save_image(&doc->image, loader, settings, &temp, progress, error);
	if (status != IW_OK)
	{
		iw_file_temp_abort(&temp);
		doc->saving = false;
		return status;
	}
	status = iw_file_temp_commit(&temp, progress);
	doc->saving = false;
	if (status != IW_OK)
	{
		if (temp.error.status != IW_OK) *error = temp.error;
		else iw_error_set(error, status, "");
		return status;
	}
	doc->loaded_stamp = temp.committed;
	doc->dirty = false;
	doc->saved_key = loader->key;
	return IW_OK;
}

iw_status iw_doc_save_as(iw_doc_state* doc, iw_wstring destination, const iw_loader* loader,
                         const iw_codec_settings* settings, iw_progress progress, iw_error* error)
{
	iw_file_temp temp;
	iw_wstring target;
	iw_status status;

	if (doc->placeholder) return iw_doc_fail(error, IW_FAILED, "Open the full picture before saving.");
	if (destination.len == 0) return iw_doc_fail(error, IW_FAILED, "Choose a new filename.");
	if (loader == NULL) loader = iw_loader_for_extension(iw_path_extension(destination));
	if (loader == NULL) return iw_doc_fail(error, IW_UNSUPPORTED, "The file name has no format it can be saved as.");
	target = iw_doc_wcopy(&doc->arena, destination);
	if (target.p == NULL) return iw_doc_fail(error, IW_RESOURCE_LIMIT, "Not enough memory to save the picture.");
	if (GetFileAttributesW(target.p) != INVALID_FILE_ATTRIBUTES)
		return iw_doc_fail(error, IW_EXISTS, "Save As does not replace existing files. Choose a new filename.");

	memset(&temp, 0, sizeof temp);
	status = iw_file_temp_create(&temp, target, IW_WSTR(".iw-output-"), true);
	if (status != IW_OK)
	{
		if (temp.error.status != IW_OK) *error = temp.error;
		else iw_error_set(error, status, "");
		return status;
	}
	doc->saving = true;
	status = iw_save_image(&doc->image, loader, settings, &temp, progress, error);
	if (status != IW_OK)
	{
		iw_file_temp_abort(&temp);
		doc->saving = false;
		return status;
	}
	status = iw_file_temp_commit(&temp, progress);
	doc->saving = false;
	if (status != IW_OK)
	{
		if (temp.error.status != IW_OK) *error = temp.error;
		else iw_error_set(error, status, "");
		return status;
	}
	doc->path = target;
	doc->loaded_stamp = temp.committed;
	doc->dirty = false;
	doc->saved_key = loader->key;
	return IW_OK;
}

iw_status iw_doc_set_with_history(iw_doc_state* doc, iw_image* replacement, iw_wstring action, iw_error* error)
{
	(void)error;
	if (doc->image.page_count != 0) (void)iw_doc_record(doc, action, doc->dirty);
	iw_image_free(&doc->image);
	doc->image = *replacement;
	iw_image_init(replacement);
	doc->dirty = true;
	return IW_OK;
}

iw_status iw_doc_undo(iw_doc_state* doc, iw_error* error)
{
	const iw_undo_block* u;
	iw_arena scratch;
	iw_image restored;
	iw_view_u8 raw;
	iw_status status;

	if (doc->undo_count == 0) return iw_doc_fail(error, IW_FAILED, "");
	u = doc->undo[doc->undo_count - 1];
	iw_arena_init_growable(&scratch, (size_t)1 << 20);
	status = iw_doc_inflate(&scratch, iw_block_bytes((const iw_block*)u, u->data), u->raw_size, &raw);
	iw_image_init(&restored);
	if (status == IW_OK) status = iw_doc_snapshot_read(raw, &restored, error);
	iw_arena_free(&scratch);
	if (status != IW_OK)
	{
		iw_image_free(&restored);
		return status;
	}
	iw_image_free(&doc->image);
	doc->image = restored;
	doc->dirty = u->dirty != 0;
	iw_block_free((const iw_block*)u);
	doc->undo[--doc->undo_count] = NULL;
	return IW_OK;
}

iw_wstring iw_doc_undo_action(const iw_doc_state* doc)
{
	const iw_undo_block* u;
	iw_view_u8 text;

	if (doc->undo_count == 0) return iw_wstring_make(NULL, 0);
	u = doc->undo[doc->undo_count - 1];
	text = iw_block_bytes((const iw_block*)u, u->action);
	return iw_wstring_make((const wchar_t*)(const void*)text.p, text.len / sizeof(wchar_t));
}

bool iw_doc_can_undo(const iw_doc_state* doc)
{
	return doc->undo_count != 0;
}

void iw_doc_close(iw_doc_state* doc)
{
	uint32_t i;

	for (i = 0; i < doc->undo_count; ++i) iw_block_free((const iw_block*)doc->undo[i]);
	iw_image_free(&doc->image);
	iw_arena_free(&doc->arena);
	memset(doc, 0, sizeof *doc);
}
