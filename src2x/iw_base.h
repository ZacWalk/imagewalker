/* ImageWalker 2.0, 2.2 and 2.3 in C: the base of dd's docs/c.md under the prefix iw_.

   Every C library in the workspace carries this base under its own prefix, and so does the application. It holds the
   vocabulary (views, slices, strings and refs), the arenas, the one door to the C runtime's allocator, packed blocks,
   checked arithmetic, the reading and writing of bytes, and the slot pool that a folder's thumbnails live in. The trap
   hook is the one addition to the appendix: the crash reporter sets it at start-up, so a broken invariant writes its
   report before the process ends.

   iw_base.c is the only source, besides the fenced files, that calls malloc, calloc and free (cmake\alloc-sites.cmake).
   Tests written in C++ may include this header: it is C that also compiles as C++. */

#ifndef IW_BASE_H
#define IW_BASE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- The vocabulary ---------------------------------------------------------------------------------------------- */

typedef struct iw_view_u8
{
	const uint8_t* p;
	size_t len;
} iw_view_u8;

typedef struct iw_slice_u8
{
	uint8_t* p;
	size_t len;
} iw_slice_u8;

/* UTF-8 text, not NUL-terminated. Windows text is UTF-16: see iw_text.h. */
typedef struct iw_string
{
	const uint8_t* p;
	size_t len;
} iw_string;

/* A range inside the block that owns it: stored state refers to bytes this way. */
typedef struct iw_ref
{
	uint32_t off;
	uint32_t len;
} iw_ref;

/* ---- Arenas ------------------------------------------------------------------------------------------------------ */

typedef struct iw_arena_chunk iw_arena_chunk;

typedef struct iw_arena
{
	uint8_t* base;          /* the region allocations come from */
	size_t cap;             /* its size */
	size_t used;            /* bytes handed out from it */
	iw_arena_chunk* chunks; /* chunks this arena allocated, newest first; null for a fixed arena */
	size_t chunk_size;      /* the least a new chunk holds; 0: fixed, never grows */
	bool failed;            /* an allocation was refused; stays set until a restore */
} iw_arena;

typedef struct iw_arena_mark
{
	iw_arena_chunk* chunks;
	uint8_t* base;
	size_t cap;
	size_t used;
} iw_arena_mark;

/* The base's one door to the C runtime's allocator: an arena's chunk, a packed block, a slot pool's chunk and table
   are each one of these, and nothing else calls malloc or free (alloc-sites). Aligned for any object and zeroed;
   _uninit leaves the memory as it comes, for a buffer whose next step writes every byte. Null when refused. */
void* iw_mem_alloc(size_t size);
void* iw_mem_alloc_uninit(size_t size);
/* Frees what iw_mem_alloc or iw_mem_alloc_uninit returned. Null is ignored. */
void iw_mem_free(void* p);

void iw_arena_init(iw_arena* a, iw_slice_u8 block);
void iw_arena_init_growable(iw_arena* a, size_t chunk_size);
void iw_arena_free(iw_arena* a);
iw_arena_mark iw_arena_save(const iw_arena* a);
/* Gives back everything allocated since the mark, and clears `failed`. */
void iw_arena_restore(iw_arena* a, iw_arena_mark mark);

/* Zeroed; null, with `failed` set, when refused. align is a power of two. */
void* iw_arena_alloc(iw_arena* a, size_t size, size_t align);
/* For a buffer whose next step writes every byte. */
void* iw_arena_alloc_uninit(iw_arena* a, size_t size, size_t align);
/* count * size bytes, the product checked. */
void* iw_arena_array(iw_arena* a, size_t count, size_t size, size_t align);
/* old (old_size bytes, or null) grown to new_size: in place when it is the newest allocation, else copied. The added
   bytes are zeroed. */
void* iw_arena_grow(iw_arena* a, void* old, size_t old_size, size_t new_size, size_t align);
iw_slice_u8 iw_arena_bytes(iw_arena* a, size_t len);
/* A copy of s, with a terminator kept past its end. */
iw_string iw_arena_string(iw_arena* a, iw_string s);

/* ---- Packed results ---------------------------------------------------------------------------------------------- */

