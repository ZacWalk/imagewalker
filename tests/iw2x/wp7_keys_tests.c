/* WP7 key checks: the key ladder (iw_keys_pre_translate) on a hidden frame. Every accelerator of the frame's table, sent as the
   key it names with the modifiers it names held down, must carry out the command the legacy's table gives it (the accel lines
   of the golden IW2X_GOLDEN_DIR/frame/menu-NN.txt). A probe view stands in for the release's normal view: it records the
   commands it is asked to carry out, so nothing runs, and it answers Escape as the case sets it. The ladder's own keys follow
   the legacy's PreTranslateMessage: Escape asks the view, Ctrl+F4 runs the Escape ladder instead of closing the window, and
   Enter, Z and E act only when the image pane has the focus. */

#include "wp7_fixture.h"

#include "iw_keys.h"

#include "resource.h"

#include <string.h>

#define WP7_PROBE_COMMANDS 64

/* The probe view. Its first member is the iw_view the frame drives, so an op's view is the probe itself. */
typedef struct wp7_probe
{
	iw_view view;
	HWND image;                            /* the image pane: the window Enter, Z and E are typed in */
	uint32_t commands[WP7_PROBE_COMMANDS]; /* the commands carried out, in order */
	size_t command_count;
	size_t escapes;     /* the Escape ladder asked the view */
	size_t focus_opens; /* Enter was passed to the view with the image pane focused */
	bool escape_answer; /* what the view answers when Escape is asked */
} wp7_probe;

static wp7_probe wp7_probe_state;

static wp7_probe* wp7_probe_of(iw_view* view)
{
	return (wp7_probe*)view;
}

static HWND wp7_activate(iw_view* view, HWND parent)
{
	wp7_probe* probe = wp7_probe_of(view);
	probe->image = CreateWindowExW(0, L"STATIC", L"", WS_CHILD, 0, 0, 0, 0, parent, NULL, app.ui.instance, NULL);
	return probe->image;
}

static void wp7_deactivate(iw_view* view)
{
	(void)view;
}

static bool wp7_can_show_toolbar(const iw_view* view, iw_chrome_item item)
{
	(void)view;
	return item == IW_CHROME_COMMAND_BAR || item == IW_CHROME_LOGO || item == IW_CHROME_TOOLBAR_MAIN;
}

static bool wp7_can_edit_images(const iw_view* view)
{
	(void)view;
	return true;
}

static bool wp7_query_leave(iw_view* view)
{
	(void)view;
	return true;
}

static bool wp7_escape(iw_view* view)
{
	wp7_probe* probe = wp7_probe_of(view);
	++probe->escapes;
	return probe->escape_answer;
}

static void wp7_on_timer(iw_view* view)
{
	(void)view;
}

static bool wp7_pre_translate(iw_view* view, MSG* msg)
{
	(void)view;
	(void)msg;
	return false;
}

static bool wp7_invoke(iw_view* view, uint32_t id)
{
	wp7_probe* probe = wp7_probe_of(view);
	if (probe->command_count < WP7_PROBE_COMMANDS) probe->commands[probe->command_count] = id;
	++probe->command_count;
	return true;
}

static bool wp7_command_state(iw_view* view, uint32_t id, bool* enabled, bool* checked)
{
	(void)view;
	(void)id;
	(void)enabled;
	(void)checked;
	return false;
}

static void wp7_on_options_changed(iw_view* view)
{
	(void)view;
}

static void wp7_on_new_image(iw_view* view, bool scroll_to_centre)
{
	(void)view;
	(void)scroll_to_centre;
}

static HWND wp7_image_window(const iw_view* view)
{
	return ((const wp7_probe*)view)->image;
}

static void wp7_after_copy(iw_view* view, bool move)
{
	(void)view;
	(void)move;
}

static iw_status wp7_selected_paths(iw_view* view, iw_arena* a, iw_wstring* out)
{
	(void)view;
	(void)a;
	*out = iw_wstring_make(NULL, 0);
	return IW_OK;
}

static void wp7_load_settings(iw_view* view)
{
	(void)view;
}

static void wp7_save_settings(iw_view* view)
{
	(void)view;
}

static void wp7_full_screen_changed(iw_view* view, bool full_screen)
{
	(void)view;
	(void)full_screen;
}

static void wp7_thumbnails_changed(iw_view* view)
{
	(void)view;
}

static void wp7_thumbnail_size_changed(iw_view* view)
{
	(void)view;
}

static void wp7_start_searching(iw_view* view)
{
	(void)view;
}

static void wp7_begin_fade(iw_view* view, int32_t steps)
{
	(void)view;
	(void)steps;
}

static bool wp7_save_new_image(iw_view* view, const iw_image* image)
{
	(void)view;
	(void)image;
	return false;
}

static void wp7_image_loaded(iw_view* view, iw_load_request* request)
{
	(void)view;
	(void)request;
}

static bool wp7_thumbnail_mode(const iw_view* view)
{
	(void)view;
	return false;
}

