/* ImageWalker 2.0, 2.2 and 2.3 in C: the threads of the open folder. The folder watch (AppThreadFolder.h's
   WaitForFolderToChangeThread), the thumbnail and search decoder (DecodeThumbsThread), and the start of the viewer's loader, whose
   body is in iw_image_loader.c. The rules are the legacy's, with its limits: the watch gives up on its ninth consecutive wait
   failure, the decoder on its eleventh, and a search walks no deeper than 32 folders below its root.

   A worker holds no item and no pool slot across work that takes time. It copies what it needs under the folder's lock, decodes with
   the lock released, and publishes by identity under the lock, so a listing that was replaced meanwhile takes nothing. Each message
   carries a generation and, where there is one, a count; nothing is allocated per message. */

#define COBJMACROS
#include "iw_app.h"
#include "iw_folder.h"
#include "iw_meta.h"
#include "iw_shell.h"
#include "iw_ui.h"

#include "libfiles/exif.h"
#include "libfiles/properties.h"

#include <shlobj.h>
#include <string.h>
#include <windows.h>

/* A watch that fails this many waits in a row gives up on the ninth (the legacy's `++nWaitFailures > 8`). */
#define WATCH_MAX_WAIT_FAILURES 8
/* The decoder gives up on its eleventh consecutive failure (the legacy's `++nWaitFailures > 10`). */
#define THUMBS_MAX_WAIT_FAILURES 10
/* The deepest folder a search walks into (kMaxSearchDepth). */
#define SEARCH_MAX_DEPTH 32
/* Status messages come at most this often (statusUpdateTicks). */
#define STATUS_UPDATE_TICKS 500u
/* The first chunk of each worker's arenas. */
#define WORKER_ARENA_CHUNK (256u * 1024u)
/* The longest path the watch can hold. */
#define WATCH_PATH_CHARS 32768u

static HANDLE watch_arm_event;
static HANDLE thumb_wake_event;
/* The options the workers read, published by the UI thread from its settings (iw_folder_workers_set_options): WalkFolders and
   ShowHidden. */
static iw_flag option_walk_folders;
static iw_flag option_include_hidden;
/* Test seam: the next waits of the watch fail while this is positive. */
static volatile LONG watch_fail_requested;
static volatile LONG watch_fail_observed;

/* The cancel test of a decode: the process is exiting, the pass was aborted, or (for a search) the search was replaced. */
typedef struct cancel_context
{
	uint32_t generation;
	bool searching;
} cancel_context;

static bool worker_cancelled(const cancel_context* cancel)
{
	if (iw_thread_exit_requested(&app.workers.thumbnails) || iw_flag_get(&app.folder.abort)) return true;
	return cancel->searching && !iw_folder_search_current(&app.folder, cancel->generation);
}

static bool cancel_callback(void* ctx)
{
	return worker_cancelled((const cancel_context*)ctx);
}

static void report_callback(void* ctx, uint32_t done, uint32_t total)
{
	(void)ctx;
	(void)done;
	(void)total;
}

static iw_progress progress_for(cancel_context* cancel)
{
	iw_progress progress;
	progress.ctx = cancel;
	progress.cancelled = cancel_callback;
	progress.report = report_callback;
	return progress;
}

static uint64_t filetime_value(const FILETIME* ft)
{
	return ((uint64_t)ft->dwHighDateTime << 32) | (uint64_t)ft->dwLowDateTime;
}

/* The end of a name's extension, or the name's length when it has none (the dot is not part of the result). */
static size_t extension_start(iw_wstring name)
{
	size_t p;
	for (p = name.len; p > 0; --p)
	{
		if (name.p[p - 1] == L'.') return p - 1;
	}
	return name.len;
}

/* IsAllowedType: the extensions the decoder does not read (.EXE, .SCR and .DLL, which keep their icon). */
static bool is_decodable_name(iw_wstring path)
{
	const iw_wstring name = iw_path_file_name(path);
	const size_t dot = extension_start(name);
	if (dot >= name.len) return true;
	{
		const iw_wstring ext = iw_wstring_sub(name, dot, name.len - dot);
		return !(iw_wstring_eq_ci(ext, IW_WSTR(".exe")) || iw_wstring_eq_ci(ext, IW_WSTR(".scr")) ||
		         iw_wstring_eq_ci(ext, IW_WSTR(".dll")));
	}
}

