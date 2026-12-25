// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: the vocabulary every ImageWalker 3.0 module shares, over dd.h's and libdesktop's base: the application's
// allocator, the limits of fixed buffers, text copied into them, interned strings, growable arrays, a hash table of
// 64-bit keys, immutable blocks shared between threads and the slots that publish them, decoded pictures, cancellation
// by generation, and the log. Nothing here knows of the application's modules, so every module and every test may
// include it. The design these serve is the port guide's section 3: one static state, records instead of objects,
// nothing allocated per item or string, shared data immutable and freed whole.

#ifndef IW3_BASE_H
#define IW3_BASE_H

#include "libdesktop/base.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---- Limits of fixed buffers --------------------------------------------------------------------------------- */

enum
{
	/* A path held in a fixed buffer, its terminating zero included. A longer path is refused with DD_TOO_LARGE where a
	   fixed buffer must hold it; paths kept in records are interned and have no limit. */
	IW3_PATH_CAP = 4096,
	/* A file or folder name in a fixed buffer, with its terminator: 255 UTF-16 units take at most 765 bytes. */
	IW3_NAME_CAP = 1024,
	/* A line a view shows - a label, a status, a tooltip, a menu row - with its terminator. */
	IW3_LINE_CAP = 1024,
	/* A message of several lines - an error, a dialog's text, a description - with its terminator. */
	IW3_MESSAGE_CAP = 8192
};

/* ---- The allocator ------------------------------------------------------------------------------------------- */

/* The allocator everything the application keeps comes from: sys's heap (sys_heap_allocator()), or what a test
   installed with iw3_alloc_use. Any thread. What a block records as its allocator is what it goes back to, so a block
   made under one allocator is freed to it even after another is installed. */
const dd_allocator* iw3_alloc(void);

/* Installs alloc - a test's tally - as iw3_alloc's answer; null puts sys's heap back. The test runner calls it around each
   test, on the thread that runs it, while no worker of the application runs. */
void iw3_alloc_use(const dd_allocator* alloc);

/* sys's heap, always: for what lives as long as the process whatever test is running - the interned strings, the
   process-wide caches - and so is never counted against a test's tally. */
const dd_allocator* iw3_alloc_process(void);

/* ---- Text in fixed buffers ----------------------------------------------------------------------------------- */

/* Copies text into out, cut at a UTF-8 character's boundary where it does not fit, followed by a zero, and returns the
   copy as a view of out (without the zero). out must hold at least the zero; text may not overlap out. A view's char
   buffer is passed as dd_slice_of(buf, sizeof buf). */
dd_string iw3_text_copy(dd_slice_u8 out, dd_string text);

/* Appends text to the zero-terminated text already in out, cut as iw3_text_copy cuts, and returns the whole text. */
dd_string iw3_text_append(dd_slice_u8 out, dd_string text);

/* The text in a zero-terminated char buffer of capacity cap bytes: up to its first zero, or all of it if it has none. */
dd_string iw3_text_of(dd_view_u8 buffer);

/* Whether a and b are the same text, ignoring case as libdesktop's txt_icmp does. */
bool iw3_text_ieq(dd_string a, dd_string b);

/* ---- Interned strings ---------------------------------------------------------------------------------------- */

/* The one copy of s kept for the process: equal text interns to the same bytes, which stay valid and unchanged until
   iw3_intern_shutdown, followed by a zero byte. Case is kept: "A" and "a" intern apart. Any thread; it takes a short
   lock. The empty string answers the empty string. Where the pool's memory is refused, the answer is empty and the
   failure is logged once. The pool's memory comes from iw3_alloc_process. */
dd_string iw3_intern(dd_string s);

/* Whether s lies in the pool (it was answered by iw3_intern): such a string may be kept without a copy. */
bool iw3_is_interned(dd_string s);

/* The bytes the pool holds, for the performance summary. */
uint64_t iw3_intern_bytes(void);

/* Frees the pool, once no thread holds an interned string: at the very end of the run. */
void iw3_intern_shutdown(void);

/* ---- Growable arrays ----------------------------------------------------------------------------------------- */

/* count records of stride bytes each, in one allocation that grows by doubling. Records move when it grows: a pointer
   into the array is good until the next push, insert, append or reserve. A record is plain data - copied with memcpy,
   never pointing into its own array. Freed whole with iw3_array_free. One thread at a time. */
typedef struct iw3_array
{
	uint8_t* p; /* the records: cast an element to the record type, or use iw3_array_at */
	size_t count;
	size_t capacity;           /* records the allocation holds */
	size_t stride;             /* each record's bytes, fixed by iw3_array_init */
	const dd_allocator* alloc; /* where p came from: iw3_alloc() at its first allocation */
} iw3_array;