/* The start of every packed result: the first member of the result's struct, at the start of its one allocation. */
typedef struct iw_block
{
	uint32_t magic;   /* the library and the kind of result */
	uint32_t version; /* the layout's version */
	uint32_t size;    /* the whole block in bytes, this header included */
	uint32_t zero;    /* reserved: zero */
} iw_block;

/* The bytes r covers in b; empty unless r lies inside b. */
iw_view_u8 iw_block_bytes(const iw_block* b, iw_ref r);
/* The text r covers in b; empty unless r lies inside b and a zero byte follows it there. */
iw_string iw_block_string(const iw_block* b, iw_ref r);
/* The records r covers in b, and their number in *count; null, with *count 0, unless r is a whole number of
   record_size-byte records aligned to record_align inside b. */
const void* iw_block_array(const iw_block* b, iw_ref r, size_t record_size, size_t record_align, size_t* count);
/* bytes as a block of this magic and version - one read back from a cache - or null unless it is exactly one: aligned
   to 8, its header's size its length. */
const iw_block* iw_block_check(iw_view_u8 bytes, uint32_t magic, uint32_t version);
/* Frees a block the library returned. Null is ignored. */
void iw_block_free(const iw_block* b);

/* Lays out a packed result. A layout function runs twice over the same draft: measuring (base null), then writing into
   a block of exactly the size measured. Its first call reserves the result's own struct, which begins with the iw_block
   that iw_pack fills in. */
typedef struct iw_packer
{
	uint8_t* base; /* the block being written; null while measuring */
	size_t cap;    /* its size, while writing */
	size_t used;   /* bytes laid out so far */
	bool failed;   /* the layout passed what a ref reaches, 4 GB */
} iw_packer;

/* size bytes at align (a power of two, at most 8): where they are. Zeroed, padding included, when writing. */
iw_ref iw_pack_space(iw_packer* p, size_t size, size_t align);
/* A copy of bytes: where it is. */
iw_ref iw_pack_bytes(iw_packer* p, iw_view_u8 bytes);
/* A copy of s followed by a zero byte, which the ref does not count: where it is. */
iw_ref iw_pack_string(iw_packer* p, iw_string s);
/* count records of record_size bytes at record_align: where they are, to fill in through iw_packer_at. */
iw_ref iw_pack_array(iw_packer* p, size_t count, size_t record_size, size_t record_align);
/* The bytes r covers, to fill in while writing; null while measuring. */
void* iw_packer_at(const iw_packer* p, iw_ref r);

typedef void (*iw_layout_fn)(iw_packer* p, const void* draft);

/* Measures with layout, allocates exactly that, writes with layout again, checks the two passes agreed and fills in the
   header. Null when the allocation is refused or the result would pass 4 GB. */
const iw_block* iw_pack(iw_layout_fn layout, const void* draft, uint32_t magic, uint32_t version);

/* ---- Slot pools -------------------------------------------------------------------------------------------------- */

/* A pool of fixed-size slots, handed out by index. The folder's thumbnails are its first use: every slot of a pool has
   the same size, so an item holds a slot index (uint32_t) and never a pointer. Slots are carved from chunks of
   per_chunk slots, each chunk one iw_mem_alloc, and a chunk never moves, so a slot's bytes stay where they are until
   the pool is freed. A released slot goes on a free list and is the next one handed out, before a new chunk is taken.
   Nothing is freed slot by slot: iw_pool_free frees every chunk at once, and a pool whose slot size must change is
   freed and initialised again. */
#define IW_SLOT_NONE UINT32_MAX

typedef struct iw_pool
{
	uint8_t** chunks; /* the first byte of each chunk: chunk_count of the chunk_cap entries are in use */
	uint32_t chunk_cap;
	uint32_t chunk_count;
	size_t slot_size;   /* the bytes a caller uses in a slot */
	size_t stride;      /* slot_size rounded up to 8: the spacing of slots, and room for the free-list link */
	uint32_t per_chunk; /* slots in each chunk */
	uint32_t fresh;     /* slots carved so far: the indexes below it exist */
	uint32_t free_head; /* the first released slot, IW_SLOT_NONE when none is */
	uint32_t in_use;    /* slots handed out and not yet released */
} iw_pool;

