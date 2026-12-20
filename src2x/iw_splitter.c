/* ImageWalker 2.0, 2.2 and 2.3 in C: the flat splitter bar (iw_splitter.h).

   The bar is a window of its own, with one block per instance (iw_mem_alloc at WM_NCCREATE, freed at WM_NCDESTROY). The
   drag follows WTL's CSplitterImpl: the bar takes capture and focus on a press, a full window drag moves the panes on every
   move, a ghost bar (XOR, drawn on the parent) is used otherwise and the position is committed at the end, Return commits,
   Escape restores the position the drag began at, and the arrows nudge the pointer 10 pixels. */

#include "iw_splitter.h"

#include "iw_app.h"
#include "iw_release.h"
#include "iw_style.h"
#include "iw_ui.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <windows.h>

/* The pointer moves this far per arrow key (the legacy's m_cxyStep). */
#define IW_SPLITTER_STEP 10

/* The idle bar of 2.3 is the window colour darkened by 8 (ViewSplitter.h); 2.2 paints the system face. */
#define IW_SPLITTER_DARKEN 8

typedef struct iw_splitter_block
{
	bool vertical;
	bool hot;        /* the pointer is over the bar */
	bool dragging;   /* the bar has capture */
	bool full_drag;  /* SPI_GETDRAGFULLWINDOWS when the drag began */
	int32_t offset;  /* the pointer's distance from the bar's start along the axis, when the drag began */
	int32_t start;   /* the bar's position in the parent when the drag began */
	int32_t current; /* where the bar is now */
	int32_t commit;  /* where the drag ends: the start until a release or Return, the Escape restores it */
	int32_t ghost;   /* the ghost's position on the parent, while a ghost drag is under way */
	HWND focus_save; /* the window that had focus before the drag, which gets it back */
} iw_splitter_block;

static bool iw_splitter_registered;

