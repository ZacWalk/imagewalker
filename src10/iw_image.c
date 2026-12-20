/* The picture pane (ImageView.cpp): one picture, or the collage of a selection, with its scale model, its footer
   controls and the pan navigator. Its OnDraw is image_draw, installed as the shared view's draw hook. */

#include "iw_app.h"

#include "resource.h"

#include <inttypes.h>
#include <libfiles/decode.h>
#include <stdio.h>

enum
{
	IW_NAVIGATE_EDGE = 160,     /* kNavigateSize: the longest edge of the navigator's thumbnail */
	IW_CELL_GAP = 4,            /* kCellGap */
	IW_CELL_SIZE_MIN = 192,     /* kCellSizeMin */
	IW_LABEL_PADDING = 6,       /* kLabelPadding */
	IW_LABEL_WASH = 0x40000000, /* the translucent black behind a label */
	IW_TRACK_WIDTH_MAX = 176,   /* zoom slider at 96 DPI, when space allows */
	IW_TRACK_WIDTH_MIN = 48,    /* the zoom slider is drawn only this wide or more */
	IW_EDIT_WIDTH = 48,         /* the scale box */
	IW_FOOTER_GAP = 4,
	IW_STATUS_WIDTH_MAX = 220,  /* the status bar's share of the footer, at most */
	IW_CAPTION_HEIGHT_MIN = 22, /* the caption strip, at least */
	IW_PAN_STEP = 48,           /* a cursor key's pan */
	IW_SCALE_TEXT_LIMIT = 8,    /* the scale box's length */
	IW_GLYPH_FIT = 1,           /* the toolbar's glyphs in IDB_PREVIEW_MODE, as 2.0 numbered them */
	IW_GLYPH_ACTUAL = 4,
	IW_GLYPH_NAVIGATE = 3,
	IW_GLYPH_ZOOM = 6,
	IW_GLYPH_WIDTH = 8,    /* one glyph's width */
	IW_TOOL_WIDE_CAP = 32, /* the longest tooltip text, in UTF-16 units */
};

static const char kSettingsSection[] = "Default";
static const char kScaleKey[] = "Preview Window Scale";
static const wchar_t kImageClass[] = L"IWImageView";
static const wchar_t kNavigateClass[] = L"IWImageNavigate";

static const struct
{
	const char* name;
	iw_scale_type type;
} kScaleNames[] = {
	{"Fit", IW_SCALE_FIT},
	{"Up", IW_SCALE_UP},
	{"Down", IW_SCALE_DOWN},
};

static const struct
{
	int32_t id;
	int32_t percent;
} kZooms[] = {
	{ID_MODE_25, 25}, {ID_MODE_50, 50}, {ID_MODE_75, 75}, {ID_MODE_100, 100}, {ID_MODE_150, 150}, {ID_MODE_200, 200},
};

/* The tooltip keeps the pointer it is given until it shows the text, so its UTF-16 copy lives here. */
static wchar_t image_tool_wide[IW_TOOL_WIDE_CAP];

/* ---- Small helpers ------------------------------------------------------------------------------------------ */

static int32_t pane_max(int32_t a, int32_t b)
{
	return a > b ? a : b;
}

static int32_t pane_min(int32_t a, int32_t b)
{
	return a < b ? a : b;
}

static int32_t rect_width(const RECT* r)
{
	return r->right - r->left;
}

static int32_t rect_height(const RECT* r)
{
	return r->bottom - r->top;
}

static POINT rect_center(const RECT* r)
{
	const POINT center = {r->left + rect_width(r) / 2, r->top + rect_height(r) / 2};
	return center;
}

static RECT rect_at(POINT origin, SIZE size)
{
	const RECT r = {origin.x, origin.y, origin.x + size.cx, origin.y + size.cy};
	return r;
}

static bool same_size(SIZE a, SIZE b)
{
	return a.cx == b.cx && a.cy == b.cy;
}

/* The box's centred fit of size, as the picture is drawn into a collage cell (CenterIn). */
static RECT center_in(SIZE size, RECT box)
{
	const SIZE fitted = iw_fit_to_box(size, (SIZE){rect_width(&box), rect_height(&box)});
	const POINT origin = {box.left + (rect_width(&box) - fitted.cx) / 2, box.top + (rect_height(&box) - fitted.cy) / 2};
	return rect_at(origin, fitted);
}

static HFONT default_gui_font(void)
{
	return iw_app.frame.font != NULL ? iw_app.frame.font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
}

static HFONT select_font(HDC dc, HFONT font)
{
	return (HFONT)SelectObject(dc, font);
}

