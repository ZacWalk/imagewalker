/* Explorer-style selection: a focus, an anchor and a set of selected indexes (Selection.h). */

#include "iw_app.h"

static bool iw_selection_valid(const iw_selection* sel, int32_t n)
{
	return n >= 0 && n < sel->size;
}

static void iw_selection_set(iw_selection* sel, int32_t n, bool value)
{
	if (!iw_selection_valid(sel, n) || iw_selection_contains(sel, n) == value) return;
	sel->flags[n] = (uint8_t)((sel->flags[n] & 2) | (value ? 1 : 0));
	if (value) ++sel->selected;
	else --sel->selected;
}

static void iw_selection_clear_all(iw_selection* sel)
{
	if (sel->size != 0) memset(sel->flags, 0, (size_t)sel->size);
	sel->selected = 0;
}

static void iw_selection_extend(iw_selection* sel, int32_t n, bool control)
{
	int32_t first = sel->anchor < n ? sel->anchor : n;
	int32_t last = sel->anchor > n ? sel->anchor : n;
	if (!control) iw_selection_clear_all(sel);
	for (int32_t i = first; i <= last; ++i) iw_selection_set(sel, i, true);
}

void iw_selection_reset(iw_selection* sel, iw_arena* a, int32_t count)
{
	iw_slice_u8 flags = {NULL, 0};
	sel->flags = NULL;
	sel->size = 0;
	if (count > 0)
	{
		flags = iw_arena_bytes(a, (size_t)count);
		if (flags.p != NULL)
		{
			sel->flags = flags.p;
			sel->size = count;
		}
	}
	sel->selected = 0;
	sel->focus = -1;
	sel->anchor = -1;
}

void iw_selection_click(iw_selection* sel, int32_t n, bool control, bool shift)
{
	if (!iw_selection_valid(sel, n)) return;
	if (shift)
	{
		if (sel->anchor < 0) sel->anchor = n;
		iw_selection_extend(sel, n, control);
	}
	else if (control)
	{
		iw_selection_set(sel, n, !iw_selection_contains(sel, n));
		sel->anchor = n;
	}
	else
	{
		iw_selection_select_only(sel, n);
		sel->anchor = n;
	}
	sel->focus = n;
}

void iw_selection_select_only(iw_selection* sel, int32_t n)
{
	iw_selection_clear_all(sel);
	iw_selection_set(sel, n, true);
	sel->focus = sel->anchor = iw_selection_valid(sel, n) ? n : -1;
}

void iw_selection_select_all(iw_selection* sel)
{
	if (sel->size != 0) memset(sel->flags, 1, (size_t)sel->size);
	sel->selected = sel->size;
	if (sel->size != 0 && sel->focus < 0) sel->focus = sel->anchor = 0;
}

void iw_selection_invert(iw_selection* sel)
{
	for (int32_t i = 0; i < sel->size; ++i) iw_selection_set(sel, i, !iw_selection_contains(sel, i));
}

void iw_selection_clear(iw_selection* sel)
{
	iw_selection_clear_all(sel);
	sel->focus = -1;
	sel->anchor = -1;
}

bool iw_selection_contains(const iw_selection* sel, int32_t n)
{
	return iw_selection_valid(sel, n) && (sel->flags[n] & 1) != 0;
}

void iw_selection_band_begin(iw_selection* sel)
{
	for (int32_t i = 0; i < sel->size; ++i)
		sel->flags[i] = iw_selection_contains(sel, i) ? 3 : 0;
}

void iw_selection_band_hit(iw_selection* sel, int32_t n, bool hit, UINT mods)
{
	if (!iw_selection_valid(sel, n)) return;
	const bool base = (sel->flags[n] & 2) != 0;
	iw_selection_set(sel, n, (mods & MK_SHIFT) != 0 ? base || hit : (mods & MK_CONTROL) != 0 ? base != hit : hit);
}

void iw_selection_band_end(iw_selection* sel, int32_t last_hit, bool cancel)
{
	for (int32_t i = 0; i < sel->size; ++i)
	{
		if (cancel) iw_selection_set(sel, i, (sel->flags[i] & 2) != 0);
		sel->flags[i] &= 1;
	}
	if (!cancel && sel->selected != 0 && iw_selection_valid(sel, last_hit))
		sel->anchor = sel->focus = last_hit;
}

int32_t iw_selection_list(const iw_selection* sel, int32_t* out, size_t cap)
{
	size_t written = 0;
	for (int32_t i = 0; i < sel->size && written < cap; ++i)
	{
		if (iw_selection_contains(sel, i)) out[written++] = i;
	}
	return (int32_t)written;
}