static iw_splitter_block* iw_splitter_block_of(HWND hwnd)
{
	return (iw_splitter_block*)(INT_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
}

int iw_splitter_bar_size(bool vertical)
{
	return iw_ui_metric(vertical ? SM_CXSIZEFRAME : SM_CYSIZEFRAME);
}

int32_t iw_splitter_proportion(int32_t bar_position, int32_t extent, int32_t bar)
{
	const int32_t room = extent - bar;
	if (room <= 0)
	{
		return 0;
	}
	const int32_t proportion = MulDiv(bar_position, IW_SPLITTER_MAX, room);
	/* GetProportionalPos answers the middle for a bar at 0, which the legacy writes to the ini as it is. */
	return proportion != 0 ? proportion : IW_SPLITTER_MAX / 2;
}

int32_t iw_splitter_bar_position(int32_t proportion, int32_t extent, int32_t bar)
{
	const int32_t room = extent - bar;
	return room <= 0 ? 0 : MulDiv(proportion, room, IW_SPLITTER_MAX);
}

/* The parent's client extent along the splitter's axis. */
static int32_t iw_splitter_extent(HWND parent, bool vertical)
{
	RECT client;
	GetClientRect(parent, &client);
	return vertical ? client.right - client.left : client.bottom - client.top;
}

/* The pointer along the axis, in the parent's client coordinates. */
static int32_t iw_splitter_pointer(HWND parent, bool vertical)
{
	POINT at;
	GetCursorPos(&at);
	ScreenToClient(parent, &at);
	return vertical ? at.x : at.y;
}

/* The bar's start along the axis, in the parent's client coordinates. */
static int32_t iw_splitter_bar_at(HWND hwnd, HWND parent, bool vertical)
{
	RECT bounds;
	GetWindowRect(hwnd, &bounds);
	POINT corner = {bounds.left, bounds.top};
	ScreenToClient(parent, &corner);
	return vertical ? corner.x : corner.y;
}

/* Draws the ghost bar on the parent: XOR, so the second call at the same place takes it away. */
static void iw_splitter_ghost(HWND parent, const iw_splitter_block* block, int32_t position)
{
	RECT client;
	GetClientRect(parent, &client);
	const int32_t bar = iw_splitter_bar_size(block->vertical);
	HDC dc = GetDC(parent);
	if (dc != NULL)
	{
		if (block->vertical)
		{
			PatBlt(dc, position, 0, bar, client.bottom - client.top, PATINVERT);
		}
		else
		{
			PatBlt(dc, 0, position, client.right - client.left, bar, PATINVERT);
		}
		ReleaseDC(parent, dc);
	}
}

/* Tells the parent where the bar is: the proportional position, and whether the drag has ended. */
static void iw_splitter_report(HWND hwnd, const iw_splitter_block* block, int32_t position, bool ended)
{
	HWND parent = GetParent(hwnd);
	if (parent == NULL)
	{
		return;
	}
	const int32_t extent = iw_splitter_extent(parent, block->vertical);
	const int32_t bar = iw_splitter_bar_size(block->vertical);
	const int32_t room = extent - bar;
	const int32_t proportion = room <= 0 ? 0 : MulDiv(position, IW_SPLITTER_MAX, room);
	SendMessageW(parent, IW_WM_SPLIT_DRAG, (WPARAM)proportion, ended ? 1 : 0);
}

static void iw_splitter_track_leave(HWND hwnd)
{
	TRACKMOUSEEVENT track = {sizeof track, TME_LEAVE, hwnd, 0};
	TrackMouseEvent(&track);
}

static void iw_splitter_begin(HWND hwnd, iw_splitter_block* block)
{
	HWND parent = GetParent(hwnd);
	if (parent == NULL)
	{
		return;
	}
	block->dragging = true;
	block->start = iw_splitter_bar_at(hwnd, parent, block->vertical);
	block->current = block->start;
	block->commit = block->start;
	block->offset = iw_splitter_pointer(parent, block->vertical) - block->start;
	BOOL full = FALSE;
	block->full_drag = SystemParametersInfoW(SPI_GETDRAGFULLWINDOWS, 0, &full, 0) && full != FALSE;
	SetCapture(hwnd);
	block->focus_save = SetFocus(hwnd);
	if (!block->full_drag)
	{
		block->ghost = block->start;
		iw_splitter_ghost(parent, block, block->ghost);
	}
}

static void iw_splitter_move(HWND hwnd, iw_splitter_block* block)
{
	HWND parent = GetParent(hwnd);
	if (parent == NULL)
	{
		return;
	}
	const int32_t extent = iw_splitter_extent(parent, block->vertical);
	const int32_t bar = iw_splitter_bar_size(block->vertical);
	int32_t position = iw_splitter_pointer(parent, block->vertical) - block->offset;
	if (position < 0)
	{
		position = 0;
	}
	if (position > extent - bar)
	{
		position = extent - bar < 0 ? 0 : extent - bar;
	}
	if (position == block->current)
	{
		return;
	}
	if (block->full_drag)
	{
		block->current = position;
		iw_splitter_report(hwnd, block, position, false);
	}
	else
	{
		iw_splitter_ghost(parent, block, block->ghost);
		block->ghost = position;
		iw_splitter_ghost(parent, block, position);
		block->current = position;
	}
}

static void iw_splitter_end(HWND hwnd, iw_splitter_block* block)
{
	HWND parent = GetParent(hwnd);
	if (!block->full_drag && parent != NULL)
	{
		iw_splitter_ghost(parent, block, block->ghost);
	}
	block->ghost = -1;
	block->dragging = false;
	block->current = block->commit;
	iw_splitter_report(hwnd, block, block->commit, true);
	if (block->focus_save != NULL)
	{
		SetFocus(block->focus_save);
		block->focus_save = NULL;
	}
	if (block->hot)
	{
		iw_splitter_track_leave(hwnd);
	}
}

/* An arrow key while the bar has capture: the pointer moves along the bar's axis, and the drag follows it. */
static void iw_splitter_nudge(HWND hwnd, iw_splitter_block* block, int32_t delta)
{
	HWND parent = GetParent(hwnd);
	if (parent == NULL)
	{
		return;
	}
	const int32_t extent = iw_splitter_extent(parent, block->vertical);
	const int32_t bar = iw_splitter_bar_size(block->vertical);
	int32_t target = block->current + delta;
	if (target < 0)
	{
		target = 0;
	}
	if (target > extent - bar)
	{
		target = extent - bar < 0 ? 0 : extent - bar;
	}
	POINT at;
	GetCursorPos(&at);
	if (block->vertical)
	{
		at.x += target - block->current;
	}
	else
	{
		at.y += target - block->current;
	}
	SetCursorPos(at.x, at.y);
}

static void iw_splitter_paint(HWND hwnd, const iw_splitter_block* block)
{
	PAINTSTRUCT paint;
	HDC dc = BeginPaint(hwnd, &paint);
	const iw_colours* colours = iw_style_colours();
	COLORREF colour = colours->face;
	if (block->hot || block->dragging)
	{
		colour = colours->highlight;
	}
	else if (app.rel != NULL && app.rel->chrome == IW_CHROME_BLACK_SKIN)
	{
		colour = iw_style_emphasize(colours->window, IW_SPLITTER_DARKEN);
	}
	RECT client;
	GetClientRect(hwnd, &client);
	FillRect(dc, &client, iw_style_brush(colour));
	EndPaint(hwnd, &paint);
}

static LRESULT CALLBACK iw_splitter_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_NCCREATE:
	{
		iw_splitter_block* block = (iw_splitter_block*)iw_mem_alloc(sizeof *block);
		if (block == NULL)
		{
			return FALSE;
		}
		block->vertical = true;
		block->ghost = -1;
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)block);
		return DefWindowProcW(hwnd, message, wparam, lparam);
	}

	case WM_NCDESTROY:
	{
		iw_splitter_block* block = iw_splitter_block_of(hwnd);
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
		iw_mem_free(block);
		return DefWindowProcW(hwnd, message, wparam, lparam);
	}

	case WM_ERASEBKGND: return 1;

	case WM_PAINT:
	{
		iw_splitter_block* block = iw_splitter_block_of(hwnd);
		if (block != NULL)
		{
			iw_splitter_paint(hwnd, block);
			return 0;
		}
		break;
	}

	case WM_SETCURSOR:
	{
		iw_splitter_block* block = iw_splitter_block_of(hwnd);
		if (block != NULL)
		{
			SetCursor(LoadCursorW(NULL, block->vertical ? IDC_SIZEWE : IDC_SIZENS));
			return TRUE;
		}
		break;
	}

	case WM_MOUSEMOVE:
	{
		iw_splitter_block* block = iw_splitter_block_of(hwnd);
		if (block == NULL)
		{
			break;
		}
		if (block->dragging)
		{
			iw_splitter_move(hwnd, block);
		}
		else if (!block->hot)
		{
			block->hot = true;
			InvalidateRect(hwnd, NULL, FALSE);
			iw_splitter_track_leave(hwnd);
		}
		return 0;
	}

	case WM_MOUSELEAVE:
	{
		iw_splitter_block* block = iw_splitter_block_of(hwnd);
		if (block != NULL && block->hot)
		{
			block->hot = false;
			InvalidateRect(hwnd, NULL, FALSE);
		}
		return 0;
	}

	case WM_LBUTTONDOWN:
	{
		iw_splitter_block* block = iw_splitter_block_of(hwnd);
		if (block != NULL && !block->dragging)
		{
			iw_splitter_begin(hwnd, block);
		}
		return 0;
	}

	case WM_LBUTTONUP:
	{
		iw_splitter_block* block = iw_splitter_block_of(hwnd);
		if (block != NULL && block->dragging)
		{
			block->commit = block->current;
			ReleaseCapture();
		}
		return 0;
	}

	case WM_CAPTURECHANGED:
	{
		iw_splitter_block* block = iw_splitter_block_of(hwnd);
		if (block != NULL && block->dragging)
		{
			iw_splitter_end(hwnd, block);
		}
		return 0;
	}

	case WM_KEYDOWN:
	{
		iw_splitter_block* block = iw_splitter_block_of(hwnd);
		if (block != NULL && block->dragging && GetCapture() == hwnd)
		{
			switch ((UINT)wparam)
			{
			case VK_RETURN:
				block->commit = block->current;
				ReleaseCapture();
				break;
			case VK_ESCAPE: ReleaseCapture(); break;
			case VK_LEFT:
			case VK_RIGHT:
				if (block->vertical)
				{
					iw_splitter_nudge(hwnd, block, wparam == VK_LEFT ? -IW_SPLITTER_STEP : IW_SPLITTER_STEP);
				}
				break;
			case VK_UP:
			case VK_DOWN:
				if (!block->vertical)
				{
					iw_splitter_nudge(hwnd, block, wparam == VK_UP ? -IW_SPLITTER_STEP : IW_SPLITTER_STEP);
				}
				break;
			default: break;
			}
			return 0;
		}
		break;
	}

	default: break;
	}

	return DefWindowProcW(hwnd, message, wparam, lparam);
}