/* Starts an empty pool. Takes no memory until the first allocation. False when the sizes cannot be represented. */
bool iw_pool_init(iw_pool* pool, size_t slot_size, uint32_t per_chunk);
/* Frees every chunk and the table at once. The pool may be initialised again afterwards. */
void iw_pool_free(iw_pool* pool);
/* A zeroed slot's index: a released slot first, else the next one. False when memory is refused or indexes
   run out. */
bool iw_pool_alloc(iw_pool* pool, uint32_t* slot);
/* Returns a slot to the pool. The caller must not use its bytes afterwards. */
void iw_pool_release(iw_pool* pool, uint32_t slot);
/* The slot's bytes, slot_size long. Traps when the index has never been handed out. */
iw_slice_u8 iw_pool_slot(iw_pool* pool, uint32_t slot);

/* ---- Stopping ---------------------------------------------------------------------------------------------------- */

/* A broken invariant: a bug, never malformed input. The hook, set once at start-up, writes the crash report; without
   one the failure is written to stderr. Either way the process then ends with abort(). */
typedef void (*iw_trap_hook_fn)(const char* what, const char* file, int line);
void iw_trap_set_hook(iw_trap_hook_fn hook);

#ifdef __cplusplus
[[noreturn]] void iw_trap(const char* what, const char* file, int line);
#else
_Noreturn void iw_trap(const char* what, const char* file, int line);
#endif

#define IW_CHECK(condition) ((condition) ? (void)0 : iw_trap(#condition, __FILE__, __LINE__))

/* ---- Checked arithmetic ------------------------------------------------------------------------------------------ */

static inline bool iw_add_size(size_t a, size_t b, size_t* out)
{
	if (b > SIZE_MAX - a) return false;
	*out = a + b;
	return true;
}

static inline bool iw_mul_size(size_t a, size_t b, size_t* out)
{
	if (a != 0 && b > SIZE_MAX / a) return false;
	*out = a * b;
	return true;
}

static inline bool iw_size_to_u32(size_t value, uint32_t* out)
{
	if (value > UINT32_MAX) return false;
	*out = (uint32_t)value;
	return true;
}

/* ---- Views and slices -------------------------------------------------------------------------------------------- */

static inline iw_view_u8 iw_view_u8_make(const uint8_t* p, size_t len)
{
	iw_view_u8 v;
	IW_CHECK(p != NULL || len == 0);
	v.p = p;
	v.len = len;
	return v;
}

/* [off, off + len) of v. */
static inline iw_view_u8 iw_view_u8_sub(iw_view_u8 v, size_t off, size_t len)
{
	iw_view_u8 r;
	IW_CHECK(off <= v.len && len <= v.len - off);
	r.p = v.p != NULL ? v.p + off : NULL;
	r.len = len;
	return r;
}

/* Everything from off to the end. */
static inline iw_view_u8 iw_view_u8_from(iw_view_u8 v, size_t off)
{
	IW_CHECK(off <= v.len);
	return iw_view_u8_sub(v, off, v.len - off);
}

static inline uint8_t iw_view_u8_at(iw_view_u8 v, size_t i)
{
	IW_CHECK(i < v.len);
	return v.p[i];
}

static inline iw_slice_u8 iw_slice_u8_make(uint8_t* p, size_t len)
{
	iw_slice_u8 s;
	IW_CHECK(p != NULL || len == 0);
	s.p = p;
	s.len = len;
	return s;
}

static inline iw_slice_u8 iw_slice_u8_sub(iw_slice_u8 s, size_t off, size_t len)
{
	iw_slice_u8 r;
	IW_CHECK(off <= s.len && len <= s.len - off);
	r.p = s.p != NULL ? s.p + off : NULL;
	r.len = len;
	return r;
}

static inline iw_view_u8 iw_slice_u8_view(iw_slice_u8 s)
{
	iw_view_u8 v;
	v.p = s.p;
	v.len = s.len;
	return v;
}

/* Copies all of src to the start of dst, which must be large enough. */
static inline void iw_slice_u8_copy(iw_slice_u8 dst, iw_view_u8 src)
{
	IW_CHECK(src.len <= dst.len);
	if (src.len != 0) memmove(dst.p, src.p, src.len);
}