static void wp7_control_key(iw_view* view)
{
	(void)view;
}

static void wp7_open_focus_item(iw_view* view)
{
	++wp7_probe_of(view)->focus_opens;
}

static const iw_view_ops wp7_probe_ops = {
	.activate = wp7_activate,
	.deactivate = wp7_deactivate,
	.can_show_toolbar = wp7_can_show_toolbar,
	.can_edit_images = wp7_can_edit_images,
	.query_leave = wp7_query_leave,
	.escape = wp7_escape,
	.on_timer = wp7_on_timer,
	.pre_translate = wp7_pre_translate,
	.invoke = wp7_invoke,
	.command_state = wp7_command_state,
	.on_options_changed = wp7_on_options_changed,
	.on_new_image = wp7_on_new_image,
	.image_window = wp7_image_window,
	.after_copy = wp7_after_copy,
	.selected_paths = wp7_selected_paths,
	.load_settings = wp7_load_settings,
	.save_settings = wp7_save_settings,
	.full_screen_changed = wp7_full_screen_changed,
	.thumbnails_changed = wp7_thumbnails_changed,
	.thumbnail_size_changed = wp7_thumbnail_size_changed,
	.start_searching = wp7_start_searching,
	.begin_fade = wp7_begin_fade,
	.save_new_image = wp7_save_new_image,
	.image_loaded = wp7_image_loaded,
	.thumbnail_mode = wp7_thumbnail_mode,
	.control_key = wp7_control_key,
	.open_focus_item = wp7_open_focus_item,
};

/* Registers the probe as the normal view and opens the hidden frame. The frame's start-up attaches the release's real normal
   view and makes it active. A mode round trip cannot replace it, because that view's query_leave may veto the change (a
   save prompt for unsaved work), so the probe takes the active slot directly. */
static bool wp7_probe_open(void)
{
	wp7_probe_state.view.ops = &wp7_probe_ops;
	wp7_probe_state.image = NULL;
	wp7_probe_state.escape_answer = false;
	wp7_probe_state.command_count = 0;
	wp7_probe_state.escapes = 0;
	wp7_probe_state.focus_opens = 0;
	iw_ui_register_view(IW_VIEW_NORMAL, &wp7_probe_state.view);
	if (!wp7_frame_open()) return false;
	iw_ui_register_view(IW_VIEW_NORMAL, &wp7_probe_state.view);
	app.ui.active = &wp7_probe_state.view;
	wp7_activate(&wp7_probe_state.view, app.ui.content);
	return iw_frame_active_view() == &wp7_probe_state.view;
}

static void wp7_probe_close(void)
{
	iw_frame_destroy();
	iw_ui_register_view(IW_VIEW_NORMAL, NULL);
	wp7_probe_state.image = NULL;
}

static void wp7_probe_reset(void)
{
	wp7_probe_state.command_count = 0;
	wp7_probe_state.escapes = 0;
	wp7_probe_state.focus_opens = 0;
}

/* Sends one key message through the ladder, with the modifiers of an accelerator's flags held down. GetKeyState reads them
   from the thread's keyboard state, which is set for the send and cleared after it. */
static bool wp7_send_key(UINT message, WPARAM key, HWND target, uint32_t modifiers)
{
	BYTE state[256];
	MSG msg;
	bool handled;
	memset(state, 0, sizeof state);
	if ((modifiers & FCONTROL) != 0) state[VK_CONTROL] = 0x80;
	if ((modifiers & FSHIFT) != 0) state[VK_SHIFT] = 0x80;
	if ((modifiers & FALT) != 0) state[VK_MENU] = 0x80;
	SetKeyboardState(state);

	memset(&msg, 0, sizeof msg);
	msg.hwnd = target;
	msg.message = message;
	msg.wParam = key;
	msg.lParam = 1;
	handled = iw_keys_pre_translate(&msg);

	memset(state, 0, sizeof state);
	SetKeyboardState(state);
	return handled;
}

/* An accelerator line of the golden: "accel <index> <fVirt> <key> <command>", the flags and key in hexadecimal. */
static bool wp7_accel_line(wp6_text line, uint32_t* fvirt, uint32_t* key, uint32_t* command)
{
	wp6_text fields[5];
	uint64_t value = 0;
	if (wp6_split(line, ' ', fields, 5) != 5 || !wp6_text_is(fields[0], "accel")) return false;
	if (!wp7_hex(fields[2], fvirt) || !wp7_hex(fields[3], key) || !wp6_u64(fields[4], &value)) return false;
	*command = (uint32_t)value;
	return true;
}