bool iw_splitter_register(void)
{
	if (iw_splitter_registered)
	{
		return true;
	}
	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.lpfnWndProc = iw_splitter_proc;
	wc.hInstance = GetModuleHandleW(NULL);
	wc.lpszClassName = IW_CLASS_SPLITTER;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
	{
		return false;
	}
	iw_splitter_registered = true;
	return true;
}

HWND iw_splitter_create(HWND parent)
{
	if (parent == NULL || !iw_splitter_register())
	{
		return NULL;
	}
	return CreateWindowExW(0, IW_CLASS_SPLITTER, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent,
	                       NULL, GetModuleHandleW(NULL), NULL);
}

void iw_splitter_set_vertical(HWND splitter, bool vertical)
{
	iw_splitter_block* block = iw_splitter_block_of(splitter);
	if (block != NULL && block->vertical != vertical)
	{
		block->vertical = vertical;
		InvalidateRect(splitter, NULL, FALSE);
	}
}

bool iw_splitter_is_vertical(HWND splitter)
{
	const iw_splitter_block* block = iw_splitter_block_of(splitter);
	return block == NULL || block->vertical;
}

iw_status iw_splitter_attach(HWND frame)
{
	(void)frame;
	app.ui.splitter = iw_splitter_create(app.ui.content);
	return app.ui.splitter != NULL ? IW_OK : IW_FAILED;
}