static bool is_trim_space(uint8_t c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* CText::Trim: the blanks at either end go. */
static iw_string trim_text(iw_string s)
{
	size_t start = 0;
	size_t end = s.len;
	while (start < end && is_trim_space(s.p[start])) ++start;
	while (end > start && is_trim_space(s.p[end - 1])) --end;
	return iw_string_sub(s, start, end - start);
}

static bool is_c_space(uint8_t c)
{
	return c == ' ' || (c >= '\t' && c <= '\r');
}

/* _ttoi: blanks, an optional sign and decimal digits; what does not parse is 0. Out of range it saturates. */
static int32_t parse_int(iw_string text)
{
	size_t i = 0;
	while (i < text.len && is_c_space(text.p[i])) ++i;

	bool negative = false;
	if (i < text.len && (text.p[i] == '+' || text.p[i] == '-'))
	{
		negative = text.p[i] == '-';
		++i;
	}

	int64_t value = 0;
	while (i < text.len && text.p[i] >= '0' && text.p[i] <= '9')
	{
		if (value <= INT32_MAX) value = value * 10 + (text.p[i] - '0');
		++i;
	}

	if (negative) value = -value;
	if (value > INT32_MAX) value = INT32_MAX;
	if (value < INT32_MIN) value = INT32_MIN;
	return (int32_t)value;
}

static int32_t clamp_scale(int32_t percent)
{
	return pane_max(IW_IMAGE_SCALE_MIN, pane_min(IW_IMAGE_SCALE_MAX, percent));
}

static bool is_fit(const iw_image_state* s)
{
	return s->scale_type == IW_SCALE_FIT;
}

static bool is_actual_size(const iw_image_state* s)
{
	return s->scale_type == IW_SCALE_NORMAL && s->scale_set == 100;
}

static bool can_pan(const iw_image_state* s)
{
	if (s->collage || !iw_dib_is_open(&s->preview)) return false;

	const RECT r = iw_view_rect(&s->view);
	return s->view.scroll_size.cx > rect_width(&r) || s->view.scroll_size.cy > rect_height(&r);
}

static bool scale_edit_has_focus(const iw_image_state* s)
{
	return GetFocus() == s->edit_scale;
}

static void invalidate(const iw_image_state* s, bool erase)
{
	InvalidateRect(s->view.hwnd, NULL, erase);
}

/* ---- Window text and controls ------------------------------------------------------------------------------- */

/* The window's text as UTF-8 in the arena. */
static iw_string window_text(iw_arena* a, HWND window)
{
	const int32_t length = GetWindowTextLengthW(window);
	wchar_t* text = iw_arena_array(a, (size_t)length + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (text == NULL) return iw_string_make(NULL, 0);

	const int32_t copied = GetWindowTextW(window, text, length + 1);
	return iw_text_utf8_arena(a, text, (size_t)copied);
}

static void set_window_text(HWND window, iw_string text)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice wide = iw_text_wide_arena(&iw_app.scratch, text);
	if (wide.p != NULL) SetWindowTextW(window, wide.p);
	iw_arena_restore(&iw_app.scratch, mark);
}

/* EnableWindow repaints whether or not the state changed, and this runs on every scale change. */
static void enable_control(HWND window, bool enable)
{
	if (IsWindow(window) && (IsWindowEnabled(window) != FALSE) != enable) EnableWindow(window, enable);
}

static int32_t track_position(HWND track)
{
	return (int32_t)SendMessageW(track, TBM_GETPOS, 0, 0);
}

static void set_button_checked(HWND toolbar, int32_t id, bool check)
{
	const bool checked = ((int32_t)SendMessageW(toolbar, TB_GETSTATE, (WPARAM)id, 0) & TBSTATE_CHECKED) != 0;
	if (checked != check) SendMessageW(toolbar, TB_CHECKBUTTON, (WPARAM)id, MAKELPARAM(check, 0));
}

static void set_button_enabled(HWND toolbar, int32_t id, bool enable)
{
	const bool enabled = ((int32_t)SendMessageW(toolbar, TB_GETSTATE, (WPARAM)id, 0) & TBSTATE_ENABLED) != 0;
	if (enabled != enable) SendMessageW(toolbar, TB_ENABLEBUTTON, (WPARAM)id, MAKELPARAM(enable, 0));
}

/* The strip's button, in screen coordinates. */
static RECT button_rect(const iw_image_state* s, int32_t id)
{
	RECT r = {0, 0, 0, 0};
	if (IsWindow(s->tool_bar))
	{
		SendMessageW(s->tool_bar, TB_GETRECT, (WPARAM)id, (LPARAM)&r);
		MapWindowPoints(s->tool_bar, NULL, (POINT*)&r, 2);
	}
	return r;
}

/* ---- The scale model ---------------------------------------------------------------------------------------- */

/* The scale as the box and the settings file write it: a mode name, or a percentage. In the arena. */
static iw_string scale_text(iw_arena* a, const iw_image_state* s)
{
	for (size_t i = 0; i < ARRAYSIZE(kScaleNames); ++i)
		if (kScaleNames[i].type == s->scale_type) return iw_string_cstr(kScaleNames[i].name);

	iw_slice_u8 digits = iw_arena_bytes(a, 16);
	if (digits.p == NULL) return iw_string_make(NULL, 0);

	const int written = snprintf((char*)digits.p, digits.len, "%" PRId32 "%%", s->scale_set);
	return iw_string_make(digits.p, written > 0 ? (size_t)written : 0);
}

static void save_scale(const iw_image_state* s)
{
	if (s->fullscreen) return;

	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_settings_put(kSettingsSection, kScaleKey, scale_text(&iw_app.scratch, s));
	iw_arena_restore(&iw_app.scratch, mark);
}

/* Accepts what 2.2's scale box accepted: a mode name, a ratio, or a percentage. An empty text means Fit. */
static void parse_scale_text(iw_image_state* s, iw_string text)
{
	const iw_string str = trim_text(text);
	const iw_string value = str.len == 0 ? iw_string_cstr(kScaleNames[0].name) : str;

	for (size_t i = 0; i < ARRAYSIZE(kScaleNames); ++i)
	{
		if (!iw_text_equal_ci(value, iw_string_cstr(kScaleNames[i].name))) continue;

		s->scale_type = kScaleNames[i].type;
		s->scale_set = 100;
		return;
	}

	size_t colon = 0;
	while (colon < value.len && value.p[colon] != ':') ++colon;

	int32_t percent;
	if (colon < value.len)
	{
		const int32_t numerator = parse_int(iw_string_sub(value, 0, colon));
		const int32_t denominator = pane_max(parse_int(iw_string_sub(value, colon + 1, value.len - colon - 1)), 1);
		percent = MulDiv(numerator, 100, denominator);
	}
	else percent = parse_int(value);

	s->scale_type = IW_SCALE_NORMAL;
	s->scale_set = clamp_scale(percent);
}

/* 2.2's rule: "fit" always resizes, "up" only enlarges a picture smaller than the pane and "down" only shrinks one
   bigger than it. Neither touches an image that is already on the right side of the client. */
static SIZE calc_scaled_size(const iw_image_state* s, SIZE image)
{
	if (image.cx <= 0 || image.cy <= 0) return (SIZE){0, 0};

	if (s->scale_type == IW_SCALE_NORMAL)
		return (SIZE){pane_max(MulDiv(image.cx, s->scale_set, 100), 1),
		              pane_max(MulDiv(image.cy, s->scale_set, 100), 1)};

	RECT client;
	GetClientRect(s->view.hwnd, &client);
	const int32_t width = rect_width(&client);
	const int32_t height = rect_height(&client);
	if (width <= 0 || height <= 0) return image;

	if (s->scale_type == IW_SCALE_DOWN && width >= image.cx && height >= image.cy) return image;
	if (s->scale_type == IW_SCALE_UP && !(width > image.cx && height > image.cy)) return image;

	return iw_fit_to_box(image, (SIZE){width, height});
}

/* ---- Jobs --------------------------------------------------------------------------------------------------- */

/* The status a job takes: the order counter as it stands now (CStatus's constructor). */
static iw_status job_status(volatile LONG* order)
{
	iw_status status;
	status.order = order;
	status.expected = InterlockedCompareExchange(order, 0, 0);
	return status;
}

/* A job named by path (UTF-8), its UTF-16 copy in the job's arena; NULL when there is no slot or no room. */
static iw_job* job_begin(iw_job_kind kind, volatile LONG* order, iw_string path)
{
	const iw_status status = job_status(order);
	iw_job* job = iw_job_acquire(kind, &iw_app.image.alive, &status);
	if (job == NULL) return NULL;

	job->path = iw_text_wide_arena(&job->arena, path);
	if (job->path.p == NULL)
	{
		iw_job_release(job);
		return NULL;
	}
	return job;
}

/* Queues the job on the loader; a refused job is returned to the pool. */
static bool job_post(iw_image_state* s, iw_job* job)
{
	if (iw_worker_post(&s->loader, job)) return true;

	iw_job_release(job);
	return false;
}

static uint32_t selected_jpeg_scale(const iw_image_state* s)
{
	if (s->placeholder || s->preview.jpeg_scale == 0 || s->size_scaled.cx <= 0 || s->size_scaled.cy <= 0) return 0;
	return lf_scale_denominator_for((uint32_t)s->size_image.cx, (uint32_t)s->size_image.cy, (uint32_t)s->size_scaled.cx,
	                                (uint32_t)s->size_scaled.cy);
}

static bool live_scaling(const iw_image_state* s)
{
	return s->tracking || iw_app.frame.split_dragging || iw_app.frame.live_sizing;
}

static void queue_selected_load(iw_image_state* s)
{
	if (!s->alive || s->collage || s->load_pending) return;
	const uint32_t jpeg_scale = s->load_initial ? 0 : selected_jpeg_scale(s);
	if (!s->load_initial && (live_scaling(s) || jpeg_scale == 0 || jpeg_scale == s->preview.jpeg_scale ||
	                         jpeg_scale == s->failed_jpeg_scale))
		return;

	iw_job* job = job_begin(IW_JOB_LOAD, &s->load_order, s->file_name);
	if (job == NULL) return;
	job->jpeg_scale = jpeg_scale;
	if (jpeg_scale != 0 || (s->size_scaled.cx > 0 && s->size_scaled.cy > 0)) job->size = s->size_scaled;
	else if (s->scale_type == IW_SCALE_FIT || s->scale_type == IW_SCALE_DOWN)
	{
		RECT client;
		GetClientRect(s->view.hwnd, &client);
		job->size = (SIZE){rect_width(&client), rect_height(&client)};
	}
	s->load_pending = job_post(s, job);
}

static const iw_dib* image_source(const iw_image_state* s)
{
	const SIZE mip = iw_dib_size(&s->mip);
	return mip.cx > 0 && mip.cx >= s->size_scaled.cx && mip.cy >= s->size_scaled.cy ? &s->mip : &s->preview;
}

static void schedule_scale(iw_image_state* s)
{
	InterlockedIncrement(&s->scale_order);
	iw_dib_close(&s->scaled);
	s->scale_refused = false;

	const iw_dib* source = image_source(s);
	if (s->placeholder || live_scaling(s) || !iw_dib_is_open(source) || s->size_scaled.cx <= 0 ||
	    s->size_scaled.cy <= 0 || same_size(s->size_scaled, iw_dib_size(source)))
		return;

	const iw_status status = job_status(&s->scale_order);
	iw_job* job = iw_job_acquire(IW_JOB_SCALE, &s->alive, &status);
	if (job == NULL)
	{
		s->scale_refused = true;
		return;
	}
	iw_dib_copy(&job->source, source);
	if (!iw_dib_is_open(&job->source))
	{
		iw_job_release(job);
		return;
	}
	job->size = s->size_scaled;
	s->scale_refused = !job_post(s, job);
}

/* ---- Strip and caption -------------------------------------------------------------------------------------- */

static void update_bars(iw_image_state* s)
{
	const bool image = !s->collage && iw_dib_is_open(&s->preview);

	if (IsWindow(s->tool_bar))
	{
		set_button_enabled(s->tool_bar, ID_MODE_FITTOWINDOW, image);
		set_button_enabled(s->tool_bar, ID_MODE_ACTUALSIZE, image);
		set_button_enabled(s->tool_bar, ID_MODE_ZOOM, image);
		set_button_enabled(s->tool_bar, ID_NAVIGATE, can_pan(s));

		set_button_checked(s->tool_bar, ID_MODE_FITTOWINDOW, image && is_fit(s));
		set_button_checked(s->tool_bar, ID_MODE_ACTUALSIZE, image && is_actual_size(s));
	}

	enable_control(s->track_zoom, image);
	enable_control(s->edit_scale, image);

	/* Not while the thumb is being dragged: the position on screen is already the user's. */
	if (IsWindow(s->track_zoom) && !s->tracking && track_position(s->track_zoom) != s->scale)
		SendMessageW(s->track_zoom, TBM_SETPOS, TRUE, (LPARAM)s->scale);

	if (IsWindow(s->edit_scale) && (!scale_edit_has_focus(s) || SendMessageW(s->edit_scale, EM_GETMODIFY, 0, 0) == 0))
	{
		const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
		const iw_string text = scale_text(&iw_app.scratch, s);
		if (!iw_string_eq(window_text(&iw_app.scratch, s->edit_scale), text))
		{
			set_window_text(s->edit_scale, text);
			SendMessageW(s->edit_scale, EM_SETMODIFY, FALSE, 0);
		}
		iw_arena_restore(&iw_app.scratch, mark);
	}
}

static void update_scale(iw_image_state* s)
{
	s->size_scaled = calc_scaled_size(s, s->size_image);
	schedule_scale(s);
	queue_selected_load(s);
	if (s->size_scaled.cx <= 0 || s->size_scaled.cy <= 0)
	{
		s->scale = s->scale_set;
		iw_view_set_scroll_size(&s->view, 1, 1, IW_JUST_CENTER);
		update_bars(s);
		invalidate(s, false);
		return;
	}

	/* The percentage is what the box and the slider report; the size above is what the pane is laid out to. */
	s->scale = pane_max(MulDiv(s->size_scaled.cx, 100, s->size_image.cx), IW_IMAGE_SCALE_MIN);
	iw_view_set_scroll_size(&s->view, s->size_scaled.cx, s->size_scaled.cy, IW_JUST_CENTER);

	update_bars(s);
	invalidate(s, false);
}

static void set_scale(iw_image_state* s, int32_t percent)
{
	s->scale_type = IW_SCALE_NORMAL;
	s->scale_set = clamp_scale(percent);
	update_scale(s);
	if (!s->tracking) save_scale(s);
}

static void set_scale_type(iw_image_state* s, iw_scale_type type)
{
	s->scale_type = type;

	/* "Up" and "down" fall back to 1:1 for the images they leave alone. */
	if (type != IW_SCALE_NORMAL) s->scale_set = 100;
	update_scale(s);
	save_scale(s);
}

/* The file's name part of a UTF-8 path, as PathFindFileName finds it, in the arena. */
static iw_string file_name_part(iw_arena* a, iw_string path)
{
	const iw_wslice wide = iw_text_wide_arena(a, path);
	if (wide.p == NULL) return iw_string_make(NULL, 0);

	const wchar_t* name = PathFindFileNameW(wide.p);
	return iw_text_utf8_arena(a, name, wide.len - (size_t)(name - wide.p));
}

/* A builder over a block of IW_TEXT_CAP bytes in the scratch arena; the caller restores the arena. */
static iw_string_buf text_builder(void)
{
	return iw_string_buf_make(iw_arena_bytes(&iw_app.scratch, IW_TEXT_CAP));
}

static void file_size_add(iw_string_buf* b, int64_t bytes)
{
	iw_text_buf size;
	iw_text_file_size(&size, bytes);
	iw_string_buf_add(b, iw_text_view(&size));
}

/* What the pane says about a selection it cannot show one picture of. */
static void caption_for(iw_text_buf* out, const iw_preview_selection* selection)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_string_buf b = text_builder();
	iw_string_buf_add_u64(&b, (uint64_t)selection->selected);
	iw_string_buf_add(&b, IW_STR(" items selected"));

	if (selection->bytes > 0)
	{
		iw_string_buf_add(&b, IW_STR("      "));
		file_size_add(&b, selection->bytes);
	}

	/* Folders, unreadable files and the cell cap all leave some of the selection undrawn. */
	if ((int64_t)selection->count < selection->selected)
	{
		iw_string_buf_add(&b, IW_STR("      showing "));
		iw_string_buf_add_u64(&b, (uint64_t)selection->count);
	}

	iw_text_set(out, iw_string_buf_text(&b));
	iw_arena_restore(&iw_app.scratch, mark);
}

