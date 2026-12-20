/* ImageWalker 2.0, 2.2 and 2.3 in C: the settings, one struct, read at start-up and written at exit.

   The file is <exe stem>.ini beside the executable. Its keys, sections and defaults are the legacy releases' Settings.cpp,
   which this module ports line for line, including the order its writes come in: the order fixes the layout of a new file,
   and the layout is compared with the legacy's. A release reads and writes its own keys: the 2.3 keys (Mood, BlackBackground,
   BlackSkin and ShowDescription) are read and written only when the release's data says so, and the 2.0 and 2.2 key
   DescriptionSplitterPos only there. Keys a release does not use are neither read nor deleted.

   The strings of the settings are copies in settings->strings, an arena that each load replaces whole. The favourites
   (Settings\CopyToList) are held here, in the legacy's place in the file, so the navigation package edits this list.

   Layout of the file:
    [Settings]                  SplitterPos 2500, ViewMode 0, DefaultFolder "", WindowRect (hex WINDOWPLACEMENT)
    [Settings\Defaults]         the values of iw_defaults_settings
    [Settings\Codec]            Quality 75, Progressive 0, Optimize 0
    [Settings\Search]           the values of iw_search_settings
    [Settings\Rename]           Position 0, Template "File####"
    [Settings\Tags]             Tags ""
    [Settings\Normal]           SplitterPos 5000, Scale "Fit", FolderView 0, ThumbSize 0 (2.0 and 2.2: DescriptionSplitterPos)
    [Settings\Edit]             SplitterPos 7500
    [Settings\PrintOptions]     SplitterPos 7500 and the values of iw_print_settings
    [Settings\CopyToList]       Count, Item 0 ... Item N-1
    [ConvertTool], [ResizeTool], [JpegTool], [ContactSheetTool], [ContactSheetTool\Options]   see below */

#ifndef IW_SETTINGS_H
#define IW_SETTINGS_H

#include "iw_base.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* A list of numbers, stored as the legacy's CArrayDWORD: "11-1-18-". Its arrays live in settings->strings. */
typedef struct iw_dword_list
{
	uint32_t* p;
	size_t count;
} iw_dword_list;

/* A list of strings, such as the favourites. Its array and strings live in settings->strings. */
typedef struct iw_wstring_list
{
	iw_wstring* p;
	size_t count;
} iw_wstring_list;

/* Stored as Settings\Codec, and as Quality, Progressive and Optimize in each tool that writes JPEG. */
typedef struct iw_codec_settings
{
	int32_t quality; /* 75 by default, read clamped to 1 to 100 */
	bool progressive;
	bool optimize;
} iw_codec_settings;

/* Settings\Defaults: the values that apply everywhere. */
typedef struct iw_defaults_settings
{
	uint32_t description_page;           /* DescriptionPage 0 */
	int32_t columns;                     /* Columns 3 */
	int32_t rows;                        /* Rows 3 */
	int32_t thumb_cx;                    /* ThumbCX 200 */
	int32_t thumb_cy;                    /* ThumbCY 200 */
	bool use_effects;                    /* UseEffects 1: fades between images */
	bool show_descriptions;              /* ShowDescriptions 1 */
	bool zoom_thumbnails;                /* ZoomThumbnails 1: the hover enlargement */
	bool exif_auto_rotate;               /* ExifAutoRotate 1 */
	bool double_click_shows_full_screen; /* DoubleClickShowsFullScreen 1 */
	bool tool_tips;                      /* ToolTips 1 */
	bool hidden;                         /* Hidden 0: show hidden items */
	bool markers;                        /* Markers 1 */
	bool short_dates;                    /* ShortDates 1 */
	bool walk_folders;                   /* WalkFolders 1 */
	iw_dword_list view_annotations;      /* ViewAnnotations "0-" */
	iw_dword_list view_columns;          /* ViewColumns "0-1-2-3-" */
	int32_t resolution;                  /* Resolution 0: pixels per inch (0) or per centimetre (1) */
	uint32_t x_pels_per_meter;           /* XPelsPerMeter 2834 */
	uint32_t y_pels_per_meter;           /* YPelsPerMeter 2834 */
	int32_t image_detail_level;          /* ImageDetailLevel 1, read clamped to 0 to 2 */
	iw_wstring capture;                  /* Capture "JPG": the loader the New Image command writes */
	/* 2.3 only, see the note above */
	int32_t mood;          /* Mood 0: the palette's position, 0 to 255 */
	bool show_description; /* ShowDescription 1 */
	bool black_background; /* BlackBackground 1 */
	bool black_skin;       /* BlackSkin 1 */
} iw_defaults_settings;

typedef struct iw_search_settings
{
	iw_wstring text;        /* Text "" */
	bool only_show_images;  /* OnlyShowImages 0 */
	bool size;              /* Size 0: the size criterion is on */
	bool date_modified;     /* DateModified 0 */
	bool date_taken;        /* DateTaken 0 */
	int32_t size_option;    /* SizeOption 0: at least, 1: at most */
	int32_t size_kb;        /* SizeKB 100 */
	int32_t number_of_days; /* NumberOfDays 30 */
	int32_t month;          /* Month 0: any month, else 1 to 12 */
	int32_t year;           /* Year 0: the index in the year list, not the year */
} iw_search_settings;

typedef struct iw_rename_settings
{
	int32_t position;         /* Position 0: where the batch counter starts */
	iw_wstring name_template; /* Template "File####" */
} iw_rename_settings;

