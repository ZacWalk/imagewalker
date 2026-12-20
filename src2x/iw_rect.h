/* ImageWalker 2.0, 2.2 and 2.3 in C: rectangles of the window system, as the legacy's geometry rules have them.

   A rectangle's extents are never negative: an intersection that does not exist is empty, and its extents are zero. These
   are static inline helpers over RECT, so every package shares one rule. */

#ifndef IW_RECT_H
#define IW_RECT_H

#include <stdbool.h>

#include <windows.h>

/* A rectangle with no area: its right edge is not past its left, or its bottom not past its top. */
static inline bool iw_rect_is_empty(RECT r)
{
	return r.right <= r.left || r.bottom <= r.top;
}

/* The area both rectangles share, written to out. Returns false, with out empty, when they share none. Edges that only
   touch share no area. */
static inline bool iw_rect_intersect(RECT* out, RECT a, RECT b)
{
	RECT r;
	r.left = a.left > b.left ? a.left : b.left;
	r.top = a.top > b.top ? a.top : b.top;
	r.right = a.right < b.right ? a.right : b.right;
	r.bottom = a.bottom < b.bottom ? a.bottom : b.bottom;
	if (r.right < r.left) r.right = r.left;
	if (r.bottom < r.top) r.bottom = r.top;
	*out = r;
	return !iw_rect_is_empty(r);
}

#endif
