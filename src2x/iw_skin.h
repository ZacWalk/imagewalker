/* ImageWalker 2.0, 2.2 and 2.3 in C: the 2.3 skin (iw_skin.c): the skinned caption and borders of the frame, the dark palette
   of the panes, and the drawing helpers the skinned bars and menus share (ViewSkin.h and ViewSkin.cpp). In 2.0 and 2.2 only the
   gradient and the helpers are used. */

#ifndef IW_SKIN_H
#define IW_SKIN_H

#include "iw_base.h"
#include "iw_sys.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>
#include <commctrl.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* IW::Skin::DrawGradient: a vertical gradient over rect, from top at its upper edge to bottom at its lower edge. */
void iw_skin_draw_gradient(HDC dc, const RECT* rect, COLORREF top, COLORREF bottom);
/* IW::Skin::DrawButton: draws a 2.3 skinned toolbar button on CDDS_ITEMPREPAINT. */
void iw_skin_draw_button(NMTBCUSTOMDRAW* draw, HIMAGELIST images, int32_t fallback_cx, int32_t fallback_cy,
                         bool draw_arrows);
/* The 2.3 chrome entry (iw_release_ops.h): skins the frame's caption and borders. 2.0 and 2.2 do not use it. */
iw_status iw_skin_attach(HWND frame);

#ifdef __cplusplus
}
#endif

#endif
