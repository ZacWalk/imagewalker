#ifndef IW_H
#define IW_H

/* ImageWalker 1.0's public base: the types, the arena and the block (dd's docs/c.md, "A library's base"). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
typedef struct iw_string
{
	const uint8_t* p;
	size_t len;
} iw_string;
typedef struct iw_ref
{
	uint32_t off;
	uint32_t len;
} iw_ref;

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

/* The base's one door to the C runtime's allocator: an instance's block, an arena's chunk and a packed result are each
   one of these, and nothing else calls malloc or free (alloc-sites). Aligned for any object and zeroed; _uninit leaves
   the memory as it comes, for a buffer whose next step writes every byte. Null when refused. */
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
   record_size-byte records aligned to record_align inside b. A library's typed accessors are written over this. */
const void* iw_block_array(const iw_block* b, iw_ref r, size_t record_size, size_t record_align, size_t* count);
/* bytes as a block of this magic and version - one read back from a cache - or null unless it is exactly one: aligned
   to 8, its header's size its length. */
const iw_block* iw_block_check(iw_view_u8 bytes, uint32_t magic, uint32_t version);
/* Frees a block the library returned. Null is ignored. */
void iw_block_free(const iw_block* b);

#endif