/* IsFolderWalkImageType: the pictures a folder's thumbnail is taken from. */
static bool is_folder_walk_name(iw_wstring name)
{
	const size_t dot = extension_start(name);
	if (dot >= name.len) return false;
	{
		const iw_wstring ext = iw_wstring_sub(name, dot, name.len - dot);
		return iw_wstring_eq_ci(ext, IW_WSTR(".jpg")) || iw_wstring_eq_ci(ext, IW_WSTR(".tif")) ||
		       iw_wstring_eq_ci(ext, IW_WSTR(".gif")) || iw_wstring_eq_ci(ext, IW_WSTR(".bmp")) ||
		       iw_wstring_eq_ci(ext, IW_WSTR(".png"));
	}
}

static bool is_offline_attributes(DWORD attributes)
{
	return (attributes &
	        (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) != 0;
}

/* ---- Facts a decode gives the item ------------------------------------------------------------------------------------- */

/* The capture date as the legacy's CameraSettings.DateTaken holds it (Legacy.h's EXIF reader): libfiles' date of the EXIF block (its
   DateTimeOriginal, else its digitized date) when it has a time, read as the camera's clock showed it (SetLocalClock). 0 when the
   picture states none. */
static uint64_t picture_date_taken(const iw_image* image)
{
	const iw_view_u8 block = image->metadata[IW_META_EXIF];
	dd_view_u8 tiff;
	const lf_exif_metadata* exif = NULL;
	const lf_properties_result* props = NULL;
	dd_arena scratch;
	dd_pack exif_pack;
	dd_pack props_pack;
	uint64_t taken = 0;
	size_t skip = 0;

	if (block.len == 0) return 0;
	if (block.len >= 6 && memcmp(block.p, "Exif\0\0", 6) == 0) skip = 6;
	tiff = dd_view_u8_make(block.p + skip, block.len - skip);
	dd_arena_init_growable(&scratch, iw_dd_allocator(), 8 * 1024);
	memset(&exif_pack, 0, sizeof exif_pack);
	exif_pack.alloc = iw_dd_allocator();
	memset(&props_pack, 0, sizeof props_pack);
	props_pack.alloc = iw_dd_allocator();
	if (lf_read_exif(tiff, &scratch, &exif_pack, &exif, NULL) != DD_OK || exif == NULL)
	{
		dd_arena_free(&scratch);
		return 0;
	}

	if (lf_properties_from_exif(exif, &scratch, &props_pack, &props, NULL) == DD_OK && props != NULL)
	{
		const lf_date created = props->values.created;
		if (lf_date_valid(&created) && created.has_time != 0)
		{
			SYSTEMTIME st;
			FILETIME local;
			FILETIME utc;
			memset(&st, 0, sizeof st);
			st.wYear = (WORD)created.year;
			st.wMonth = (WORD)created.month;
			st.wDay = (WORD)created.day;
			st.wHour = (WORD)created.hour;
			st.wMinute = (WORD)created.minute;
			st.wSecond = (WORD)created.second;
			if (SystemTimeToFileTime(&st, &local) && LocalFileTimeToFileTime(&local, &utc))
				taken = filetime_value(&utc);
		}
		if (props_pack.allocated) dd_block_free(&props->block, props_pack.alloc);
	}
	if (exif_pack.allocated) dd_block_free(&exif->block, exif_pack.alloc);
	dd_arena_free(&scratch);
	return taken;
}

/* The facts of a picture the item keeps: the size the file states, the first page's depth, the pages, the metadata flags, the
   date and the keywords. The keywords stay in arena. */
static void picture_facts(const iw_image* image, iw_arena* arena, iw_folder_picture* picture)
{
	iw_meta_general general;
	iw_error error;

	picture->width = (uint32_t)image->original_width;
	picture->height = (uint32_t)image->original_height;
	if (image->page_count != 0)
	{
		const iw_page* page = &image->pages[0];
		const bool reduced = image->width > page->width || image->height > page->height;
		picture->depth = iw_pixel_bits(reduced && image->page_count == 1 ? image->original_format : page->format);
	}
	else picture->depth = 0;
	picture->page_count = image->page_count;
	picture->image_flags = image->flags & (IW_IMAGE_HAS_ERROR | IW_IMAGE_HAS_IPTC | IW_IMAGE_HAS_XMP |
	                                       IW_IMAGE_HAS_EXIF | IW_IMAGE_HAS_ICC);
	picture->date_taken = picture_date_taken(image);
	memset(&general, 0, sizeof general);
	if (iw_meta_read_general(image, arena, &general, &error) == IW_OK) picture->tags = general.tags;
}

/* Plans and renders the thumbnail of image into arena. The slot is the whole box at its pool's depth; a folder's picture is half the
   box. False when the thumbnail cannot be made. */
static bool render_thumbnail(const iw_image* image, int32_t box_width, int32_t box_height, bool half, iw_arena* arena,
                             iw_folder_picture* picture)
{
	iw_thumb_request request;
	iw_thumb_shape shape;
	iw_error error;
	size_t slot_bytes;
	uint8_t* slot;
	iw_arena_mark mark;

	request.box_width = half ? box_width / 2 : box_width;
	request.box_height = half ? box_height / 2 : box_height;
	request.high_quality = true;
	if (request.box_width < 1) request.box_width = 1;
	if (request.box_height < 1) request.box_height = 1;
	if (iw_thumb_plan(image, &request, &shape, &error) != IW_OK) return false;
	if (!iw_thumb_slot_bytes(shape.pool, box_width, box_height, &slot_bytes)) return false;
	slot = (uint8_t*)iw_arena_alloc(arena, slot_bytes, 16);
	if (slot == NULL) return false;
	mark = iw_arena_save(arena);
	if (iw_thumb_render(image, &request, &shape, iw_slice_u8_make(slot, slot_bytes), arena, &error) != IW_OK)
	{
		iw_arena_restore(arena, mark);
		return false;
	}
	picture->has_thumb = true;
	picture->box_width = box_width;
	picture->box_height = box_height;
	picture->shape = shape;
	picture->bytes = slot;
	picture->byte_count = slot_bytes;
	return true;
}

/* ---- The picture of a job (FolderItemLoader::LoadImage, RenderAndScale and LoadFolderImage) --------------------------- */

static iw_status load_thumbnail_source(iw_wstring path, int32_t width, int32_t height, iw_arena* arena,
                                       iw_progress progress, iw_image* image, iw_error* error)
{
	const iw_size target = {width > 0 ? width : 1, height > 0 ? height : 1};
	if (iw_load_jpeg_preview(path, target, progress, image, NULL) && image->orientation == 1) return IW_OK;
	iw_image_free(image);
	iw_image_init(image);
	if (iw_progress_cancelled(&progress)) return IW_CANCELLED;
	return iw_load_file(path, arena, progress, image, error);
}

/* A folder's picture: the first decodable picture among its files is drawn at half the box, and every matching file counts toward the
   folder's sub-item count, offline ones too. Its decode temporaries and thumbnail are in arena. */
static void folder_picture(const iw_folder_job* job, cancel_context* cancel, iw_arena* arena,
                           iw_folder_picture* picture)
{
	const int32_t box_width = job->box_width;
	const int32_t box_height = job->box_height;
	WIN32_FIND_DATAW find;
	HANDLE search;
	iw_wstring pattern;
	bool have_picture = false;
	bool cancelled = false;
	uint32_t count = 0;

	picture->loaded = true;
	pattern = iw_path_join(arena, job->path, IW_WSTR("*.*"));
	search = pattern.p != NULL ? FindFirstFileW(pattern.p, &find) : INVALID_HANDLE_VALUE;
	if (search == INVALID_HANDLE_VALUE) return;

	do
	{
		const iw_wstring name = iw_wstring_cstr(find.cFileName);
		if (!is_folder_walk_name(name)) continue;
		++count;
		if (have_picture || cancelled || is_offline_attributes(find.dwFileAttributes)) continue;
		{
			const iw_wstring child = iw_path_join(arena, job->path, name);
			iw_arena_mark mark = iw_arena_save(arena);
			iw_image sub;
			iw_error error;
			iw_progress progress = progress_for(cancel);

			iw_image_init(&sub);
			if (load_thumbnail_source(child, box_width / 2, box_height / 2, arena, progress, &sub, &error) == IW_OK &&
			    sub.page_count != 0)
			{
				have_picture = render_thumbnail(&sub, box_width, box_height, true, arena, picture);
				picture->folder_picture = have_picture;
			}
			else if (worker_cancelled(cancel))
			{
				cancelled = true;
			}
			iw_image_free(&sub);
			if (!have_picture && !cancelled) iw_arena_restore(arena, mark);
		}
	} while (FindNextFileW(search, &find));
	FindClose(search);
	picture->sub_item_count = count;
	picture->loaded = !cancelled;
}

/* What LoadImage, RenderAndScale and SyncThumb make of a job's item. loaded is false only when a cancel stopped the decode, so the item
   is read again. A decode that fails keeps the item on its icon, which the legacy did without a message. */
static void make_picture(const iw_folder_job* job, bool walk_folders, cancel_context* cancel, iw_arena* arena,
                         iw_folder_picture* picture)
{
	memset(picture, 0, sizeof *picture);
	if (job->folder)
	{
		if (walk_folders) folder_picture(job, cancel, arena, picture);
		else picture->loaded = true;
		return;
	}
	if (job->offline || !is_decodable_name(job->path))
	{
		picture->loaded = true;
		return;
	}
	{
		iw_image image;
		iw_error error;
		iw_status status;
		const int32_t box_width = job->box_width;
		const int32_t box_height = job->box_height;

		iw_image_init(&image);
		status = load_thumbnail_source(job->path, box_width, box_height, arena, progress_for(cancel), &image, &error);
		if (status == IW_OK && image.page_count != 0)
		{
			picture_facts(&image, arena, picture);
			picture->loaded = true;
			if (!render_thumbnail(&image, box_width, box_height, false, arena, picture))
			{
				/* A thumbnail the program cannot make is an error the legacy logged with the file's name. */
				wchar_t text[512];
				iw_wslice storage;
				iw_wbuf line;
				storage.p = text;
				storage.len = sizeof text / sizeof text[0];
				line = iw_wbuf_make(storage);
				iw_wbuf_add(&line, IW_WSTR("Failed to thumbnail "));
				iw_wbuf_add(&line, job->path);
				iw_log_error(&app.log, iw_wbuf_text(&line));
				picture->has_thumb = false;
			}
		}
		else
		{
			picture->loaded = !worker_cancelled(cancel);
		}
		iw_image_free(&image);
	}
}

/* ---- The thumbnail pass (DecodeThumbsThread::Process, the folder branch) ----------------------------------------------- */

static void post_thumbnailing(uint32_t generation, UINT message)
{
	(void)iw_post_to_ui(app.ui.main, message, iw_publish_generation(generation), 0);
}

static void run_thumbnail_pass(iw_arena* job_arena, iw_arena* arena)
{
	const uint32_t generation = iw_folder_pass_begin(&app.folder);
	const bool walk_folders = iw_flag_get(&option_walk_folders);
	DWORD last_status;

	post_thumbnailing(generation, IW_WM_THUMBNAILING);
	last_status = GetTickCount();

	for (;;)
	{
		iw_folder_job job;
		iw_folder_picture picture;
		cancel_context cancel;
		const iw_arena_mark job_mark = iw_arena_save(job_arena);
		const iw_arena_mark arena_mark = iw_arena_save(arena);
		DWORD now;

		if (iw_thread_exit_requested(&app.workers.thumbnails) || !iw_folder_pass_current(&app.folder, generation))
			break;
		if (!iw_folder_next_job(&app.folder, generation, job_arena, &job))
		{
			iw_arena_restore(job_arena, job_mark);
			break;
		}

		/* One unreadable file ends nothing: its item is marked as read, and the pass goes on with the next. */
		cancel.generation = generation;
		cancel.searching = false;
		make_picture(&job, walk_folders, &cancel, arena, &picture);
		iw_folder_job_end(&app.folder, &job, &picture);
		iw_arena_restore(arena, arena_mark);
		iw_arena_restore(job_arena, job_mark);

		now = GetTickCount();
		if (now - last_status >= STATUS_UPDATE_TICKS)
		{
			last_status = now;
			post_thumbnailing(generation, IW_WM_THUMBNAILING);
		}
	}

	iw_folder_pass_end(&app.folder);
	post_thumbnailing(generation, IW_WM_THUMBNAILING_COMPLETE);
}

/* ---- The search (DecodeThumbsThread::DecodeFolder, PublishSearchResult and Search::Spec::DoMatch) ----------------------- */

typedef struct search_run
{
	uint32_t generation;
	iw_search_spec spec;
	iw_search_query query;
	uint64_t now;
	uint32_t count;
	bool stopped;
	DWORD last_status;
	iw_arena* job;
	iw_arena* arena;
	cancel_context cancel;
} search_run;

static bool search_cancelled(const search_run* run)
{
	return run->stopped || worker_cancelled(&run->cancel);
}

static void post_searching(const search_run* run, UINT message, uint32_t count)
{
	(void)iw_post_to_ui(app.ui.main, message, iw_publish_generation(run->generation), iw_publish_count(count));
}

/* The criteria of Search::Spec::DoMatch, in its order: the file name and size and date modified need no picture, and the date taken,
   the pictures and the text read the decode. The candidate's fields are read into fields; decoded says whether image was made, which
   the caller frees. False when the item does not match. */
static bool search_criteria(search_run* run, const iw_item* candidate, bool decodable, iw_image* image,
                            iw_search_fields* fields, bool* decoded)
{
	bool name_match = false;
	bool did_before = false;
	bool did_after = false;

	memset(fields, 0, sizeof *fields);
	fields->name = candidate->name;
	fields->size = candidate->size;
	fields->last_write = candidate->last_write_time;
	*decoded = false;

	if (!iw_search_prefilter(run->job, &run->spec, fields, run->now, &name_match, &did_before)) return false;

	if ((run->spec.only_images || run->spec.taken_enabled || (run->spec.text.len != 0 && !name_match)) && decodable)
	{
		iw_error error;
		const iw_status status = iw_load_file(candidate->path, run->arena, progress_for(&run->cancel), image, &error);
		if (status == IW_OK && image->page_count != 0)
		{
			iw_meta_general general;
			*decoded = true;
			fields->is_image = true;
			fields->date_taken = picture_date_taken(image);
			memset(&general, 0, sizeof general);
			if (iw_meta_read_general(image, run->arena, &general, &error) == IW_OK)
			{
				fields->title = general.title;
				fields->tags = general.tags;
				fields->description = general.description;
			}
		}
		else if (search_cancelled(run))
		{
			run->stopped = true;
			return false;
		}
	}

	if (!iw_search_postfilter(run->job, &run->spec, &run->query, fields, name_match, &did_after)) return false;
	return did_before || did_after;
}

/* The thumbnail and facts of a match: a folder's picture, the decode already made, or a decode now. */
static void match_picture(search_run* run, const iw_item* candidate, bool folder, bool decodable, bool decoded,
                          iw_image* image, iw_folder_picture* picture)
{
	int32_t box_width;
	int32_t box_height;

	memset(picture, 0, sizeof *picture);
	iw_folder_box(&app.folder, &box_width, &box_height);
	if (folder)
	{
		iw_folder_job job = {.box_width = box_width, .box_height = box_height, .folder = true, .path = candidate->path};
		if (iw_flag_get(&option_walk_folders))
		{
			folder_picture(&job, &run->cancel, run->arena, picture);
		}
		else
		{
			picture->loaded = true;
		}
		return;
	}
	if (!decoded && decodable)
	{
		iw_error error;
		const iw_status status = iw_load_file(candidate->path, run->arena, progress_for(&run->cancel), image, &error);
		decoded = status == IW_OK && image->page_count != 0;
		if (!decoded && search_cancelled(run))
		{
			run->stopped = true;
			return;
		}
	}
	if (decoded)
	{
		picture_facts(image, run->arena, picture);
		picture->loaded = true;
		if (!render_thumbnail(image, box_width, box_height, false, run->arena, picture)) picture->has_thumb = false;
		return;
	}
	picture->loaded = true;
}

/* One child of a folder (PublishSearchResult's caller): its item is read into the job arena, the criteria are judged, and a match is
   published with its thumbnail. The arenas are restored after it; the item's PIDL and parent go to the search or are released. */
static void search_candidate(search_run* run, IShellFolder* shell, LPITEMIDLIST child)
{
	const iw_arena_mark job_mark = iw_arena_save(run->job);
	const iw_arena_mark arena_mark = iw_arena_save(run->arena);
	iw_item candidate;

	if (!iw_folder_item_read(&candidate, run->job, shell, child))
	{
		iw_pidl_free(child);
	}
	else
	{
		iw_image image;
		iw_search_fields fields;
		iw_folder_picture picture;
		bool decoded = false;
		const bool folder = (candidate.shell_attributes & SFGAO_FOLDER) != 0;
		const bool decodable = !folder && is_decodable_name(candidate.path) &&
		                       !is_offline_attributes(candidate.file_attributes);

		iw_image_init(&image);
		if (search_criteria(run, &candidate, decodable, &image, &fields, &decoded) && !run->stopped)
		{
			match_picture(run, &candidate, folder, decodable, decoded, &image, &picture);
			if (!run->stopped && picture.loaded)
			{
				uint32_t count = 0;
				if (iw_folder_publish_match(&app.folder, run->generation, &candidate, &picture, &count))
				{
					const DWORD now = GetTickCount();
					run->count = count;
					if (now - run->last_status >= STATUS_UPDATE_TICKS)
					{
						run->last_status = now;
						post_searching(run, IW_WM_SEARCHING, count);
					}
				}
				else
				{
					run->stopped = true;
				}
			}
			else
			{
				run->stopped = true;
			}
		}
		iw_image_free(&image);
		/* A match moved its PIDL and parent into the search; anything else still holds them. */
		iw_folder_item_release(&candidate);
	}
	iw_arena_restore(run->arena, arena_mark);
	iw_arena_restore(run->job, job_mark);
}

typedef struct search_folder_context
{
	search_run* run;
	IShellFolder* shell;
	iw_wstring path;
	int32_t depth;
} search_folder_context;

static void decode_folder(search_run* run, IShellFolder* shell, iw_wstring path, int32_t depth);

static bool search_items_visit(void* ctx, LPITEMIDLIST child)
{
	search_folder_context* context = (search_folder_context*)ctx;
	if (search_cancelled(context->run))
	{
		iw_pidl_free(child);
		return false;
	}
	search_candidate(context->run, context->shell, child);
	return !search_cancelled(context->run);
}

static bool search_folders_visit(void* ctx, LPITEMIDLIST child)
{
	search_folder_context* context = (search_folder_context*)ctx;
	IShellFolder* sub = NULL;

	if (search_cancelled(context->run))
	{
		iw_pidl_free(child);
		return false;
	}
	if (SUCCEEDED(IShellFolder_BindToObject(context->shell, child, NULL, &IID_IShellFolder, (void**)&sub)))
	{
		const iw_arena_mark mark = iw_arena_save(context->run->job);
		const iw_wstring name = iw_shell_name(context->run->job, context->shell, child, SHGDN_FORPARSING);
		const iw_wstring sub_path = iw_path_join(context->run->job, context->path, name);
		decode_folder(context->run, sub, sub_path, context->depth + 1);
		IShellFolder_Release(sub);
		iw_arena_restore(context->run->job, mark);
	}
	iw_pidl_free(child);
	return !search_cancelled(context->run);
}

/* DecodeFolder: the folder's files and folders, then its folders below, no deeper than SEARCH_MAX_DEPTH. */
static void decode_folder(search_run* run, IShellFolder* shell, iw_wstring path, int32_t depth)
{
	search_folder_context context;
	const bool include_hidden = iw_flag_get(&option_include_hidden);

	if (depth > SEARCH_MAX_DEPTH || search_cancelled(run)) return;
	if (iw_folder_search_set_folder(&app.folder, run->generation, path))
		(void)iw_post_to_ui(app.ui.main, IW_WM_SEARCHING_FOLDER, iw_publish_generation(run->generation), 0);

	context.run = run;
	context.shell = shell;
	context.path = path;
	context.depth = depth;
	(void)iw_shell_enumerate(shell, false, include_hidden, search_items_visit, &context);
	if (search_cancelled(run)) return;
	(void)iw_shell_enumerate(shell, true, include_hidden, search_folders_visit, &context);
}

/* Runs one search: its scope is walked, and each match is published; the completion is posted when the search is still the one
   shown. The spec's text and the query are in text_arena, which the caller frees. */
static void run_search(uint32_t generation, const iw_search_spec* spec, iw_search_type type, iw_arena* job_arena,
                       iw_arena* arena)
{
	search_run run;
	iw_search_words words;
	iw_arena query_arena;
	IShellFolder* shell = NULL;
	iw_wstring path = iw_wstring_make(NULL, 0);
	iw_status status;

	memset(&run, 0, sizeof run);
	run.generation = generation;
	run.spec = *spec;
	run.now = iw_search_now();
	run.job = job_arena;
	run.arena = arena;
	run.cancel.generation = generation;
	run.cancel.searching = true;
	run.last_status = GetTickCount();

	iw_arena_init_growable(&query_arena, WORKER_ARENA_CHUNK);
	words = iw_search_words_load();
	status = iw_search_query_parse(&query_arena, &words, spec->text, &run.query);
	post_searching(&run, IW_WM_SEARCHING, 0);

	if (status == IW_OK)
	{
		if (type == IW_SEARCH_MY_PICTURES)
		{
			LPITEMIDLIST pidl = NULL;
			if (iw_shell_pidl_special(app.ui.main, CSIDL_MYPICTURES, &pidl) == IW_OK)
			{
				if (iw_shell_folder_open(pidl, true, &shell) == IW_OK) path = iw_shell_pidl_name(job_arena, pidl);
				iw_pidl_free(pidl);
			}
		}
		else
		{
			shell = iw_folder_search_root(&app.folder, job_arena, &path);
		}
		if (shell != NULL)
		{
			decode_folder(&run, shell, path, 0);
			IShellFolder_Release(shell);
		}
	}
	iw_arena_free(&query_arena);

	if (iw_folder_search_finish(&app.folder, generation, &run.count))
		post_searching(&run, IW_WM_SEARCHING_COMPLETE, run.count);
}

/* ---- The thread bodies ------------------------------------------------------------------------------------------------ */

static void watch_run(void* ctx)
{
	static wchar_t watch_path[WATCH_PATH_CHARS];
	HANDLE change = NULL;
	uint32_t failures = 0;
	LONG test_failures = 0;

	(void)ctx;
	iw_log_info(&app.log, IW_WSTR("Wait For Directory To Change thread started"));

	for (;;)
	{
		HANDLE handles[3];
		DWORD count = 2;
		DWORD wait;

		if (iw_thread_exit_requested(&app.workers.folder_watch)) break;
		handles[0] = app.workers.folder_watch.exit_event;
		handles[1] = watch_arm_event;
		if (change != NULL)
		{
			handles[2] = change;
			count = 3;
		}

		const bool inject = test_failures > 0;
		if (inject) --test_failures;
		wait = inject ? WAIT_FAILED : WaitForMultipleObjects(count, handles, FALSE, INFINITE);
		if (wait != WAIT_FAILED) failures = 0;

		if (wait == WAIT_OBJECT_0)
		{
			break;
		}
		else if (wait == WAIT_OBJECT_0 + 1)
		{
			// Start a batch after the real arm wakeup so it cannot reset the counter between injected failures.
			test_failures = InterlockedExchange(&watch_fail_requested, 0);
			if (change != NULL)
			{
				FindCloseChangeNotification(change);
				change = NULL;
			}
			if (iw_folder_watch_path(&app.folder, watch_path, WATCH_PATH_CHARS))
			{
				change = FindFirstChangeNotificationW(watch_path, FALSE,
				                                      FILE_NOTIFY_CHANGE_ATTRIBUTES | FILE_NOTIFY_CHANGE_LAST_WRITE |
				                                          FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME);
			}
		}
		else if (wait == WAIT_OBJECT_0 + 2)
		{
			iw_folder_refresh_in_second(&app.folder);
			if (!FindNextChangeNotification(change))
			{
				/* A failed re-arm would leave the handle signalled and starve the decoder: it is closed and the watch carries on. */
				iw_log_last_error(&app.log, IW_WSTR("FindNextChangeNotification"));
				FindCloseChangeNotification(change);
				change = NULL;
			}
		}
		else if (wait == WAIT_FAILED)
		{
			/* The change handle is reopened on every folder change, so a bad one is disarmed and the watch carries on. A run of failures
			   is not recoverable, and gives up. */
			iw_log_last_error(&app.log, IW_WSTR("WaitForMultipleObjects (folder watch)"));
			if (change != NULL)
			{
				FindCloseChangeNotification(change);
				change = NULL;
			}
			const bool give_up = ++failures > WATCH_MAX_WAIT_FAILURES;
			if (inject) InterlockedIncrement(&watch_fail_observed);
			if (give_up)
			{
				iw_log_error(&app.log, IW_WSTR("Folder watch gave up after repeated wait failures"));
				break;
			}
		}
	}

	if (change != NULL) FindCloseChangeNotification(change);
}

static void thumbs_run(void* ctx)
{
	iw_arena job_arena;
	iw_arena arena;
	DWORD failures = 0;
	HANDLE wait_handles[2];

	(void)ctx;
	iw_arena_init_growable(&job_arena, WORKER_ARENA_CHUNK);
	iw_arena_init_growable(&arena, WORKER_ARENA_CHUNK);
	iw_log_info(&app.log, IW_WSTR("Decode Thumbs thread started"));
	wait_handles[0] = thumb_wake_event;
	wait_handles[1] = app.workers.thumbnails.exit_event;

	for (;;)
	{
		iw_arena text_arena;
		iw_search_spec spec;
		iw_search_type type = IW_SEARCH_CURRENT;
		uint32_t generation;
		DWORD wait;

		if (iw_thread_exit_requested(&app.workers.thumbnails)) break;

		iw_arena_init_growable(&text_arena, WORKER_ARENA_CHUNK);
		generation = iw_folder_search_take(&app.folder, &text_arena, &spec, &type);
		if (generation != 0)
		{
			run_search(generation, &spec, type, &job_arena, &arena);
		}
		else
		{
			run_thumbnail_pass(&job_arena, &arena);
		}
		iw_arena_free(&text_arena);
		if (iw_thread_exit_requested(&app.workers.thumbnails)) break;

		/* The pass or search ends here; the next one starts when the wake event is set (ResetThumbThread). */
		wait = WaitForMultipleObjects(2, wait_handles, FALSE, INFINITE);
		if (wait == WAIT_FAILED)
		{
			iw_log_last_error(&app.log, IW_WSTR("WaitForMultipleObjects(folder load)"));
			if (++failures > THUMBS_MAX_WAIT_FAILURES) break;
			Sleep(100);
			continue;
		}
		failures = 0;
		if (wait != WAIT_OBJECT_0) break;
	}

	iw_arena_free(&job_arena);
	iw_arena_free(&arena);
}

/* ---- Start-up and the calls the folder makes --------------------------------------------------------------------------- */

bool iw_folder_workers_start(void)
{
	if (!app.workers.ready && !iw_workers_init(&app.workers, &app.log)) return false;
	iw_folder_init(&app.folder);
	if (watch_arm_event == NULL) watch_arm_event = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (thumb_wake_event == NULL) thumb_wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (watch_arm_event == NULL || thumb_wake_event == NULL || !iw_loader_prepare()) return false;

	/* A thread that runs is not started again: a call after a partial start starts only what is missing. */
	if (app.workers.folder_watch.thread == NULL &&
	    iw_thread_start(&app.workers.folder_watch, &app.log, watch_run, NULL, THREAD_PRIORITY_LOWEST) != IW_OK)
		return false;
	if (app.workers.thumbnails.thread == NULL &&
	    iw_thread_start(&app.workers.thumbnails, &app.log, thumbs_run, NULL, THREAD_PRIORITY_LOWEST) != IW_OK)
		return false;
	if (app.workers.viewer.thread == NULL && iw_thread_start(&app.workers.viewer, &app.log, iw_image_loader_run, NULL,
	                                                         THREAD_PRIORITY_BELOW_NORMAL) != IW_OK)
		return false;
	return true;
}

void iw_folder_workers_set_options(bool walk_folders, bool include_hidden)
{
	iw_flag_set(&option_walk_folders, walk_folders);
	iw_flag_set(&option_include_hidden, include_hidden);
}

void iw_folder_watch_arm(iw_folder_state* state)
{
	(void)state;
	if (watch_arm_event != NULL) SetEvent(watch_arm_event);
}

void iw_folder_thumbnails_wake(iw_folder_state* state)
{
	(void)state;
	if (thumb_wake_event != NULL) SetEvent(thumb_wake_event);
}

void iw_folder_test_fail_watch_waits(uint32_t count)
{
	IW_CHECK(count <= INT32_MAX && watch_arm_event != NULL);
	InterlockedExchange(&watch_fail_observed, 0);
	InterlockedExchange(&watch_fail_requested, (LONG)count);
	SetEvent(watch_arm_event);
}

uint32_t iw_folder_test_watch_failures_observed(void)
{
	return (uint32_t)InterlockedCompareExchange(&watch_fail_observed, 0, 0);
}
