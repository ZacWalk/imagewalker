/* ImageWalker 2.0, 2.2 and 2.3 in C: the key ladder (iw_keys.h). The steps and their order are the legacy's
   PreTranslateMessage; the notes on each step say where the legacy's behaviour is kept. */

#include "iw_keys.h"

#include "iw_app.h"
#include "iw_commands.h"
#include "iw_folder_pane.h"
#include "iw_menu.h"

#include "resource.h"

#include <wchar.h>
#include <windows.h>

/* A message the legacy's PreTranslateMessage considers: timers, paints and background erases pass untouched. */
static bool iw_keys_considered(UINT message)
{
	return message != WM_TIMER && message != WM_PAINT && message != WM_ERASEBKGND;
}

/* An edit control has the focus and the key is typed into it: every key but Escape. */
static bool iw_keys_edit_takes(const MSG* msg)
{
	if (msg->message != WM_KEYDOWN || msg->wParam == VK_ESCAPE) return false;
	wchar_t name[16];
	const HWND focus = GetFocus();
	return focus != NULL && GetClassNameW(focus, name, 16) > 0 && wcscmp(name, L"Edit") == 0;
}

static void iw_keys_send_command(uint32_t id)
{
	SendMessageW(app.ui.main, WM_COMMAND, (WPARAM)id, 0);
}

/* The views that take the Ctrl key's state: the frames restart their animation (the legacy ResetFrames). */
static void iw_keys_control_changed(void)
{
	for (int kind = 0; kind < IW_VIEW_COUNT; ++kind)
	{
		iw_view* view = iw_frame_view((iw_view_kind)kind);
		if (view != NULL && view->ops->control_key != NULL) view->ops->control_key(view);
	}
}

/* The steps that need neither a menu nor keyboard cues: the panel and the view first, then the keys of the mode. */
static bool iw_keys_no_menu(MSG* msg, bool control, bool shift)
{
	if (app.ui.side_filter.fn != NULL && app.ui.side_filter.fn(app.ui.side_filter.ctx, msg)) return true;

	iw_view* view = iw_frame_active_view();
	if (view != NULL && view->ops->pre_translate != NULL && view->ops->pre_translate(view, msg)) return true;

	const bool plain = !control && !shift;
	iw_view* normal = iw_frame_view(IW_VIEW_NORMAL);
	const HWND image = normal != NULL && normal->ops->image_window != NULL ? normal->ops->image_window(normal) : NULL;

	/* Alt+Enter saves in edit mode. */
	if (plain && msg->message == WM_SYSKEYDOWN && msg->wParam == VK_RETURN && iw_frame_mode() == IW_MODE_EDIT)
	{
		iw_keys_send_command(ID_EDIT_SAVE);
		return true;
	}

	/* Enter in the items modes or full screen: full screen goes to the next image; otherwise, with the image pane focused,
	   the focused item opens. */
	if (plain && msg->message == WM_KEYDOWN && msg->wParam == VK_RETURN &&
	    (iw_frame_items_mode() || iw_frame_full_screen()))
	{
		if (iw_frame_full_screen())
		{
			iw_keys_send_command(ID_IMAGE_NEXT);
			return true;
		}
		if (image != NULL && msg->hwnd == image && normal->ops->open_focus_item != NULL)
		{
			normal->ops->open_focus_item(normal);
			return true;
		}
	}

	/* Z toggles the scale and E opens edit mode, over the image pane, in the items modes and full screen. */
	if (plain && msg->message == WM_KEYDOWN && image != NULL && msg->hwnd == image &&
	    (iw_frame_items_mode() || iw_frame_full_screen()))
	{
		if (msg->wParam == 'Z')
		{
			iw_keys_send_command(ID_SCALE_TOGGLE);
			return true;
		}
		if (msg->wParam == 'E')
		{
			iw_keys_send_command(ID_VIEW_EDIT);
			return true;
		}
	}
	return false;
}

bool iw_keys_pre_translate(MSG* msg)
{
	if (msg == NULL) return false;

	/* The address bar's keys come first (the legacy CAddressBar::PreTranslateMessage). */
	if (app.ui.address_filter.fn != NULL && app.ui.address_filter.fn(app.ui.address_filter.ctx, msg)) return true;
	if (!iw_keys_considered(msg->message)) return false;

	const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
	const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

	/* Ctrl+F4: the Escape ladder, or else close the window. Not while a menu is open. */
	if (!iw_menu_active() && msg->message == WM_KEYDOWN && msg->wParam == VK_F4 && control && !shift)
	{
		if (!iw_frame_escape()) PostMessageW(app.ui.main, WM_CLOSE, 0, 0);
		return true;
	}

	/* A typed key goes to the edit control that has the focus. */
	if (iw_keys_edit_takes(msg)) return false;

	if (!iw_menu_active() && !iw_menu_cues() && msg->message == WM_KEYDOWN && !shift &&
	    GetFocus() == iw_folder_pane_window() &&
	    (msg->wParam == VK_SPACE ||
	     (msg->wParam == VK_ESCAPE && !control &&
	      (GetCapture() == iw_folder_pane_window() || iw_folder_has_selection(&app.folder)))))
		return false;

	if (!iw_menu_active() && !iw_menu_cues() && iw_keys_no_menu(msg, control, shift)) return true;

	if (msg->message == WM_KEYDOWN)
	{
		switch (msg->wParam)
		{
		case VK_CONTROL:
			if (!app.ui.control_down)
			{
				app.ui.control_down = true;
				iw_keys_control_changed();
			}
			break;

		case VK_ESCAPE:
			if (iw_frame_escape()) return true;
			break;
		}
	}

	if (msg->message == WM_KEYUP && msg->wParam == VK_CONTROL && app.ui.control_down)
	{
		app.ui.control_down = false;
		iw_keys_control_changed();
	}

	/* The menu bar's own keys: Alt and F10 show the cues, and a letter opens the title it marks. */
	if (iw_menu_key(msg->message, msg->wParam)) return true;

	HACCEL accel = iw_menu_accelerators();
	if (accel != NULL && TranslateAcceleratorW(app.ui.main, accel, msg)) return true;
	return false;
}