static inline void iw_slice_u8_fill(iw_slice_u8 dst, uint8_t value)
{
	if (dst.len != 0) memset(dst.p, value, dst.len);
}

/* ---- Text (UTF-8) ------------------------------------------------------------------------------------------------ */

static inline iw_string iw_string_make(const uint8_t* p, size_t len)
{
	iw_string s;
	IW_CHECK(p != NULL || len == 0);
	s.p = p;
	s.len = len;
	return s;
}

/* A string literal as a string: IW_STR("name"). */
#define IW_STR(literal) iw_string_make((const uint8_t*)"" literal, sizeof(literal) - 1)

/* A NUL-terminated C string, which may be null (empty). */
static inline iw_string iw_string_cstr(const char* s)
{
	iw_string r;
	r.p = (const uint8_t*)s;
	r.len = s != NULL ? strlen(s) : 0;
	return r;
}

static inline bool iw_string_eq(iw_string a, iw_string b)
{
	return a.len == b.len && (a.len == 0 || memcmp(a.p, b.p, a.len) == 0);
}

static inline iw_string iw_string_sub(iw_string s, size_t off, size_t len)
{
	iw_string r;
	IW_CHECK(off <= s.len && len <= s.len - off);
	r.p = s.p != NULL ? s.p + off : NULL;
	r.len = len;
	return r;
}

static inline iw_view_u8 iw_string_bytes(iw_string s)
{
	iw_view_u8 v;
	v.p = s.p;
	v.len = s.len;
	return v;
}

/* Text built into the caller's storage. What does not fit is cut, and `truncated` says so. p[len] is always 0, so the
   text can be handed to the system as it is. */
typedef struct iw_string_buf
{
	uint8_t* p;
	size_t len;
	size_t cap; /* the most text it holds: the storage's size less the terminator */
	bool truncated;
} iw_string_buf;

static inline iw_string_buf iw_string_buf_make(iw_slice_u8 storage)
{
	iw_string_buf b;
	b.p = storage.len != 0 ? storage.p : NULL; /* no room even for the terminator: nothing is ever written */
	b.len = 0;
	b.cap = storage.len != 0 ? storage.len - 1 : 0;
	b.truncated = false;
	if (b.p != NULL) b.p[0] = 0;
	return b;
}

static inline void iw_string_buf_add(iw_string_buf* b, iw_string s)
{
	size_t take = s.len;
	if (take > b->cap - b->len)
	{
		take = b->cap - b->len;
		b->truncated = true;
	}
	if (take != 0) memcpy(b->p + b->len, s.p, take);
	b->len += take;
	if (b->p != NULL) b->p[b->len] = 0;
}

static inline void iw_string_buf_add_u64(iw_string_buf* b, uint64_t value)
{
	uint8_t digits[20];
	size_t n = 0;
	do
	{
		digits[sizeof digits - 1 - n] = (uint8_t)('0' + value % 10);
		value /= 10;
		++n;
	} while (value != 0);
	iw_string_buf_add(b, iw_string_make(digits + sizeof digits - n, n));
}

static inline iw_string iw_string_buf_text(const iw_string_buf* b)
{
	return iw_string_make(b->p, b->len);
}

/* ---- Reading untrusted bytes ------------------------------------------------------------------------------------- */

/* Reads past the end yield zeros and set `failed`, which stays set: check it once, after a structure. */
typedef struct iw_reader
{
	iw_view_u8 in;
	size_t pos;
	bool failed;
} iw_reader;

static inline iw_reader iw_reader_make(iw_view_u8 in)
{
	iw_reader r;
	r.in = in;
	r.pos = 0;
	r.failed = false;
	return r;
}

static inline size_t iw_reader_left(const iw_reader* r)
{
	return r->failed ? 0 : r->in.len - r->pos;
}

static inline iw_view_u8 iw_read_bytes(iw_reader* r, size_t n)
{
	iw_view_u8 v = {NULL, 0};
	if (r->failed || n > r->in.len - r->pos)
	{
		r->failed = true;
		return v;
	}
	v = iw_view_u8_sub(r->in, r->pos, n);
	r->pos += n;
	return v;
}