/* An empty array of records of stride bytes (stride > 0). Allocates nothing; a zeroed iw3_array is not ready until
   this is called, as its stride is 0. */
void iw3_array_init(iw3_array* a, size_t stride);

/* Makes room for at least capacity records. DD_NO_MEMORY, the array unchanged, when refused; DD_TOO_LARGE when the
   bytes overflow. */
dd_status iw3_array_reserve(iw3_array* a, size_t capacity);

/* A new record at the end, zeroed: null when its memory is refused, the array unchanged. */
void* iw3_array_push(iw3_array* a);

/* A new zeroed record at index (0 to count): the records from index on move up one. Null when refused. */
void* iw3_array_insert(iw3_array* a, size_t index);

/* Appends records.len / stride records copied from records (records.len a multiple of stride, not inside the array).
   DD_NO_MEMORY when refused, the array unchanged. */
dd_status iw3_array_append(iw3_array* a, dd_view_u8 records);

/* Record index (below count): stops the program otherwise. */
void* iw3_array_at(const iw3_array* a, size_t index);

/* The last record, or null for an empty array. */
void* iw3_array_last(const iw3_array* a);

/* Removes record index, moving those after it down one. */
void iw3_array_remove(iw3_array* a, size_t index);

/* Removes count records from index on. */
void iw3_array_remove_range(iw3_array* a, size_t index, size_t count);

/* count 0, the memory kept for reuse. */
void iw3_array_clear(iw3_array* a);

/* Frees the records' memory: the array is empty again, its stride kept. */
void iw3_array_free(iw3_array* a);

/* Makes dst a copy of src's records (dst's stride must equal src's). DD_NO_MEMORY when refused, dst unchanged. */
dd_status iw3_array_copy(iw3_array* dst, const iw3_array* src);

/* The records as bytes, for a copy or a hash. */
dd_view_u8 iw3_array_bytes(const iw3_array* a);

/* Sorts the records with cmp, which answers negative, 0 or positive as memcmp does for two records it is given. The
   sort is stable: equal records keep their order. ctx is passed to cmp. Scratch comes from iw3_alloc(); DD_NO_MEMORY,
   the order unchanged, when it is refused. */
typedef int32_t iw3_compare_fn(void* ctx, const void* a, const void* b);
dd_status iw3_array_sort(iw3_array* a, iw3_compare_fn* cmp, void* ctx);

/* Sorts count uint32_t indexes in order as cmp orders the records they name in records (stride bytes each): the sort
   behind a view's order array. Stable. Scratch from iw3_alloc(); DD_NO_MEMORY, the indexes unchanged, when refused. */
dd_status iw3_sort_indexes(dd_slice_u32 order, dd_view_u8 records, size_t stride, iw3_compare_fn* cmp, void* ctx);

/* ---- A hash table of 64-bit keys ----------------------------------------------------------------------------- */

/* Open addressing from a non-zero 64-bit key to a 64-bit value - typically an index into a iw3_array. Key 0 marks an
   empty slot and may not be stored. Grows as it fills; freed whole. One thread at a time. */
typedef struct iw3_hash_slot
{
	uint64_t key;
	uint64_t value;
} iw3_hash_slot;

typedef struct iw3_hash
{
	iw3_hash_slot* slots; /* capacity slots, a power of two */
	size_t capacity;
	size_t count;
	const dd_allocator* alloc;
} iw3_hash;

void iw3_hash_init(iw3_hash* h);
/* Whether key is stored, and its value in *value (which may be null). */
bool iw3_hash_get(const iw3_hash* h, uint64_t key, uint64_t* value);
/* Stores value for key (key != 0), replacing what key had. DD_NO_MEMORY, the table unchanged, when refused. */
dd_status iw3_hash_put(iw3_hash* h, uint64_t key, uint64_t value);
/* Removes key; whether it was stored. */
bool iw3_hash_remove(iw3_hash* h, uint64_t key);
/* Steps through every stored key: *cursor starts at 0; false once all have been given. The table may not change
   between steps. */
bool iw3_hash_next(const iw3_hash* h, size_t* cursor, uint64_t* key, uint64_t* value);
void iw3_hash_clear(iw3_hash* h);
void iw3_hash_free(iw3_hash* h);