/* What the pane says when there is no picture: the name, the size, and once a decode has failed, that there will not be
   one. */
static void set_label(iw_image_state* s, bool failed)
{
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_text_clear(&s->caption);

	if (s->file_name.len != 0)
	{
		iw_string_buf b = text_builder();
		iw_string_buf_add(&b, file_name_part(&iw_app.scratch, s->file_name));
		if (s->bytes > 0)
		{
			iw_string_buf_add(&b, IW_STR("      "));
			file_size_add(&b, s->bytes);
		}
		if (failed) iw_string_buf_add(&b, IW_STR("      no preview"));
		iw_text_set(&s->caption, iw_string_buf_text(&b));
	}

	iw_arena_restore(&iw_app.scratch, mark);
}

static RECT caption_rect(const iw_image_state* s)
{
	RECT r = iw_view_rect(&s->view);

	/* Nothing to say, or too little pane to give a whole strip away. */
	if (s->caption.len == 0 || rect_height(&r) < s->caption_height * 3)
	{
		r.bottom = r.top;
		return r;
	}

	r.bottom = r.top + s->caption_height;
	return r;
}

/* ---- Collage ------------------------------------------------------------------------------------------------ */

static void cell_clear(iw_cell* cell)
{
	iw_dib_close(&cell->dib);
	cell->name = (iw_string){0};
	cell->size_source = (SIZE){0, 0};
	cell->rect = (RECT){0, 0, 0, 0};
	cell->state = IW_CELL_NONE;
	cell->focus = false;
}

/* The ceiling falls as the cell count rises: a crowded cell is small anyway. */
static int32_t cell_size_max(size_t count)
{
	return count <= 4 ? 1024 : (count <= 9 ? 640 : 384);
}

static bool post_cell(iw_image_state* s, size_t index)
{
	iw_cell* cell = &s->cells[index];
	iw_job* job = job_begin(IW_JOB_CELL, &s->load_order, cell->name);
	if (job == NULL) return false;

	job->index = (int32_t)index;
	job->size = (SIZE){s->cell_size, s->cell_size};
	job->edge = s->cell_size;
	return job_post(s, job);
}

static void queue_cells(iw_image_state* s)
{
	int32_t longest = 0;
	for (size_t i = 0; i < s->cell_count; ++i)
		longest = pane_max(longest, pane_max(rect_width(&s->cells[i].rect), rect_height(&s->cells[i].rect)));
	if (longest <= 0) return;

	const int32_t ceiling = cell_size_max(s->cell_count);
	const int32_t wanted = pane_min(pane_max(longest, IW_CELL_SIZE_MIN), ceiling);
	s->cell_size = pane_min(s->cell_size, ceiling);

	/* A materially larger cell deserves a sharper decode, and what is on screen stays until the replacement lands.
	   Shrinking never re-decodes, so dragging the splitter cannot oscillate. */
	if (wanted > s->cell_size * 3 / 2)
	{
		InterlockedIncrement(&s->load_order);
		s->cell_size = wanted;

		for (size_t i = 0; i < s->cell_count; ++i)
		{
			iw_cell* cell = &s->cells[i];
			if (cell->state == IW_CELL_QUEUED || (cell->state == IW_CELL_RESIDENT && iw_dib_is_open(&cell->dib) &&
			                                      !same_size(iw_dib_size(&cell->dib), cell->size_source)))
				cell->state = IW_CELL_NONE;
		}
	}

	for (size_t i = 0; i < s->cell_count; ++i)
	{
		if (s->cells[i].state != IW_CELL_NONE) continue;
		if (!post_cell(s, i)) return;
		s->cells[i].state = IW_CELL_QUEUED;
	}
}

/* Packs the cells by aspect and queues the decodes the new layout needs. */
static void arrange_collage(iw_image_state* s)
{
	const size_t count = s->cell_count;
	if (count == 0) return;

	RECT box = iw_view_rect(&s->view);
	box.top = caption_rect(s).bottom;

	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	SIZE* sizes = iw_arena_array(&iw_app.scratch, count, sizeof(SIZE), _Alignof(SIZE));
	RECT* packed = iw_arena_array(&iw_app.scratch, count, sizeof(RECT), _Alignof(RECT));
	size_t placed = 0;
	if (sizes != NULL && packed != NULL)
	{
		/* A cell of unknown shape packs as a 4:3 frame until its own decode says otherwise. */
		for (size_t i = 0; i < count; ++i)
		{
			const SIZE source = s->cells[i].size_source;
			sizes[i] = source.cx > 0 && source.cy > 0 ? source : (SIZE){4, 3};
		}
		placed = iw_layout_collage(box, (iw_view_size){sizes, count}, (iw_slice_rect){packed, count});
	}

	for (size_t i = 0; i < count; ++i) s->cells[i].rect = i < placed ? packed[i] : (RECT){0, 0, 0, 0};
	iw_arena_restore(&iw_app.scratch, mark);

	queue_cells(s);
}

