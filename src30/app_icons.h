// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: the code points of the Fluent UI System Icons font ImageWalker 3.0 embeds, as the C++ Icons.h named them:
// icon_index::NAME became IW3_ICON_NAME.

#ifndef IW3_APP_ICONS_H
#define IW3_APP_ICONS_H

typedef enum iw3_icon
{
	IW3_ICON_NONE = 0,
	IW3_ICON_MENU = 0xEB58,                 // line_horizontal_3
	IW3_ICON_BACK = 0xE115,                 // arrow_left
	IW3_ICON_FORWARD = 0xE141,              // arrow_right
	IW3_ICON_PARENT = 0xE1A7,               // arrow_up
	IW3_ICON_REFRESH = 0xE0BF,              // arrow_clockwise
	IW3_ICON_FOLDER = 0xE8EB,               // folder
	IW3_ICON_FOLDER_OPEN = 0xE90B,          // folder_open
	IW3_ICON_OPEN_FOLDER = 0xECF6,          // open_folder
	IW3_ICON_FOLDER_TREE = 0xED28,          // panel_left
	IW3_ICON_DETAILS = 0xE07F,              // apps_list_detail
	IW3_ICON_THUMBNAILS = 0xE9C1,           // grid
	IW3_ICON_MATRIX = 0xE9C3,               // grid_dots
	IW3_ICON_FULLSCREEN = 0xE951,           // full_screen_maximize
	IW3_ICON_FULLSCREEN_EXIT = 0xE953,      // full_screen_minimize
	IW3_ICON_FIT = 0xE0F7,                  // arrow_fit
	IW3_ICON_ACTUAL_SIZE = 0xEF19,          // ratio_one_to_one
	IW3_ICON_ZOOM_IN = 0xF60F,              // zoom_in
	IW3_ICON_ZOOM_OUT = 0xF611,             // zoom_out
	IW3_ICON_SORT = 0xE14F,                 // arrow_sort
	IW3_ICON_FILTER = 0xE8A7,               // filter
	IW3_ICON_PHOTO = 0xEA52,                // image
	IW3_ICON_PHOTOS = 0xEA6A,               // image_multiple
	IW3_ICON_VIDEO = 0xF4FB,                // video
	IW3_ICON_AUDIO = 0xF0E9,                // sound_wave_circle
	IW3_ICON_DOCUMENT = 0xE6E9,             // document
	IW3_ICON_SETTINGS = 0xF00F,             // settings
	IW3_ICON_TOOLS = 0xF5FF,                // wrench_screwdriver
	IW3_ICON_HELP = 0xEF07,                 // question_circle
	IW3_ICON_INFO = 0xEA88,                 // info
	IW3_ICON_THEME = 0xE619,                // dark_theme
	IW3_ICON_CONVERT = 0xE16F,              // arrow_swap
	IW3_ICON_RENAME = 0xEF5D,               // rename
	IW3_ICON_EDIT = 0xEA66,                 // image_edit
	IW3_ICON_COPY = 0xE5D7,                 // copy
	IW3_ICON_CUT = 0xE617,                  // cut
	IW3_ICON_PASTE = 0xE4F2,                // clipboard_paste
	IW3_ICON_DEL = 0xE66D,                  // delete
	IW3_ICON_UNDO = 0xE1A5,                 // arrow_undo
	IW3_ICON_REDO = 0xE131,                 // arrow_redo
	IW3_ICON_SAVE = 0xEF99,                 // save
	IW3_ICON_SAVE_COPY = 0xEF9D,            // save_copy
	IW3_ICON_ROTATE_CLOCKWISE = 0xE143,     // arrow_rotate_clockwise
	IW3_ICON_ROTATE_ANTICLOCKWISE = 0xE145, // arrow_rotate_counterclockwise
	IW3_ICON_CROP = 0xE5E9,                 // crop
	IW3_ICON_COLOR = 0xE566,                // color
	IW3_ICON_COMPARE = 0xEAA1,              // item_compare
	IW3_ICON_PREVIEW = 0xE883,              // eye
	IW3_ICON_STRAIGHTEN = 0xF55F,           // wand
	IW3_ICON_RESET = 0xE13F,                // arrow_reset
	IW3_ICON_DETECT = 0xEFB7,               // scan_object
	IW3_ICON_CORNERS = 0xF0C5,              // slide_size
	IW3_ICON_PLAY = 0xEE8D,                 // play
	IW3_ICON_PAUSE = 0xED5B,                // pause
	IW3_ICON_STOP = 0xF189,                 // stop
	IW3_ICON_MUTE = 0xF113,                 // speaker_mute
	IW3_ICON_VOLUME = 0xF109,               // speaker_2
	IW3_ICON_VOLUME_LOW = 0xF107,           // speaker_1
	IW3_ICON_VOLUME_LOWEST = 0xF105,        // speaker_0
	IW3_ICON_REPEAT_ALL = 0xE135,           // arrow_repeat_all
	IW3_ICON_REPEAT_ONE = 0xE133,           // arrow_repeat_1
	IW3_ICON_REPEAT_NONE = 0xE137,          // arrow_repeat_all_off
	IW3_ICON_NEXT_ITEM = 0xEA5C,            // image_arrow_forward
	IW3_ICON_MEDIA_OPTIONS = 0xECFA,        // options
	IW3_ICON_TRIM = 0xF121,                 // split_vertical
	IW3_ICON_ANALYZE = 0xEFD7,              // search
	IW3_ICON_RUN = 0xE460,                  // checkmark
	IW3_ICON_CANCEL = 0xE6D3,               // dismiss
	IW3_ICON_CLOSE = 0xE6D3,                // dismiss
	IW3_ICON_CHECK = 0xE460,                // checkmark
	IW3_ICON_MINIMIZE = 0xEB4E,             // line_horizontal_1
	IW3_ICON_MAXIMIZE = 0xEC2A,             // maximize
	IW3_ICON_RESTORE = 0xF149,              // square_multiple
	IW3_ICON_EXPAND = 0xE117,               // arrow_maximize
	IW3_ICON_CHECKBOX_OFF = 0xE45C,         // checkbox_unchecked
	IW3_ICON_CHECKBOX_ON = 0xE453,          // checkbox_checked (filled)
	IW3_ICON_RADIO_OFF = 0xE494,            // circle
	IW3_ICON_RADIO_ON = 0xEF12,             // radio_button (filled)
	IW3_ICON_CHEVRON_RIGHT = 0xE48E,        // chevron_right
	IW3_ICON_CHEVRON_DOWN = 0xE488,         // chevron_down
	IW3_ICON_MORE = 0xEC72,                 // more_horizontal
	IW3_ICON_COPY_TO_FOLDER = 0xE5DB,       // copy_arrow_right
	IW3_ICON_MOVE_TO_FOLDER = 0xE919,       // folder_swap
	IW3_ICON_OPEN_WITH = 0xECF4,            // open
	IW3_ICON_APP = 0xE06D,                  // app_generic
	IW3_ICON_PIN = 0xEE75,                  // pin
	IW3_ICON_HARD_DRIVE = 0xE9EF,           // hard_drive
	IW3_ICON_ERROR = 0xE877,                // error_circle
	IW3_ICON_TOOLBOX = 0xF48D,              // toolbox
	IW3_ICON_EXIT = 0xF08D,                 // sign_out
	IW3_ICON_GUIDE = 0xE25A,                // book_open
	IW3_ICON_THEME_SYSTEM = 0xE685,         // desktop
	IW3_ICON_THEME_LIGHT = 0xF597,          // weather_sunny
	IW3_ICON_THEME_DARK = 0xF57D,           // weather_moon
	IW3_ICON_MODE_BAR = 0xED39,             // panel_left_text
	IW3_ICON_FILMSTRIP = 0xE89D,            // filmstrip
	IW3_ICON_SELECT_ALL = 0xEFED,           // select_all_on
	IW3_ICON_SLIDESHOW = 0xF0BD,            // slide_play
	IW3_ICON_OPTIONS = 0xF5F1,              // window_settings
	IW3_ICON_OTHER_SCREEN = 0xE68B,         // desktop_arrow_right
	IW3_ICON_MUSIC = 0xEC90,                // music_note_2
	IW3_ICON_DOWNLOAD = 0xE0DD,             // arrow_download
	IW3_ICON_DESKTOP = 0xE685,              // desktop
	IW3_ICON_CAMERA = 0xE3C2,               // camera
	IW3_ICON_LOCATION = 0xEB8C,             // location
	IW3_ICON_TIME = 0xE508,                 // clock
	IW3_ICON_CALENDAR = 0xE32E,             // calendar_ltr
	IW3_ICON_STAR = 0xF15D,                 // star
	IW3_ICON_STAR_FILLED = 0xF15C,          // star (filled)
	IW3_ICON_TAG = 0xF283,                  // tag
	IW3_ICON_PEOPLE = 0xED75,               // people
	IW3_ICON_DIMENSIONS = 0xEF93,           // ruler
	IW3_ICON_STREAMS = 0xECFA,              // options
	IW3_ICON_SELECTION = 0xEADD,            // layer_diagonal
	IW3_ICON_ADD = 0xE00D,                  // add
	IW3_ICON_BACK_IMAGE = 0xEA58,           // image_arrow_back
	IW3_ICON_NEXT_IMAGE = 0xEA5C,           // image_arrow_forward
	IW3_ICON_LIGHTBULB = 0xEB3A,            // lightbulb
	IW3_ICON_SCAN_TEXT = 0xEFBD,            // scan_text
	IW3_ICON_HEADPHONES = 0xE9FF,           // headphones
	IW3_ICON_SMALL_LEFT = 0xE3DB,           // caret_left
	IW3_ICON_SMALL_RIGHT = 0xE3DD,          // caret_right
	IW3_ICON_ORIENTATION = 0xED02,          // orientation
	IW3_ICON_RETRO = 0xE967,                // games
	IW3_ICON_DISK = 0xF18B,                 // storage
	IW3_ICON_PERSON = 0xEDB3,               // person
	IW3_ICON_LINK = 0xEB68,                 // link
	IW3_ICON_REPAIR = 0xF5FD,               // wrench
	IW3_ICON_COPYRIGHT = 0xA9,
} iw3_icon;

#endif