/* Settings\PrintOptions, and ContactSheetTool\Options. The margin is RECT-shaped thousandths of an inch, 1000 a side. */
typedef struct iw_print_settings
{
	bool center;               /* Center 1 */
	bool landscape;            /* PrintLandscape 0 */
	bool one_per_page;         /* PrintOnePerPage 0 */
	bool selected;             /* PrintSelected 0 */
	bool shadow;               /* Shadow 1 */
	bool frame;                /* Frame 1 */
	bool show_footer;          /* ShowFooter 1 */
	bool show_header;          /* ShowHeader 1 */
	bool show_page_numbers;    /* ShowPageNumbers 1 */
	bool word_wrap;            /* WordWrap 1 */
	int32_t rotate_best;       /* PrintRotateBest 0: 0 none, 1 left, 2 right */
	int32_t columns;           /* Columns 3 */
	int32_t rows;              /* Rows 3 */
	iw_wstring header;         /* Header: "Images" */
	iw_wstring footer;         /* Footer: "www.ImageWalker.com" */
	uint32_t background;       /* ColorBackGround 16777215 (white) */
	RECT margin;               /* PrintMargin: a 16-byte blob, read only when its stored length is 16 */
	iw_dword_list annotations; /* Annotations "11-1-18-" */
} iw_print_settings;

/* The part every tool shares: Recurse, Overwrite, Folder and FolderOut. */
typedef struct iw_tool_target
{
	bool recurse;          /* Recurse 0 */
	bool overwrite;        /* Overwrite 0 */
	bool folder;           /* Folder 1: write to FolderOut rather than beside the source */
	iw_wstring folder_out; /* FolderOut "" */
} iw_tool_target;

/* [ConvertTool] */
typedef struct iw_convert_tool
{
	iw_tool_target target;
	iw_wstring loader;       /* Loader "JPG" */
	iw_codec_settings codec; /* Quality, Progressive and Optimize in the same section */
} iw_convert_tool;

/* [ResizeTool] */
typedef struct iw_resize_tool
{
	iw_tool_target target;
	int32_t width;             /* Width 640 */
	int32_t height;            /* Height 480 */
	bool keep_aspect;          /* KeepAspect 1 */
	bool scale_down;           /* ScaleDown 0 */
	int32_t filter;            /* Filter 0: 0 optimised, 1 to 16 the filter list */
	int32_t type;              /* Type 0: pixels, 1 inches, 2 centimetres */
	uint32_t x_pels_per_meter; /* XPelsPerMeter 2834 */
	uint32_t y_pels_per_meter; /* YPelsPerMeter 2834 */
} iw_resize_tool;

/* [JpegTool]: the lossless transform flags */
typedef struct iw_jpeg_tool
{
	iw_tool_target target;
	bool mirror_lr;   /* MirrorLR 0 */
	bool mirror_tb;   /* MirrorTB 0 */
	bool rotate_90;   /* Rotate90 0 */
	bool rotate_180;  /* Rotate180 0 */
	bool rotate_270;  /* Rotate270 0 */
	bool grey_scale;  /* GreyScale 0 */
	bool drop_edge;   /* DropEdge 0 */
	bool optimize;    /* Optimize 0 */
	bool progressive; /* Progressive 0 */
} iw_jpeg_tool;

/* [ContactSheetTool] and [ContactSheetTool\Options] */
typedef struct iw_contact_tool
{
	iw_tool_target target;
	int32_t position;         /* Position 0 */
	iw_wstring template_text; /* Template "" */
	iw_wstring loader;        /* Loader "JPG" */
	iw_codec_settings codec;  /* Quality, Progressive and Optimize in the same section */
	iw_print_settings print;  /* the Options subsection */
} iw_contact_tool;

typedef struct iw_settings
{
	/* [Settings] */
	int32_t splitter_pos;      /* SplitterPos 2500; 0 and 10000 and above read as the default */
	int32_t view_mode;         /* ViewMode 0 */
	iw_wstring default_folder; /* DefaultFolder "" */
	WINDOWPLACEMENT placement; /* WindowRect: zeroed unless the stored blob has the structure's length */

	iw_defaults_settings defaults; /* [Settings\Defaults] */
	iw_codec_settings codec;       /* [Settings\Codec] */
	iw_search_settings search;     /* [Settings\Search] */
	iw_rename_settings rename;     /* [Settings\Rename] */
	iw_wstring tags;               /* [Settings\Tags] Tags "" */

	/* [Settings\Normal] */
	int32_t normal_splitter_pos;      /* SplitterPos 5000 */
	iw_wstring scale;                 /* Scale "Fit", the string table's IDS_FIT */
	int32_t folder_view;              /* FolderView 0 */
	int32_t thumbnail_size;           /* ThumbSize 0: the largest, else the thumbnail's edge in pixels */
	int32_t description_splitter_pos; /* DescriptionSplitterPos 7500: metadata splitter */

	int32_t edit_splitter_pos; /* [Settings\Edit] SplitterPos 7500 */

	iw_print_settings print;    /* [Settings\PrintOptions] */
	int32_t print_splitter_pos; /* [Settings\PrintOptions] SplitterPos 7500 */

	iw_wstring_list favourites; /* [Settings\CopyToList] Count, Item N: read until the first missing item */

	iw_convert_tool convert_tool;
	iw_resize_tool resize_tool;
	iw_jpeg_tool jpeg_tool;
	iw_contact_tool contact_sheet_tool;

	iw_arena strings; /* owns every string and list above; replaced whole on each load */
	iw_wstring path;  /* the settings file: <exe stem>.ini beside the executable */
} iw_settings;

/* Loads every value above, with its default when absent, from path, into settings. The strings come from
   settings->strings. */
void iw_settings_load(iw_settings* settings, iw_wstring path);
/* Writes every value above to settings->path, in the legacy's order. */
void iw_settings_save(const iw_settings* settings);

#ifdef __cplusplus
}
#endif

#endif