/* Refused work is retried after the drain returns slots to the pool. */
void iw_image_retry_refused(void)
{
	iw_image_state* s = &iw_app.image;
	if (!s->collage)
	{
		queue_selected_load(s);
		if (s->alive && s->scale_refused) schedule_scale(s);
		return;
	}
	for (size_t i = 0; i < s->cell_count; ++i)
	{
		if (s->cells[i].state != IW_CELL_NONE) continue;
		queue_cells(s);
		return;
	}
}

/* Everything one mode has to put back before the other takes over. Every earlier request is stale from here on. */
static void reset_pictures(iw_image_state* s)
{
	InterlockedIncrement(&s->load_order);
	InterlockedIncrement(&s->scale_order);
	iw_dib_close(&s->scaled);
	iw_dib_close(&s->mip);

	for (size_t i = 0; i < s->cell_count; ++i) cell_clear(&s->cells[i]);
	s->cell_count = 0;
	s->cell_size = 0;

	iw_dib_close(&s->preview);
	s->file_name = (iw_string){0};
	iw_arena_free(&s->paths);
	iw_text_clear(&s->caption);
	s->bytes = 0;
	s->pixel_bits = 0;
	s->collage = false;
	s->load_initial = false;
	s->load_pending = false;
	s->failed_jpeg_scale = 0;
	s->scale_refused = false;
	s->placeholder = false;

	s->view.scroll = (POINT){0, 0};
	s->size_image = (SIZE){0, 0};
	s->size_scaled = (SIZE){0, 0};
}

static void show_one(iw_image_state* s, const iw_preview_item* item)
{
	reset_pictures(s);
	if (item == NULL)
	{
		update_scale(s);
		return;
	}

	s->file_name = iw_arena_string(&s->paths, item->name);
	if (s->file_name.p == NULL) iw_log_write(IW_LOG_ERROR, IW_STR("Could not keep the path to the selected picture"));
	s->bytes = item->bytes;

	/* The thumbnail stands in until the decode lands, blown up to the size the picture will occupy. */
	if (item->thumb != NULL && iw_dib_is_open(item->thumb))
	{
		iw_dib_copy(&s->preview, item->thumb);
		s->size_image = iw_dib_original_size(item->thumb);
		s->placeholder = true;
	}

	/* A folder is never going to decode, so say so now rather than after a load that was never worth starting. */
	s->load_initial = item->image && s->file_name.len != 0;
	set_label(s, !s->load_initial);
	update_scale(s);
}

static void show_collage(iw_image_state* s, const iw_preview_selection* selection)
{
	const size_t wanted = selection->count < IW_MAX_CELLS ? selection->count : IW_MAX_CELLS;

	/* A shift-click that only extends the selection must not throw away the decodes already in flight. */
	bool same = s->collage && s->cell_count == wanted;
	for (size_t i = 0; same && i < wanted; ++i) same = iw_string_eq(s->cells[i].name, selection->items[i].name);

	if (same)
	{
		for (size_t i = 0; i < wanted; ++i) s->cells[i].focus = selection->items[i].focus;
		caption_for(&s->caption, selection);
		invalidate(s, true);
		return;
	}

	reset_pictures(s);
	s->collage = true;
	caption_for(&s->caption, selection);
	s->cell_count = wanted;

	for (size_t i = 0; i < wanted; ++i)
	{
		const iw_preview_item* item = &selection->items[i];
		iw_cell* cell = &s->cells[i];
		cell->name = iw_arena_string(&s->paths, item->name);
		if (cell->name.p == NULL) iw_log_write(IW_LOG_ERROR, IW_STR("Could not keep a collage file path"));
		cell->focus = item->focus;

		/* A folder has no decode to wait for, so it goes straight to its name. */
		if (!item->image || cell->name.len == 0) cell->state = IW_CELL_SKIPPED;

		if (item->thumb != NULL && iw_dib_is_open(item->thumb))
		{
			iw_dib_copy(&cell->dib, item->thumb);
			cell->size_source = iw_dib_original_size(item->thumb);
		}
	}

	/* A collage is laid out to the pane, so there is nothing to scroll and no bars. */
	iw_view_set_scroll_size(&s->view, 0, 0, IW_JUST_NONE);
	arrange_collage(s);
	update_bars(s);
	invalidate(s, true);
}

/* ---- Drawing ------------------------------------------------------------------------------------------------ */