static void wp7_keys_accelerators_carry_out_the_legacy_commands(iw_check_ctx* ctx)
{
	static char golden[WP7_GOLDEN_BYTES];
	size_t length = 0;
	size_t cursor = 0;
	size_t swept = 0;
	wp6_text line;

	if (!wp7_golden_read("menu", golden, sizeof golden, &length))
	{
		iw_test_fail(ctx, "menu golden could not be read from IW2X_GOLDEN_DIR/frame", __FILE__, __LINE__);
		return;
	}
	if (!wp7_probe_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		return;
	}
	while (wp6_next_line(golden, length, &cursor, &line))
	{
		uint32_t fvirt = 0;
		uint32_t key = 0;
		uint32_t command = 0;
		bool handled;
		if (!wp7_accel_line(line, &fvirt, &key, &command)) continue;

		wp7_probe_reset();
		handled = wp7_send_key((fvirt & FALT) != 0 ? WM_SYSKEYDOWN : WM_KEYDOWN, key, app.ui.main, fvirt);
		++swept;
		if (!handled || wp7_probe_state.command_count != 1 || wp7_probe_state.commands[0] != command)
		{
			char message[192];
			(void)snprintf(
				message, sizeof message,
				"accelerator %zu (key %x, flags %x): legacy command %u, the view was asked %zu times, first %u", swept,
				key, fvirt, command, wp7_probe_state.command_count, wp7_probe_state.commands[0]);
			iw_test_fail(ctx, message, __FILE__, __LINE__);
		}
	}
	IW_TEST_CHECK_EQ(ctx, swept, (size_t)46);
	wp7_probe_close();
}

static void wp7_keys_escape_is_asked_before_the_accelerators(iw_check_ctx* ctx)
{
	MSG pending;
	if (!wp7_probe_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		return;
	}

	wp7_probe_state.escape_answer = true;
	wp7_probe_reset();
	IW_TEST_CHECK(ctx, wp7_send_key(WM_KEYDOWN, VK_ESCAPE, app.ui.main, 0));
	IW_TEST_CHECK_EQ(ctx, wp7_probe_state.escapes, (size_t)1);
	IW_TEST_CHECK_EQ(ctx, wp7_probe_state.command_count, (size_t)0);

	wp7_probe_state.escape_answer = false;
	wp7_probe_reset();
	IW_TEST_CHECK(ctx, !wp7_send_key(WM_KEYDOWN, VK_ESCAPE, app.ui.main, 0));
	IW_TEST_CHECK_EQ(ctx, wp7_probe_state.escapes, (size_t)1);

	/* Ctrl+F4 is the Escape ladder's while the view answers; the window is not asked to close. */
	wp7_probe_state.escape_answer = true;
	wp7_probe_reset();
	IW_TEST_CHECK(ctx, wp7_send_key(WM_KEYDOWN, VK_F4, app.ui.main, FCONTROL));
	IW_TEST_CHECK_EQ(ctx, wp7_probe_state.escapes, (size_t)1);
	IW_TEST_CHECK(ctx, !PeekMessageW(&pending, app.ui.main, WM_CLOSE, WM_CLOSE, PM_REMOVE));
	wp7_probe_close();
}

static void wp7_keys_enter_and_z_and_e_follow_the_image_pane(iw_check_ctx* ctx)
{
	if (!wp7_probe_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		return;
	}

	/* Enter over the frame is not the image pane's key: nothing opens. */
	wp7_probe_reset();
	IW_TEST_CHECK(ctx, !wp7_send_key(WM_KEYDOWN, VK_RETURN, app.ui.main, 0));
	IW_TEST_CHECK_EQ(ctx, wp7_probe_state.focus_opens, (size_t)0);

	/* Over the image pane in the items modes: Enter opens the focused item, Z toggles the scale and E opens edit mode. */
	IW_TEST_CHECK(ctx, wp7_probe_state.image != NULL);
	wp7_probe_reset();
	IW_TEST_CHECK(ctx, wp7_send_key(WM_KEYDOWN, VK_RETURN, wp7_probe_state.image, 0));
	IW_TEST_CHECK_EQ(ctx, wp7_probe_state.focus_opens, (size_t)1);

	wp7_probe_reset();
	IW_TEST_CHECK(ctx, wp7_send_key(WM_KEYDOWN, 'Z', wp7_probe_state.image, 0));
	IW_TEST_CHECK(ctx, wp7_probe_state.command_count == 1 && wp7_probe_state.commands[0] == ID_SCALE_TOGGLE);

	wp7_probe_reset();
	IW_TEST_CHECK(ctx, wp7_send_key(WM_KEYDOWN, 'E', wp7_probe_state.image, 0));
	IW_TEST_CHECK(ctx, wp7_probe_state.command_count == 1 && wp7_probe_state.commands[0] == ID_VIEW_EDIT);
	wp7_probe_close();
}

static const iw_test_case iw2x_wp7_keys_cases[] = {
	{"AcceleratorKeysCarryOutTheLegacyCommands", wp7_keys_accelerators_carry_out_the_legacy_commands},
	{"EscapeIsAskedBeforeTheAcceleratorsAndCtrlF4DoesNotClose", wp7_keys_escape_is_asked_before_the_accelerators},
	{"EnterZAndEFollowTheImagePaneFocus", wp7_keys_enter_and_z_and_e_follow_the_image_pane},
};

const iw_test_suite iw2x_wp7_keys = IW_TEST_SUITE("keys", iw2x_wp7_keys_cases);