/* FNV-1a over bytes, folded so that it is never 0: a key for iw3_hash. */
uint64_t iw3_hash_bytes(dd_view_u8 bytes);
uint64_t iw3_hash_string(dd_string s);
/* The same over s with its letters lower-cased as txt_icmp compares them: equal for text that differs only in case. */
uint64_t iw3_hash_string_nocase(dd_string s);
/* Combines two hashes into one, never 0. */
uint64_t iw3_hash_combine(uint64_t a, uint64_t b);

/* ---- Immutable blocks shared between threads ----------------------------------------------------------------- */

/* What C++ passed as std::shared_ptr<const T> from thread to thread: one allocation whose first member is this header,
   filled once by its maker and never written after it is shared, retained by each holder and freed whole by the last
   release. kind is the maker's tag (a IW3_SHARED_* below, or a module's own beyond IW3_SHARED_FIRST_MODULE) that a reader
   checks before it casts. */
typedef struct iw3_shared iw3_shared;

/* Called by the last release, before the block is freed, to release what the block holds of others' - shared blocks it
   retained, textures. Null: nothing. */
typedef void iw3_shared_release_fn(iw3_shared* s);

struct iw3_shared
{
	uint32_t refs; /* read and written atomically */
	uint32_t kind;
	size_t size;               /* the allocation's bytes, for the sized free */
	const dd_allocator* alloc; /* where it came from */
	iw3_shared_release_fn* release;
};

enum
{
	IW3_SHARED_IMAGE = 1,        /* iw3_image */
	IW3_SHARED_BYTES = 2,        /* iw3_bytes */
	IW3_SHARED_FIRST_MODULE = 16 /* a module's own kinds start here, each named in its header */
};

/* A zeroed block of size bytes (at least sizeof(iw3_shared)) from iw3_alloc(), its header filled and refs 1: the caller
   holds the one reference. Null when refused. */
iw3_shared* iw3_shared_alloc(size_t size, uint32_t kind, iw3_shared_release_fn* release);

/* Takes another reference to s and answers it; null passes through. Any thread. The block's data stays read-only to
   every holder: only its count changes, which is why retain and release take it const. */
const iw3_shared* iw3_shared_retain(const iw3_shared* s);

/* Gives back a reference; the last frees the block (after its release function). Null is ignored. Any thread. */
void iw3_shared_release(const iw3_shared* s);

/* A place one shared block is published in and replaced while others read it - what C++'s
   std::atomic<std::shared_ptr<T>> was. A zeroed slot is empty. */
typedef struct iw3_shared_slot
{
	uintptr_t p; /* the block, read and written under the slot's lock */
} iw3_shared_slot;

/* The block the slot holds, retained for the caller, or null. Any thread. */
const iw3_shared* iw3_shared_slot_load(iw3_shared_slot* slot);

/* Puts s (retained for the slot; may be null) in the slot and releases what it held. Any thread. */
void iw3_shared_slot_store(iw3_shared_slot* slot, const iw3_shared* s);

/* Puts desired in the slot only while it holds expected (both may be null); whether it did. desired is retained for the
   slot and expected released when it is replaced. Any thread. */
bool iw3_shared_slot_replace(iw3_shared_slot* slot, const iw3_shared* expected, const iw3_shared* desired);

/* Bytes shared between threads: a blob read from a file, an encoded thumbnail. The bytes follow the header. */
typedef struct iw3_bytes
{
	iw3_shared shared; /* kind IW3_SHARED_BYTES */
	size_t len;
	/* len bytes follow */
} iw3_bytes;

/* A shared block holding a copy of bytes, refs 1; null when refused. */
const iw3_bytes* iw3_bytes_make(dd_view_u8 bytes);
dd_view_u8 iw3_bytes_view(const iw3_bytes* b);
void iw3_bytes_release(const iw3_bytes* b);

/* ---- Decoded pictures ---------------------------------------------------------------------------------------- */

/* Immutable once shared. A video surface has dimensions and format but no inline pixels: read via iw3_image_view. */
typedef struct iw3_image
{
	iw3_shared shared; /* kind IW3_SHARED_IMAGE */
	struct pf_video_surface* video;
	dd_image_slice pixels;
	dd_orientation orientation; /* how the stored pixels are shown */
	dd_yuv_matrix matrix;
	dd_chroma_siting siting;
	bool limited_range;
	uint8_t reserved[3];
	uint64_t timestamp; /* the maker's: a source's modified time, a video frame's time; 0: none */
} iw3_image;

/* A picture of width by height pixels of format (BGRA8 unless the maker needs another), its pixels zeroed, refs 1, the
   stride dd_image_layout's. Null when refused or the size is not representable. */