/* A line of white text on a wash: how the pane names anything it has no picture for. */
static void draw_label(iw_ddc* ddc, iw_string text, RECT rect)
{
	if (text.len == 0 || IsRectEmpty(&rect)) return;

	iw_ddc_fill(ddc, rect, IW_LABEL_WASH);
	SetTextColor(ddc->dc, RGB(255, 255, 255));

	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice wide = iw_text_wide_arena(&iw_app.scratch, text);
	if (wide.p != NULL)
		DrawTextW(ddc->dc, wide.p, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
	iw_arena_restore(&iw_app.scratch, mark);
}

/* One selected thing with no picture in it - a folder, a video, a raw file, or one still decoding. */
static void draw_message(const iw_image_state* s, iw_ddc* ddc)
{
	const HFONT previous = select_font(ddc->dc, default_gui_font());
	const RECT view = iw_view_rect(&s->view);

	RECT text = {0, 0, pane_max(rect_width(&view) - IW_LABEL_PADDING * 4, 0), 0};
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_wslice wide = iw_text_wide_arena(&iw_app.scratch, iw_text_view(&s->caption));
	if (wide.p != NULL) DrawTextW(ddc->dc, wide.p, -1, &text, DT_CALCRECT | DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
	iw_arena_restore(&iw_app.scratch, mark);

	RECT rect = text;
	InflateRect(&rect, IW_LABEL_PADDING * 2, IW_LABEL_PADDING);
	const POINT view_center = rect_center(&view);
	const POINT rect_mid = rect_center(&rect);
	OffsetRect(&rect, view_center.x - rect_mid.x, view_center.y - rect_mid.y);
	draw_label(ddc, iw_text_view(&s->caption), rect);

	if (previous != NULL) select_font(ddc->dc, previous);
}

static void draw_collage(const iw_image_state* s, iw_ddc* ddc)
{
	const HFONT previous = select_font(ddc->dc, default_gui_font());
	draw_label(ddc, iw_text_view(&s->caption), caption_rect(s));

	for (size_t i = 0; i < s->cell_count; ++i)
	{
		const iw_cell* cell = &s->cells[i];
		RECT rect = cell->rect;
		InflateRect(&rect, -IW_CELL_GAP / 2, -IW_CELL_GAP / 2);
		if (IsRectEmpty(&rect)) continue;

		if (iw_dib_is_open(&cell->dib)) iw_ddc_draw_scaled(ddc, &cell->dib, center_in(iw_dib_size(&cell->dib), rect));
		else
		{
			/* A folder, a file that is not a picture, or one whose turn has not come: its name is all there is. */
			const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
			draw_label(ddc, file_name_part(&iw_app.scratch, cell->name), rect);
			iw_arena_restore(&iw_app.scratch, mark);
		}

		if (cell->focus) iw_ddc_frame_focus(ddc, rect);
	}

	if (previous != NULL) select_font(ddc->dc, previous);
}

static void image_draw(iw_view_base* view, iw_ddc* ddc)
{
	const iw_image_state* s = (const iw_image_state*)view;
	if (s->collage)
	{
		draw_collage(s, ddc);
		return;
	}

	if (!iw_dib_is_open(&s->preview) || s->size_scaled.cx <= 0 || s->size_scaled.cy <= 0)
	{
		draw_message(s, ddc);
		return;
	}

	/* Centring cannot be done with a negative scroll offset, so a picture smaller than the pane is centred as it is
	   drawn. */
	const RECT view_rect = iw_view_rect(view);
	const POINT origin = {pane_max((rect_width(&view_rect) - s->size_scaled.cx) / 2, 0),
	                      pane_max((rect_height(&view_rect) - s->size_scaled.cy) / 2, 0)};

	const iw_dib* source = image_source(s);
	if (same_size(s->size_scaled, iw_dib_size(source))) iw_ddc_draw_dib(ddc, source, origin);
	else if (same_size(s->size_scaled, iw_dib_size(&s->scaled))) iw_ddc_draw_dib(ddc, &s->scaled, origin);
	else iw_ddc_draw_filtered(ddc, source, rect_at(origin, s->size_scaled), &iw_app.scratch);
}

/* ---- The pan navigator (CImageNavigate) --------------------------------------------------------------------- */

/* A thumbnail of the whole picture with the visible rectangle drawn on it. It is dragged with the button still down, so
   it holds the capture and runs its own loop until it closes. */
typedef struct iw_navigate
{
	iw_image_state* pane; /* the picture pane it scrolls */
	const iw_dib* thumb;  /* the whole picture, reduced */
	HWND hwnd;            /* null once the window is gone */
	RECT visible;         /* the part on show, in thumbnail coordinates */
	SIZE grab;            /* where the cursor took the rectangle, relative to its corner */
	POINT restore;        /* the scroll position Escape returns to */
} iw_navigate;

static void navigate_paint(const iw_navigate* nav)
{
	PAINTSTRUCT paint;
	const HDC dc = BeginPaint(nav->hwnd, &paint);
	iw_dib_draw(nav->thumb, dc, (POINT){0, 0}, rect_at((POINT){0, 0}, iw_dib_size(nav->thumb)));
	DrawFocusRect(dc, &nav->visible);
	EndPaint(nav->hwnd, &paint);
}

static void navigate_scroll_to_visible(const iw_navigate* nav)
{
	const SIZE thumb = iw_dib_size(nav->thumb);
	const SIZE all = nav->pane->view.scroll_size;
	iw_view_scroll_to(&nav->pane->view, MulDiv(nav->visible.left, all.cx, thumb.cx),
	                  MulDiv(nav->visible.top, all.cy, thumb.cy));
}

static void navigate_mouse_move(iw_navigate* nav, POINT point)
{
	const HDC dc = GetDC(nav->hwnd);
	DrawFocusRect(dc, &nav->visible);

	const SIZE size = {rect_width(&nav->visible), rect_height(&nav->visible)};
	const POINT moved = {point.x + nav->grab.cx, point.y + nav->grab.cy};
	SetRect(&nav->visible, moved.x, moved.y, moved.x + size.cx, moved.y + size.cy);

	const SIZE thumb = iw_dib_size(nav->thumb);
	SIZE offset = {0, 0};
	if (nav->visible.left < 0) offset.cx = -nav->visible.left;
	else if (nav->visible.right > thumb.cx) offset.cx = thumb.cx - nav->visible.right;

	if (nav->visible.top < 0) offset.cy = -nav->visible.top;
	else if (nav->visible.bottom > thumb.cy) offset.cy = thumb.cy - nav->visible.bottom;
	OffsetRect(&nav->visible, offset.cx, offset.cy);

	DrawFocusRect(dc, &nav->visible);
	navigate_scroll_to_visible(nav);
	ReleaseDC(nav->hwnd, dc);
}

static void navigate_key_down(iw_navigate* nav, UINT key)
{
	if (key != VK_ESCAPE) return;

	iw_view_scroll_to(&nav->pane->view, nav->restore.x, nav->restore.y);
	DestroyWindow(nav->hwnd);
}

static LRESULT CALLBACK navigate_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_NCCREATE)
	{
		iw_navigate* created = (iw_navigate*)((const CREATESTRUCTW*)lparam)->lpCreateParams;
		created->hwnd = window;
		SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)created);
		return DefWindowProcW(window, message, wparam, lparam);
	}

	iw_navigate* nav = (iw_navigate*)GetWindowLongPtrW(window, GWLP_USERDATA);
	if (nav == NULL) return DefWindowProcW(window, message, wparam, lparam);

	switch (message)
	{
	case WM_PAINT: navigate_paint(nav); return 0;
	case WM_MOUSEMOVE: navigate_mouse_move(nav, iw_message_point(lparam)); return 0;
	case WM_LBUTTONUP: DestroyWindow(window); return 0;
	case WM_KEYDOWN: navigate_key_down(nav, (UINT)wparam); return 0;
	case WM_DESTROY:
		if (GetCapture() == window) ReleaseCapture();
		break;
	case WM_NCDESTROY:
		nav->hwnd = NULL;
		SetWindowLongPtrW(window, GWLP_USERDATA, 0);
		break;
	default: break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static bool navigate_create(iw_navigate* nav, RECT rect)
{
	const HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSEXW klass = {(UINT)sizeof(WNDCLASSEXW)};
	klass.style = CS_SAVEBITS;
	klass.lpfnWndProc = navigate_proc;
	klass.hInstance = instance;
	klass.hCursor = LoadCursorW(NULL, IDC_ARROW);
	klass.lpszClassName = kNavigateClass;
	if (!RegisterClassExW(&klass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

	nav->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kNavigateClass, NULL, WS_POPUP | WS_VISIBLE | WS_BORDER, rect.left,
	                            rect.top, rect_width(&rect), rect_height(&rect), nav->pane->view.hwnd, NULL, instance,
	                            nav);
	return nav->hwnd != NULL;
}

static void clamp_to_work_area(RECT* rect)
{
	RECT work = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
	const HMONITOR monitor = MonitorFromRect(rect, MONITOR_DEFAULTTONEAREST);
	MONITORINFO info = {(DWORD)sizeof(MONITORINFO)};
	if (monitor != NULL && GetMonitorInfoW(monitor, &info)) work = info.rcWork;

	SIZE offset = {0, 0};
	if (rect->left < work.left) offset.cx = work.left - rect->left;
	else if (rect->right > work.right) offset.cx = work.right - rect->right;

	if (rect->top < work.top) offset.cy = work.top - rect->top;
	else if (rect->bottom > work.bottom) offset.cy = work.bottom - rect->bottom;
	OffsetRect(rect, offset.cx, offset.cy);
}

static void navigate_pump(iw_navigate* nav)
{
	MSG msg;
	while (nav->hwnd != NULL)
	{
		const BOOL result = GetMessageW(&msg, NULL, 0, 0);
		if (result == 0)
		{
			/* WM_QUIT belongs to the outer loop, not to this one. */
			PostQuitMessage((int)msg.wParam);
			break;
		}
		if (result == -1) break;

		if (GetCapture() != nav->hwnd)
		{
			DestroyWindow(nav->hwnd);
			break;
		}

		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}

	if (GetCapture() == nav->hwnd) ReleaseCapture();
}

static void navigate_track(iw_image_state* s, const iw_dib* thumb, RECT button)
{
	const SIZE thumb_size = iw_dib_size(thumb);
	const RECT view_rect = iw_view_rect(&s->view);
	const SIZE all = s->view.scroll_size;
	if (all.cx <= 0 || all.cy <= 0 || thumb_size.cx <= 0 || thumb_size.cy <= 0) return;

	iw_navigate nav = {0};
	nav.pane = s;
	nav.thumb = thumb;
	nav.restore = s->view.scroll;
	SetRect(&nav.visible, MulDiv(nav.restore.x, thumb_size.cx, all.cx), MulDiv(nav.restore.y, thumb_size.cy, all.cy),
	        MulDiv(pane_min(nav.restore.x + rect_width(&view_rect), all.cx), thumb_size.cx, all.cx),
	        MulDiv(pane_min(nav.restore.y + rect_height(&view_rect), all.cy), thumb_size.cy, all.cy));

	/* Centred on the button that opened it, then kept on the work area. */
	RECT rect = rect_at((POINT){0, 0}, thumb_size);
	const POINT button_center = rect_center(&button);
	const POINT rect_mid = rect_center(&rect);
	OffsetRect(&rect, button_center.x - rect_mid.x, button_center.y - rect_mid.y);
	clamp_to_work_area(&rect);

	if (!navigate_create(&nav, rect)) return;

	POINT point;
	GetCursorPos(&point);
	ScreenToClient(nav.hwnd, &point);

	/* The grab point, so the rectangle does not jump under the cursor. */
	nav.grab = (SIZE){nav.visible.left - point.x, nav.visible.top - point.y};
	SetCapture(nav.hwnd);
	navigate_pump(&nav);
	if (IsWindow(nav.hwnd)) DestroyWindow(nav.hwnd);
}

static void track_navigate(iw_image_state* s, RECT button)
{
	if (!can_pan(s) || !iw_dib_is_open(&s->preview)) return;

	iw_dib thumb = {0};
	const SIZE size = iw_fit_to_box(s->size_image, (SIZE){IW_NAVIGATE_EDGE, IW_NAVIGATE_EDGE});
	if (!iw_dib_scale_to(&s->preview, size, NULL, &thumb)) return;

	navigate_track(s, &thumb, button);
	iw_dib_close(&thumb);
}

/* ---- Strip, footer and tooltip ------------------------------------------------------------------------------ */

/* The strip's popup is the frame's own Image menu, so its ids route back here through the frame. */
static void track_mode_menu(const iw_image_state* s, RECT button)
{
	const HMENU menu = LoadMenuW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDR_MAINFRAME));
	if (menu == NULL) return;

	/* The strip sits on the bottom edge, so the menu grows upwards. */
	const HMENU popup = GetSubMenu(menu, IW_MENU_IMAGE);
	if (popup != NULL)
		TrackPopupMenu(popup, TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_LEFTBUTTON, button.left, button.top, 0,
		               GetAncestor(s->view.hwnd, GA_ROOT), NULL);
	DestroyMenu(menu);
}

