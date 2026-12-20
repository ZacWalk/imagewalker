/* The startup splash: the picture centred on the work area of the owner's monitor, closed by its own timer. */

#include "iw_app.h"
#include "resource.h"

enum
{
	kSplashTimer = 1,
	kSplashMilliseconds = 3000,
};

static LRESULT CALLBACK splash_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_NCDESTROY: iw_app.splash.hwnd = NULL; break;
	case WM_PAINT:
	{
		PAINTSTRUCT paint;
		const HDC dc = BeginPaint(window, &paint);
		RECT clip = {0, 0, 0, 0};
		GetClipBox(dc, &clip);
		if (!IsRectEmpty(&clip)) iw_dib_draw(&iw_app.splash.dib, dc, (POINT){clip.left, clip.top}, clip);
		EndPaint(window, &paint);
		return 0;
	}
	case WM_TIMER:
		if (wparam != kSplashTimer) break;
		KillTimer(window, kSplashTimer);
		DestroyWindow(window);
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

bool iw_splash_show(iw_splash_state* splash, HWND owner)
{
	if (!iw_dib_load_resource(&splash->dib, IDR_SPLASH, (SIZE){0, 0})) return false;

	MONITORINFO monitor = {sizeof monitor};
	if (!GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
	const RECT work = monitor.rcWork;
	const int32_t width = (int32_t)iw_dib_width(&splash->dib);
	const int32_t height = (int32_t)iw_dib_height(&splash->dib);
	const int32_t left = work.left + ((work.right - work.left) - width) / 2;
	const int32_t top = work.top + ((work.bottom - work.top) - height) / 2;

	/* The class name is kept for the life of the process: the window class refers to it. */
	const iw_wslice class_name = iw_text_wide_arena(&iw_app.forever, IW_STR("IWSplash"));
	const HINSTANCE module = GetModuleHandleW(NULL);
	WNDCLASSEXW klass = {0};
	klass.cbSize = sizeof klass;
	klass.lpfnWndProc = splash_proc;
	klass.hInstance = module;
	klass.hCursor = LoadCursorW(NULL, IDC_ARROW);
	klass.lpszClassName = class_name.p;
	if (!RegisterClassExW(&klass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

	const HWND window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, class_name.p, NULL, WS_VISIBLE | WS_POPUP,
	                                    left, top, width, height, owner, NULL, module, NULL);
	if (window == NULL) return false;
	splash->hwnd = window;
	if (SetTimer(window, kSplashTimer, kSplashMilliseconds, NULL) == 0)
	{
		DestroyWindow(window);
		return false;
	}
	UpdateWindow(window);
	return true;
}