iw3_image* iw3_image_create(dd_pixel_format format, int32_t width, int32_t height);

/* Takes ownership of video, even on failure. */
iw3_image* iw3_image_from_video(struct pf_video_surface* video, int32_t width, int32_t height);

/* Reuses existing when it is uniquely held (refs == 1) and already has format, width and height; otherwise creates a
   new picture of refs 1. */
iw3_image* iw3_image_reuse(const iw3_image* existing, dd_pixel_format format, int32_t width, int32_t height);

/* A copy of view's pixels in a new picture, refs 1; null when refused. */
iw3_image* iw3_image_copy(dd_image_view view);

/* The picture's pixels to read, with its orientation. */
dd_image_view iw3_image_view(const iw3_image* image);

const iw3_image* iw3_image_retain(const iw3_image* image);
void iw3_image_release(const iw3_image* image);

/* ---- Cancellation by generation ------------------------------------------------------------------------------ */

/* What C++'s core::cancel_token was: work records the generation it began under; a newer begin cancels it. The
   counter is read and written atomically, so a worker may check it while the UI thread begins anew. */
typedef struct iw3_cancel
{
	uint32_t generation;
} iw3_cancel;

/* Cancels what began before and answers the new generation, which work started now carries. Any thread. */
uint32_t iw3_cancel_begin(iw3_cancel* c);
/* The generation now. Any thread. */
uint32_t iw3_cancel_current(const iw3_cancel* c);
/* Whether work that began under generation has been cancelled since. Any thread. */
bool iw3_cancelled(const iw3_cancel* c, uint32_t generation);

/* ---- The log ------------------------------------------------------------------------------------------------- */

/* A line in the application's log (pf_log()), under context - the function or the subject, as the C++'s
   df::log(__FUNCTION__, ...) gave. Any thread. Nothing outside a run. */
void iw3_log(dd_string context, dd_string message);

/* The same, written once for each distinct context and message (SYS_LOG_ONCE). */
void iw3_log_once(dd_string context, dd_string message);

/* The empty string and the empty bytes: what a zeroed dd_string or dd_view_u8 holds. */
static inline dd_string iw3_string_empty(void)
{
	return dd_string_make(NULL, 0);
}

static inline dd_view_u8 iw3_bytes_empty(void)
{
	return dd_view_u8_make(NULL, 0);
}

/* A C string as a dd_string: shorthand for the log's literals - iw3_log(iw3_cs("index"), iw3_cs("ready")). */
static inline dd_string iw3_cs(const char* s)
{
	return dd_string_cstr(s);
}

/* ---- Small numeric helpers ----------------------------------------------------------------------------------- */

static inline int32_t iw3_clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static inline double iw3_clamp_f64(double v, double lo, double hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static inline float iw3_clamp_f32(float v, float lo, float hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static inline int32_t iw3_min_i32(int32_t a, int32_t b)
{
	return a < b ? a : b;
}

static inline int32_t iw3_max_i32(int32_t a, int32_t b)
{
	return a > b ? a : b;
}

static inline size_t iw3_min_size(size_t a, size_t b)
{
	return a < b ? a : b;
}

static inline size_t iw3_max_size(size_t a, size_t b)
{
	return a > b ? a : b;
}

/* C++'s core::mul_div: value * numerator / denominator in 64 bits, rounded to nearest; 0 for a zero denominator. */
int64_t iw3_mul_div(int64_t value, int64_t numerator, int64_t denominator);

/* Milliseconds on the monotonic clock (sys_monotonic_ns / 1e6): what C++'s platform::tick_count and now_ms gave. */
uint64_t iw3_now_ms(void);

/* The system's path separator: '\\' on Windows, '/' elsewhere. */
uint8_t iw3_path_separator(void);

/* Joins folder and name with iw3_path_separator() into out, zero-terminated. Returns empty on overflow. */
dd_string iw3_path_combine(dd_string folder, dd_string name, dd_slice_u8 out);

/* The file name without its extension. */
dd_string iw3_path_stem(dd_string path);

/* ---- Geometry in doubles --------------------------------------------------------------------------------- */

typedef struct iw3_pointd
{
	double x;
	double y;
} iw3_pointd;

typedef struct iw3_sized
{
	double width;
	double height;
} iw3_sized;

typedef struct iw3_rectd
{
	double x;
	double y;
	double width;
	double height;
} iw3_rectd;

typedef void (*iw3_log_observer_fn)(void* ctx, dd_string line);
void iw3_set_log_observer(iw3_log_observer_fn fn, void* ctx);

#endif