/* The navigator is dragged with the button still down, so it opens on the press: a toolbar reports a click only on the
   release. Swallowing the press also means no WM_COMMAND follows. */
static bool image_toolbar_down(iw_image_state* s, POINT point)
{
	const int32_t hit = (int32_t)SendMessageW(s->tool_bar, TB_HITTEST, 0, (LPARAM)&point);
	if (hit < 0 || hit != (int32_t)SendMessageW(s->tool_bar, TB_COMMANDTOINDEX, (WPARAM)ID_NAVIGATE, 0) || !can_pan(s))
		return false;

	track_navigate(s, button_rect(s, ID_NAVIGATE));
	return true;
}

static void toolbar_release_images(HWND toolbar)
{
	const HIMAGELIST images = (HIMAGELIST)SendMessageW(toolbar, TB_GETIMAGELIST, 0, 0);
	if (images != NULL) ImageList_Destroy(images);
}

static LRESULT CALLBACK toolbar_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                     DWORD_PTR context)
{
	if (message == WM_NCDESTROY)
	{
		toolbar_release_images(window);
		RemoveWindowSubclass(window, toolbar_proc, id);
	}
	if (message == WM_LBUTTONDOWN && image_toolbar_down((iw_image_state*)context, iw_message_point(lparam))) return 0;
	return DefSubclassProc(window, message, wparam, lparam);
}

/* The footer forwards what the pane's controls send it to the pane, and the frame's own scroll bars to the frame. */
static LRESULT CALLBACK footer_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                    DWORD_PTR context)
{
	const iw_image_state* s = (const iw_image_state*)context;
	if (message == WM_NCDESTROY) RemoveWindowSubclass(window, footer_proc, id);

	if (message == WM_HSCROLL && (HWND)lparam != s->track_zoom)
		return SendMessageW(GetParent(window), message, wparam, lparam);
	if (message == WM_HSCROLL || message == WM_COMMAND || message == WM_NOTIFY)
		return SendMessageW(s->view.hwnd, message, wparam, lparam);
	return DefSubclassProc(window, message, wparam, lparam);
}

static void image_zoom_scroll(iw_image_state* s, UINT code, int16_t pos)
{
	/* A track-ending notification on its own is not a request to leave Fit mode. */
	if (code == TB_ENDTRACK)
	{
		if (s->tracking)
		{
			s->tracking = false;
			update_scale(s);
			save_scale(s);
		}
		return;
	}

	const bool was_tracking = s->tracking;
	const int32_t scale = (code == TB_THUMBPOSITION || code == TB_THUMBTRACK) ? pos : track_position(s->track_zoom);
	s->tracking = code == TB_THUMBTRACK;

	if (scale != s->scale || s->scale_type != IW_SCALE_NORMAL) set_scale(s, scale);
	else if (was_tracking && !s->tracking)
	{
		update_scale(s);
		save_scale(s);
	}
}

static LRESULT image_tooltip(iw_image_state* s, NMTTDISPINFOW* info)
{
	if ((info->uFlags & TTF_IDISHWND) != 0) return 0;

	const char* text;
	switch ((UINT)info->hdr.idFrom)
	{
	case ID_MODE_FITTOWINDOW: text = "Fit to Window"; break;
	case ID_MODE_ACTUALSIZE: text = "Actual Size"; break;
	case ID_MODE_ZOOM: text = "Zoom"; break;
	case ID_NAVIGATE: text = "Navigate"; break;
	default: return 0;
	}

	iw_text_set(&s->tool_text, iw_string_cstr(text));
	iw_text_wide_into(iw_text_view(&s->tool_text), image_tool_wide, IW_TOOL_WIDE_CAP);
	info->lpszText = image_tool_wide;
	info->hinst = NULL;
	return 0;
}

/* ---- Mouse, cursor and window size -------------------------------------------------------------------------- */

static void image_left_down(iw_image_state* s, POINT point)
{
	SetFocus(s->view.hwnd);

	const RECT view_rect = iw_view_rect(&s->view);
	if (!can_pan(s) || !PtInRect(&view_rect, point)) return;

	s->panning = true;
	s->pan_start = point;
	s->pan_origin = s->view.scroll;
	SetCapture(s->view.hwnd);
}

static void image_left_up(iw_image_state* s)
{
	if (s->panning) ReleaseCapture(); /* WM_CAPTURECHANGED clears the flag */
}

static void image_mouse_move(iw_image_state* s, POINT point)
{
	if (!s->panning) return;

	/* The picture follows the cursor, so the scroll offset moves against it. */
	iw_view_scroll_to(&s->view, s->pan_origin.x - (point.x - s->pan_start.x),
	                  s->pan_origin.y - (point.y - s->pan_start.y));
}

static bool image_set_cursor(const iw_image_state* s, HWND window, UINT hit)
{
	if (window != s->view.hwnd || hit != HTCLIENT || !can_pan(s)) return false;

	SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
	return true;
}

static void image_size(iw_image_state* s)
{
	if (s->collage) arrange_collage(s);
	else if (s->scale_type != IW_SCALE_NORMAL) update_scale(s);
	else iw_view_set_scroll_size(&s->view, s->view.scroll_size.cx, s->view.scroll_size.cy, IW_JUST_NONE);

	invalidate(s, false);
}

void iw_image_resize_finished(void)
{
	iw_image_state* s = &iw_app.image;
	if (s->alive && !s->collage)
	{
		if (!same_size(s->size_scaled, iw_dib_size(&s->scaled))) schedule_scale(s);
		queue_selected_load(s);
	}
}

/* ---- Window lifetime ---------------------------------------------------------------------------------------- */

static LRESULT image_create(iw_image_state* s)
{
	if (!iw_view_create_bars(&s->view)) return -1;

	const HDC dc = GetDC(s->view.hwnd);
	const HFONT previous = select_font(dc, default_gui_font());
	TEXTMETRICW metrics = {0};
	GetTextMetricsW(dc, &metrics);
	select_font(dc, previous);
	ReleaseDC(s->view.hwnd, dc);
	s->caption_height = pane_max(metrics.tmHeight + 8, IW_CAPTION_HEIGHT_MIN);

	return iw_worker_start(&s->loader) ? 0 : -1;
}

/* Jobs still in flight belong to a dead pane: the message loop drops them. */
static void image_destroying(iw_image_state* s)
{
	s->alive = false;
	InterlockedIncrement(&s->load_order);
	InterlockedIncrement(&s->scale_order);
}

/* The last message: the loader stops and the pictures go. */
static void image_release(iw_image_state* s)
{
	iw_worker_stop(&s->loader);

	iw_ddc_close(&s->view.ddc);
	iw_dib_close(&s->preview);
	iw_dib_close(&s->mip);
	iw_dib_close(&s->scaled);
	s->load_initial = false;
	s->load_pending = false;
	for (size_t i = 0; i < s->cell_count; ++i) cell_clear(&s->cells[i]);
	s->cell_count = 0;
	s->file_name = (iw_string){0};
	iw_arena_free(&s->paths);
}

iw_string iw_image_file_path(const POINT* client_point)
{
	const iw_image_state* s = &iw_app.image;
	if (!s->collage) return s->file_name;
	for (size_t i = 0; i < s->cell_count; ++i)
	{
		const iw_cell* cell = &s->cells[i];
		if (client_point != NULL ? PtInRect(&cell->rect, *client_point) : cell->focus) return cell->name;
	}
	return (iw_string){0};
}

static void image_context_menu(HWND window, POINT screen)
{
	const RECT view = iw_view_rect(&iw_app.image.view);
	const bool keyboard = screen.x == -1 && screen.y == -1;
	POINT client = screen;
	if (keyboard)
	{
		screen = rect_center(&view);
		if (!ClientToScreen(window, &screen)) return;
	}
	else if (!ScreenToClient(window, &client) || !PtInRect(&view, client)) return;
	iw_frame_file_menu(screen, iw_image_file_path(keyboard ? NULL : &client), true);
}

