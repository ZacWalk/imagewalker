/* ImageWalker 2.0, 2.2 and 2.3 in C: the metadata an image carries, as the General page and the metadata lists present it.

   The legacy's ImageMetaData, MetadataIPTC, MetadataXMP and MetadataExif (Legacy.h's Metadata sections) read the blocks an
   image keeps (iw_image.metadata, by the kinds iw_codec.h names) through libfiles. The values here are copies in the arena
   the caller gives, and nothing is kept between calls. The implementation is iw_meta.c. */

#ifndef IW_META_H
#define IW_META_H

#include "iw_base.h"
#include "iw_codec.h"
#include "iw_image.h"
#include "iw_sys.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The General page's values. Each comes from XMP when it has one and from IPTC otherwise, as the legacy's ImageMetaData does
   (title: photoshop:Headline or 2:105; tags: dc:subject or 2:25; description: dc:description or 2:120; byline: dc:creator or
   2:80; copyright: dc:rights or 2:116; sub-category: photoshop:SupplementalCategory or 2:20; object name: dc:title or 2:5).
   Text is copied into the arena; empty when neither source has it. */
typedef struct iw_meta_general
{
	iw_wstring title;
	iw_wstring tags;
	iw_wstring description;
	iw_wstring byline;
	iw_wstring copyright;
	iw_wstring sub_category;
	iw_wstring object_name;
} iw_meta_general;

/* Reads the General values of image into out. The text is copied into arena. */
iw_status iw_meta_read_general(const iw_image* image, iw_arena* arena, iw_meta_general* out, iw_error* error);

/* The Details page's values: the legacy's ImageMetaData getters for these fields, each from its XMP property when the packet
   holds a value and from its IPTC dataset otherwise, as the legacy's Get functions read them. Repeated IPTC datasets and XMP
   arrays are joined with "; ", as the legacy joins them. Text is copied into the arena; empty when neither source has it. */
typedef struct iw_meta_details
{
	iw_wstring caption_writer;         /* photoshop:CaptionWriter, else IPTC 2:122 */
	iw_wstring special_instructions;   /* photoshop:Instructions, else 2:40 */
	iw_wstring byline;                 /* dc:creator, else 2:80 */
	iw_wstring byline_title;           /* photoshop:AuthorsPosition, else 2:85 */
	iw_wstring credit;                 /* photoshop:Credit, else 2:110 */
	iw_wstring source;                 /* photoshop:Source, else 2:115 */
	iw_wstring copyright;              /* dc:rights, else 2:116 */
	iw_wstring category;               /* photoshop:Category, else 2:15 */
	iw_wstring sub_category;           /* photoshop:SupplementalCategory, else 2:20 */
	iw_wstring object_name;            /* dc:title, else 2:5 */
	iw_wstring date_created;           /* photoshop:DateCreated, else 2:55 */
	iw_wstring city;                   /* photoshop:City, else 2:90 */
	iw_wstring province_or_state;      /* photoshop:State, else 2:95 */
	iw_wstring country_name;           /* photoshop:Country, else 2:101 */
	iw_wstring transmission_reference; /* photoshop:TransmissionReference, else 2:103 */
} iw_meta_details;

/* Reads the Details values of image into out. The text is copied into arena. */
iw_status iw_meta_read_details(const iw_image* image, iw_arena* arena, iw_meta_details* out, iw_error* error);

/* The camera values the print annotations show: the legacy's CameraSettings as its loader reads them from the image's EXIF
   block (Exif::Parse), with the size and depth the loader sets. Each rational is converted as the legacy converts it, so the
   values are the ones its Format functions print from. A value whose has_ flag is false is absent, and the legacy prints
   nothing for it. The values are not formatted. The legacy prints them as:
     aperture       "f/%.01f" of f_number
     ISO speed      "%u" of iso_speed
     white balance  "%u" of white_balance (no reader sets it, so it is never present)
     exposure time  under one second "1/%d s" of ceil(1 / exposure_time) in float, else "%d s" of the whole seconds
     focal length   "%.1f mm" of focal_length, then " (%umm film eq)" when focal_length_35mm is not 0
     date taken     the camera's clock, as the legacy's FileTime holds it (UTC)
   original_bpp is the legacy's source format text: "1", "2", "4", "8", "555", "565", "888" or "8888".
   The size is the size the file states, before orientation. Text is copied into the arena. */
typedef struct iw_meta_camera
{
	bool has_f_number;
	double f_number;
	bool has_iso_speed;
	uint32_t iso_speed;
	bool has_white_balance;
	uint32_t white_balance;
	bool has_exposure_time;
	double exposure_time; /* seconds */
	bool has_focal_length;
	float focal_length; /* millimetres */
	uint32_t focal_length_35mm; /* 0 when absent */
	bool has_date_taken;
	FILETIME date_taken;
	int32_t original_width;
	int32_t original_height;
	iw_wstring original_bpp;
} iw_meta_camera;

/* Reads the camera values of image into out. The text is copied into arena. */
iw_status iw_meta_read_camera(const iw_image* image, iw_arena* arena, iw_meta_camera* out, iw_error* error);

typedef enum iw_camera_field
{
	IW_CAMERA_APERTURE,
	IW_CAMERA_ISO,
	IW_CAMERA_EXPOSURE,
	IW_CAMERA_FOCAL_LENGTH
} iw_camera_field;

/* The Info and Print presentations share this legacy formatting. Returns a view of storage, empty when absent
   or when the value cannot fit. */
iw_wstring iw_meta_format_camera(const iw_meta_camera* camera, iw_camera_field field, iw_wslice storage);

/* The lists the property pages show: the IPTC, XMP and EXIF pages the legacy's MetadataIPTC, MetadataXMP and MetadataExif Load
   functions build, in the same order. A list is its rows, each in its section; an absent block gives no rows. The implementation
   reads XMP and EXIF through libfiles' listings. */
typedef enum iw_meta_list_kind
{
	IW_META_LIST_IPTC,
	IW_META_LIST_XMP,
	IW_META_LIST_EXIF
} iw_meta_list_kind;

/* One row: the name of its section, the stable key the source gives (an EXIF tag's name, else empty), its title, its
   description (an EXIF tag's, else empty) and its value. */
typedef struct iw_meta_row
{
	iw_wstring section;
	iw_wstring key;
	iw_wstring title;
	iw_wstring description;
	iw_wstring value;
} iw_meta_row;

typedef struct iw_meta_list
{
	iw_meta_row* rows;
	size_t count;
} iw_meta_list;

/* Builds the rows of one list into out. The rows and their text are copied into arena. */
iw_status iw_meta_read_list(const iw_image* image, iw_meta_list_kind kind, iw_arena* arena, iw_meta_list* out,
                            iw_error* error);

#ifdef __cplusplus
}
#endif

#endif