static inline void iw_reader_skip(iw_reader* r, size_t n)
{
	(void)iw_read_bytes(r, n);
}

/* Moves to an absolute position; past the end fails. */
static inline void iw_reader_seek(iw_reader* r, size_t pos)
{
	if (r->failed || pos > r->in.len) r->failed = true;
	else r->pos = pos;
}

static inline uint8_t iw_read_u8(iw_reader* r)
{
	iw_view_u8 b = iw_read_bytes(r, 1);
	return b.len == 1 ? b.p[0] : 0;
}

static inline uint16_t iw_read_u16le(iw_reader* r)
{
	iw_view_u8 b = iw_read_bytes(r, 2);
	return b.len == 2 ? (uint16_t)(b.p[0] | (b.p[1] << 8)) : 0;
}

static inline uint16_t iw_read_u16be(iw_reader* r)
{
	iw_view_u8 b = iw_read_bytes(r, 2);
	return b.len == 2 ? (uint16_t)((b.p[0] << 8) | b.p[1]) : 0;
}

static inline uint32_t iw_read_u32le(iw_reader* r)
{
	iw_view_u8 b = iw_read_bytes(r, 4);
	if (b.len != 4) return 0;
	return (uint32_t)b.p[0] | ((uint32_t)b.p[1] << 8) | ((uint32_t)b.p[2] << 16) | ((uint32_t)b.p[3] << 24);
}

static inline uint32_t iw_read_u32be(iw_reader* r)
{
	iw_view_u8 b = iw_read_bytes(r, 4);
	if (b.len != 4) return 0;
	return ((uint32_t)b.p[0] << 24) | ((uint32_t)b.p[1] << 16) | ((uint32_t)b.p[2] << 8) | (uint32_t)b.p[3];
}

static inline uint64_t iw_read_u64le(iw_reader* r)
{
	uint64_t lo = iw_read_u32le(r);
	uint64_t hi = iw_read_u32le(r);
	return lo | (hi << 32);
}

static inline uint64_t iw_read_u64be(iw_reader* r)
{
	uint64_t hi = iw_read_u32be(r);
	uint64_t lo = iw_read_u32be(r);
	return (hi << 32) | lo;
}

/* ---- Writing ----------------------------------------------------------------------------------------------------- */

/* Writes past the end are dropped and set `failed`, which stays set. */
typedef struct iw_writer
{
	iw_slice_u8 out;
	size_t pos;
	bool failed;
} iw_writer;

static inline iw_writer iw_writer_make(iw_slice_u8 out)
{
	iw_writer w;
	w.out = out;
	w.pos = 0;
	w.failed = false;
	return w;
}

static inline void iw_write_bytes(iw_writer* w, iw_view_u8 src)
{
	if (w->failed || src.len > w->out.len - w->pos)
	{
		w->failed = true;
		return;
	}
	if (src.len != 0) memcpy(w->out.p + w->pos, src.p, src.len);
	w->pos += src.len;
}

static inline void iw_write_u8(iw_writer* w, uint8_t value)
{
	iw_write_bytes(w, iw_view_u8_make(&value, 1));
}

static inline void iw_write_u16le(iw_writer* w, uint16_t value)
{
	uint8_t b[2] = {(uint8_t)value, (uint8_t)(value >> 8)};
	iw_write_bytes(w, iw_view_u8_make(b, 2));
}

static inline void iw_write_u32le(iw_writer* w, uint32_t value)
{
	uint8_t b[4] = {(uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24)};
	iw_write_bytes(w, iw_view_u8_make(b, 4));
}

static inline void iw_write_u16be(iw_writer* w, uint16_t value)
{
	uint8_t b[2] = {(uint8_t)(value >> 8), (uint8_t)value};
	iw_write_bytes(w, iw_view_u8_make(b, 2));
}

static inline void iw_write_u32be(iw_writer* w, uint32_t value)
{
	uint8_t b[4] = {(uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value};
	iw_write_bytes(w, iw_view_u8_make(b, 4));
}

#ifdef __cplusplus
}
#endif

#endif