static LRESULT CALLBACK image_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_image_state* s = &iw_app.image;
	LRESULT result = 0;

	switch (message)
	{
	case WM_NCCREATE:
		iw_view_init(&s->view, window);
		iw_arena_init_growable(&s->paths, 0);
		s->view.draw = image_draw;
		break;
	case WM_CREATE: return image_create(s);
	case WM_DESTROY: image_destroying(s); break;
	case WM_NCDESTROY: image_release(s); break;
	case WM_SIZE: image_size(s); return 0;
	case WM_HSCROLL:
		if ((HWND)lparam != s->track_zoom) break;
		image_zoom_scroll(s, LOWORD(wparam), (int16_t)HIWORD(wparam));
		return 0;
	case WM_LBUTTONDOWN: image_left_down(s, iw_message_point(lparam)); return 0;
	case WM_LBUTTONUP: image_left_up(s); return 0;
	case WM_CONTEXTMENU:
		if ((HWND)wparam != window) break;
		image_context_menu(window, iw_message_point(lparam));
		return 0;
	case WM_MOUSEMOVE: image_mouse_move(s, iw_message_point(lparam)); return 0;
	case WM_CAPTURECHANGED: s->panning = false; return 0;
	case WM_SETCURSOR:
		if (image_set_cursor(s, (HWND)wparam, LOWORD(lparam))) return TRUE;
		break;
	case WM_COMMAND:
		if (LOWORD(wparam) == IW_ID_IMAGE_SCALE_EDIT && HIWORD(wparam) == EN_KILLFOCUS)
		{
			if (SendMessageW(s->edit_scale, EM_GETMODIFY, 0, 0) != 0) iw_image_apply_scale_text();
			else update_bars(s);
			return 0;
		}
		if (iw_image_command(LOWORD(wparam))) return 0;
		break;
	case WM_NOTIFY:
		if (lparam != 0 && ((const NMHDR*)lparam)->code == TTN_GETDISPINFOW)
			return image_tooltip(s, (NMTTDISPINFOW*)lparam);
		break;
	default: break;
	}

	if (iw_view_message(&s->view, message, wparam, lparam, &result)) return result;
	return DefWindowProcW(window, message, wparam, lparam);
}

/* ---- The public interface ----------------------------------------------------------------------------------- */

bool iw_image_command(int32_t id)
{
	iw_image_state* s = &iw_app.image;
	switch (id)
	{
	case ID_MODE_FITTOWINDOW: set_scale_type(s, IW_SCALE_FIT); return true;
	case ID_MODE_ACTUALSIZE: set_scale(s, 100); return true;
	case ID_MODE_SCALEDOWNTOFIT: set_scale_type(s, IW_SCALE_DOWN); return true;
	case ID_MODE_SCALEUPTOFIT: set_scale_type(s, IW_SCALE_UP); return true;
	case ID_MODE_ZOOM: track_mode_menu(s, button_rect(s, ID_MODE_ZOOM)); return true;
	case ID_MODE_TOGGLE_ZOOM:
		if (is_fit(s)) set_scale(s, 100);
		else set_scale_type(s, IW_SCALE_FIT);
		return true;
	case ID_NAVIGATE: track_navigate(s, button_rect(s, ID_NAVIGATE)); return true;
	default: break;
	}

	if (id < ID_MODE_25 || id > ID_MODE_200) return false;
	for (size_t i = 0; i < ARRAYSIZE(kZooms); ++i)
		if (kZooms[i].id == id) set_scale(s, kZooms[i].percent);
	return true;
}

void iw_image_show(const iw_preview_selection* selection)
{
	iw_image_state* s = &iw_app.image;
	IW_CHECK(selection->count == 0 || selection->items != NULL);

	if (selection->selected > 1) show_collage(s, selection);
	else show_one(s, selection->count != 0 ? &selection->items[0] : NULL);
}

void iw_image_status_text(iw_text_buf* out)
{
	const iw_image_state* s = &iw_app.image;
	if (s->collage || (!iw_dib_is_open(&s->preview) && s->pixel_bits == 0))
	{
		iw_text_set(out, iw_text_view(&s->caption));
		return;
	}

	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	iw_string_buf b = text_builder();
	iw_string_buf_add(&b, file_name_part(&iw_app.scratch, s->file_name));

	if (s->size_image.cx > 0 && s->size_image.cy > 0)
	{
		iw_string_buf_add(&b, IW_STR("  "));
		iw_string_buf_add_u64(&b, (uint64_t)s->size_image.cx);
		iw_string_buf_add(&b, IW_STR(" x "));
		iw_string_buf_add_u64(&b, (uint64_t)s->size_image.cy);
	}

	if (s->pixel_bits != 0)
	{
		const char* format = s->pixel_bits <= 8 ? "indexed" : (s->pixel_bits == 32 ? "BGRA" : "RGB");
		iw_string_buf_add(&b, IW_STR("  "));
		iw_string_buf_add_u64(&b, s->pixel_bits);
		iw_string_buf_add(&b, IW_STR("-bit "));
		iw_string_buf_add(&b, iw_string_cstr(format));
	}

	if (s->bytes > 0)
	{
		iw_string_buf_add(&b, IW_STR("  "));
		file_size_add(&b, s->bytes);
	}

	iw_text_set(out, iw_string_buf_text(&b));
	iw_arena_restore(&iw_app.scratch, mark);
}

void iw_image_set_fullscreen(bool fullscreen)
{
	iw_image_state* s = &iw_app.image;
	if (fullscreen == s->fullscreen) return;

	s->fullscreen = fullscreen;
	if (fullscreen)
	{
		s->window_scale_type = s->scale_type;
		s->window_scale = s->scale_set;
		s->scale_type = IW_SCALE_FIT;
		s->view.background = (HBRUSH)GetStockObject(BLACK_BRUSH);
	}
	else
	{
		s->scale_type = s->window_scale_type;
		s->scale_set = s->window_scale;
		s->view.background = NULL;
	}
	update_scale(s);
}

bool iw_image_pan_with_key(WPARAM key)
{
	iw_image_state* s = &iw_app.image;
	if (!can_pan(s)) return false;

	switch (key)
	{
	case VK_LEFT: iw_view_scroll_to(&s->view, s->view.scroll.x - IW_PAN_STEP, s->view.scroll.y); return true;
	case VK_RIGHT: iw_view_scroll_to(&s->view, s->view.scroll.x + IW_PAN_STEP, s->view.scroll.y); return true;
	case VK_UP: iw_view_scroll_to(&s->view, s->view.scroll.x, s->view.scroll.y - IW_PAN_STEP); return true;
	case VK_DOWN: iw_view_scroll_to(&s->view, s->view.scroll.x, s->view.scroll.y + IW_PAN_STEP); return true;
	default: return false;
	}
}

bool iw_image_end_pan(void)
{
	const iw_image_state* s = &iw_app.image;
	return s->panning && GetCapture() == s->view.hwnd && ReleaseCapture() != FALSE;
}

void iw_image_apply_scale_text(void)
{
	iw_image_state* s = &iw_app.image;
	const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
	const iw_string text = window_text(&iw_app.scratch, s->edit_scale);
	SendMessageW(s->edit_scale, EM_SETMODIFY, FALSE, 0);
	parse_scale_text(s, text);
	iw_arena_restore(&iw_app.scratch, mark);

	update_scale(s);
	save_scale(s);
}

bool iw_image_scale_edit_has_focus(void)
{
	return scale_edit_has_focus(&iw_app.image);
}

bool iw_image_create_footer(HWND footer)
{
	iw_image_state* s = &iw_app.image;
	if (!SetWindowSubclass(footer, footer_proc, 1, (DWORD_PTR)s)) return false;

	const HINSTANCE instance = GetModuleHandleW(NULL);
	s->tool_bar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
	                              WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | CCS_NORESIZE | CCS_NOPARENTALIGN |
	                                  CCS_NODIVIDER | TBSTYLE_TOOLTIPS,
	                              0, 0, 0, 0, footer, (HMENU)(UINT_PTR)IW_ID_IMAGE_TOOLBAR, instance, NULL);
	if (s->tool_bar == NULL || !SetWindowSubclass(s->tool_bar, toolbar_proc, 1, (DWORD_PTR)s)) return false;

	SendMessageW(s->tool_bar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);

	/* Plain buttons, so the strip is glyphs only: a drop-down arrow doubles the width of a button in a gutter one
	   scroll bar wide. The two that open a popup do it from their command handler. */
	TBBUTTON buttons[] = {
		{
			.iBitmap = IW_GLYPH_FIT,
			.idCommand = ID_MODE_FITTOWINDOW,
			.fsState = TBSTATE_ENABLED,
			.fsStyle = BTNS_CHECK,
		},
		{
			.iBitmap = IW_GLYPH_ACTUAL,
			.idCommand = ID_MODE_ACTUALSIZE,
			.fsState = TBSTATE_ENABLED,
			.fsStyle = BTNS_CHECK,
		},
		{
			.iBitmap = IW_GLYPH_ZOOM,
			.idCommand = ID_MODE_ZOOM,
			.fsState = TBSTATE_ENABLED,
			.fsStyle = BTNS_BUTTON,
		},
		{
			.iBitmap = IW_GLYPH_NAVIGATE,
			.idCommand = ID_NAVIGATE,
			.fsState = TBSTATE_ENABLED,
			.fsStyle = BTNS_BUTTON,
		},
	};
	SendMessageW(s->tool_bar, TB_ADDBUTTONSW, ARRAYSIZE(buttons), (LPARAM)buttons);

	s->edit_scale = CreateWindowExW(WS_EX_STATICEDGE, L"EDIT", NULL, WS_CHILD | WS_VISIBLE | ES_CENTER | ES_AUTOHSCROLL,
	                                0, 0, 0, 0, footer, (HMENU)(UINT_PTR)IW_ID_IMAGE_SCALE_EDIT, instance, NULL);
	if (s->edit_scale == NULL) return false;
	{
		const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
		set_window_text(s->edit_scale, scale_text(&iw_app.scratch, s));
		iw_arena_restore(&iw_app.scratch, mark);
	}
	SendMessageW(s->edit_scale, EM_LIMITTEXT, IW_SCALE_TEXT_LIMIT, 0);

	s->track_zoom = CreateWindowExW(0, TRACKBAR_CLASSW, NULL,
	                                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TBS_HORZ | TBS_NOTICKS, 0, 0, 0, 0,
	                                footer, (HMENU)(UINT_PTR)IW_ID_IMAGE_ZOOM_TRACK, instance, NULL);
	if (s->track_zoom == NULL) return false;
	SendMessageW(s->track_zoom, TBM_SETRANGE, FALSE, MAKELPARAM(IW_IMAGE_TRACK_MIN, IW_IMAGE_TRACK_MAX));
	SendMessageW(s->track_zoom, TBM_SETPAGESIZE, 0, 10);
	SendMessageW(s->track_zoom, TBM_SETPOS, TRUE, (LPARAM)s->scale);

	iw_image_set_dpi();
	update_bars(s);
	return true;
}

void iw_image_set_dpi(void)
{
	iw_image_state* s = &iw_app.image;
	iw_view_set_dpi(&s->view);
	const int32_t size = iw_ui_px(IW_GLYPH_WIDTH);
	HIMAGELIST icons = iw_dpi_glyph_strip(GetModuleHandleW(NULL), IDB_PREVIEW_MODE, IW_GLYPH_WIDTH, size,
	                                      RGB(255, 0, 255));
	if (icons != NULL)
	{
		HIMAGELIST old = (HIMAGELIST)SendMessageW(s->tool_bar, TB_SETIMAGELIST, 0, (LPARAM)icons);
		if (old != NULL) ImageList_Destroy(old);
	}
	SendMessageW(s->tool_bar, TB_SETBITMAPSIZE, 0, MAKELPARAM(size, size));
	SendMessageW(s->tool_bar, TB_SETBUTTONSIZE, 0, MAKELPARAM(s->view.bar_cy, s->view.bar_cy));
	SendMessageW(s->edit_scale, WM_SETFONT, (WPARAM)default_gui_font(), TRUE);
}

int32_t iw_image_layout_footer(RECT client)
{
	const iw_image_state* s = &iw_app.image;
	const int32_t height = rect_height(&client);
	const int32_t cy = pane_min(s->view.bar_cy, height);
	const int32_t y = (height - cy) / 2;

	RECT last = {0, 0, cy, cy};
	const int32_t buttons = (int32_t)SendMessageW(s->tool_bar, TB_BUTTONCOUNT, 0, 0);
	if (buttons > 0) SendMessageW(s->tool_bar, TB_GETITEMRECT, (WPARAM)(buttons - 1), (LPARAM)&last);

	const int32_t cx_tool = last.right;
	const int32_t edit = iw_ui_px(IW_EDIT_WIDTH);
	const int32_t gap = iw_ui_px(IW_FOOTER_GAP);
	const int32_t cx_fixed = cx_tool + edit + 3 * gap;
	const int32_t cx_status = pane_min(iw_ui_px(IW_STATUS_WIDTH_MAX), rect_width(&client) / 2);
	const int32_t cx_available = rect_width(&client) - cx_status;
	if (cy <= 0 || cx_available < cx_fixed)
	{
		iw_view_hide_control(s->track_zoom);
		iw_view_hide_control(s->edit_scale);
		iw_view_hide_control(s->tool_bar);
		return 0;
	}

	const int32_t cx_track = pane_min(cx_available - cx_fixed, iw_ui_px(IW_TRACK_WIDTH_MAX));
	int32_t x = gap;
	if (cx_track >= iw_ui_px(IW_TRACK_WIDTH_MIN))
	{
		iw_view_place_control(s->track_zoom, (RECT){x, y, x + cx_track, y + cy});
		x += cx_track;
	}
	else iw_view_hide_control(s->track_zoom);

	iw_view_place_control(s->edit_scale, (RECT){x, y, x + edit, y + cy});
	x += edit + gap;
	iw_view_place_control(s->tool_bar, (RECT){x, y, x + cx_tool, y + cy});
	return x + cx_tool + gap;
}

void iw_image_on_loaded(iw_job* job)
{
	iw_image_state* s = &iw_app.image;
	if (iw_status_stale(&job->status)) return;
	s->load_initial = false;
	s->load_pending = false;

	if (!job->loaded || !iw_dib_is_open(&job->dib))
	{
		if (job->jpeg_scale != 0)
		{
			s->failed_jpeg_scale = job->jpeg_scale;
			return;
		}
		/* Nothing decoded: the stand-in goes too, rather than leave a thumbnail blown up over a file that cannot
		   be shown. */
		iw_dib_close(&s->preview);
		s->placeholder = false;
		s->size_image = (SIZE){0, 0};
		set_label(s, true);
		update_scale(s);
		return;
	}

	const SIZE original = iw_dib_original_size(&job->dib);
	const bool same_geometry = job->jpeg_scale != 0 && same_size(original, s->size_image);
	if (same_geometry)
	{
		if (job->jpeg_scale != selected_jpeg_scale(s)) return;
		if (job->jpeg_scale != job->dib.jpeg_scale)
		{
			s->failed_jpeg_scale = job->jpeg_scale;
			if (job->dib.jpeg_scale == 0 || job->dib.jpeg_scale >= s->preview.jpeg_scale) return;
		}
	}
	s->size_image = original;
	s->pixel_bits = iw_dib_bpp(&job->dib);
	iw_dib_attach(&s->preview, &job->dib);
	iw_dib_attach(&s->mip, &job->source);
	s->placeholder = false;
	if (same_geometry)
	{
		schedule_scale(s);
		update_bars(s);
		invalidate(s, true);
	}
	else
	{
		update_scale(s);
	}
}

void iw_image_on_scaled(iw_job* job)
{
	iw_image_state* s = &iw_app.image;
	if (iw_status_stale(&job->status)) return;

	iw_dib_close(&s->scaled);
	iw_dib_attach(&s->scaled, &job->dib);

	invalidate(s, true);
}

void iw_image_on_cell_loaded(iw_job* job)
{
	iw_image_state* s = &iw_app.image;
	if (iw_status_stale(&job->status) || job->index < 0 || (size_t)job->index >= s->cell_count) return;

	iw_cell* cell = &s->cells[job->index];
	if (!iw_dib_is_open(&job->dib))
	{
		/* Nothing to ask for again; the thumbnail, if there is one, stays. */
		cell->state = IW_CELL_SKIPPED;
		return;
	}

	const bool reshape = !same_size(cell->size_source, job->source_size);
	iw_dib_attach(&cell->dib, &job->dib);
	cell->size_source = job->source_size;
	cell->state = IW_CELL_RESIDENT;

	/* The packing is by aspect, so a cell whose real shape was not known from a thumbnail changes the whole layout. */
	if (reshape) arrange_collage(s);
	invalidate(s, true);
}

iw_scale_type iw_image_scale_type(void)
{
	return iw_app.image.scale_type;
}

bool iw_image_create(HWND parent, RECT bounds, DWORD style)
{
	iw_image_state* s = &iw_app.image;
	s->alive = true;

	{
		const iw_arena_mark mark = iw_arena_save(&iw_app.scratch);
		parse_scale_text(s, iw_settings_get(&iw_app.scratch, kSettingsSection, kScaleKey, IW_STR("Fit")));
		iw_arena_restore(&iw_app.scratch, mark);
	}

	const HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSEXW klass = {(UINT)sizeof(WNDCLASSEXW)};
	klass.style = CS_DBLCLKS;
	klass.lpfnWndProc = image_proc;
	klass.hInstance = instance;
	klass.hCursor = LoadCursorW(NULL, IDC_ARROW);
	klass.lpszClassName = kImageClass;
	if (!RegisterClassExW(&klass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

	const int32_t width = bounds.right == CW_USEDEFAULT ? CW_USEDEFAULT : bounds.right - bounds.left;
	const int32_t height = bounds.bottom == CW_USEDEFAULT ? CW_USEDEFAULT : bounds.bottom - bounds.top;
	return CreateWindowExW(0, kImageClass, NULL, style, bounds.left, bounds.top, width, height, parent, NULL, instance,
	                       NULL) != NULL;
}
