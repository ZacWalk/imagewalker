#include "iw_base.h"

#include <stdio.h>
#include <stdlib.h>

struct iw_arena_chunk
{
	iw_arena_chunk* next; /* the chunk allocated before this one */
	size_t cap;
};

/* Set once at start-up by the crash reporter; null until then. */
static iw_trap_hook_fn iw_trap_hook;
/* A trap inside the hook ends the process without running the hook again. */
static bool iw_trapping;

void iw_trap_set_hook(iw_trap_hook_fn hook)
{
	iw_trap_hook = hook;
}

_Noreturn void iw_trap(const char* what, const char* file, int line)
{
	if (iw_trap_hook != NULL && !iw_trapping)
	{
		iw_trapping = true;
		iw_trap_hook(what, file, line);
	}
	else
	{
		fprintf(stderr, "iw: check failed: %s at %s:%d\n", what, file, line);
		fflush(stderr);
	}
	abort();
}

void* iw_mem_alloc(size_t size)
{
	return calloc(1, size != 0 ? size : 1);
}

void* iw_mem_alloc_uninit(size_t size)
{
	return malloc(size != 0 ? size : 1);
}

void iw_mem_free(void* p)
{
	free(p);
}

void iw_arena_init(iw_arena* a, iw_slice_u8 block)
{
	a->base = block.p;
	a->cap = block.len;
	a->used = 0;
	a->chunks = NULL;
	a->chunk_size = 0;
	a->failed = false;
}

void iw_arena_init_growable(iw_arena* a, size_t chunk_size)
{
	a->base = NULL;
	a->cap = 0;
	a->used = 0;
	a->chunks = NULL;
	a->chunk_size = chunk_size != 0 ? chunk_size : (size_t)64 * 1024;
	a->failed = false;
}

void iw_arena_free(iw_arena* a)
{
	iw_arena_chunk* c = a->chunks;
	while (c != NULL)
	{
		iw_arena_chunk* next = c->next;
		iw_mem_free(c);
		c = next;
	}
	a->chunks = NULL;
	if (a->chunk_size != 0)
	{
		a->base = NULL;
		a->cap = 0;
	}
	a->used = 0;
	a->failed = false;
}

static size_t iw_arena_padding(const uint8_t* at, size_t align)
{
	return (size_t)((align - ((uintptr_t)at & (align - 1))) & (align - 1));
}

void* iw_arena_alloc_uninit(iw_arena* a, size_t size, size_t align)
{
	IW_CHECK(align != 0 && (align & (align - 1)) == 0);
	if (a->failed) return NULL;
	for (int attempt = 0; attempt < 2; ++attempt)
	{
		if (a->base != NULL)
		{
			size_t pad = iw_arena_padding(a->base + a->used, align);
			size_t left = a->cap - a->used;
			if (pad <= left && size <= left - pad)
			{
				uint8_t* p = a->base + a->used + pad;
				a->used += pad + size;
				return p;
			}
		}
		if (attempt == 1 || a->chunk_size == 0) break;
		size_t need, total;
		if (!iw_add_size(size, align, &need)) break;
		if (need < a->chunk_size) need = a->chunk_size;
		if (!iw_add_size(need, sizeof(iw_arena_chunk), &total)) break;
		iw_arena_chunk* c = (iw_arena_chunk*)iw_mem_alloc_uninit(total);
		if (c == NULL) break;
		c->next = a->chunks;
		c->cap = need;
		a->chunks = c;
		a->base = (uint8_t*)(c + 1);
		a->cap = need;
		a->used = 0;
	}
	a->failed = true;
	return NULL;
}

void* iw_arena_alloc(iw_arena* a, size_t size, size_t align)
{
	void* p = iw_arena_alloc_uninit(a, size, align);
	if (p != NULL && size != 0) memset(p, 0, size);
	return p;
}

void* iw_arena_array(iw_arena* a, size_t count, size_t size, size_t align)
{
	size_t bytes;
	if (!iw_mul_size(count, size, &bytes))
	{
		a->failed = true;
		return NULL;
	}
	return iw_arena_alloc(a, bytes, align);
}

void* iw_arena_grow(iw_arena* a, void* old, size_t old_size, size_t new_size, size_t align)
{
	if (old == NULL) return iw_arena_alloc(a, new_size, align);
	IW_CHECK(new_size >= old_size);
	uint8_t* o = (uint8_t*)old;
	if (a->base != NULL && o + old_size == a->base + a->used && new_size - old_size <= a->cap - a->used)
	{
		memset(a->base + a->used, 0, new_size - old_size);
		a->used += new_size - old_size;
		return old;
	}
	uint8_t* p = (uint8_t*)iw_arena_alloc_uninit(a, new_size, align);
	if (p == NULL) return NULL;
	memcpy(p, old, old_size);
	memset(p + old_size, 0, new_size - old_size);
	return p;
}

iw_slice_u8 iw_arena_bytes(iw_arena* a, size_t len)
{
	iw_slice_u8 s = {NULL, 0};
	uint8_t* p = (uint8_t*)iw_arena_alloc(a, len, 1);
	if (p != NULL)
	{
		s.p = p;
		s.len = len;
	}
	return s;
}

iw_string iw_arena_string(iw_arena* a, iw_string s)
{
	iw_string r = {NULL, 0};
	size_t size;
	if (!iw_add_size(s.len, 1, &size))
	{
		a->failed = true;
		return r;
	}
	uint8_t* p = (uint8_t*)iw_arena_alloc_uninit(a, size, 1);
	if (p == NULL) return r;
	if (s.len != 0) memcpy(p, s.p, s.len);
	p[s.len] = 0;
	r.p = p;
	r.len = s.len;
	return r;
}

iw_arena_mark iw_arena_save(const iw_arena* a)
{
	iw_arena_mark m;
	m.chunks = a->chunks;
	m.base = a->base;
	m.cap = a->cap;
	m.used = a->used;
	return m;
}

void iw_arena_restore(iw_arena* a, iw_arena_mark mark)
{
	while (a->chunks != mark.chunks)
	{
		IW_CHECK(a->chunks != NULL);
		iw_arena_chunk* next = a->chunks->next;
		iw_mem_free(a->chunks);
		a->chunks = next;
	}
	a->base = mark.base;
	a->cap = mark.cap;
	a->used = mark.used;
	a->failed = false;
}

/* ---- Packed results ---------------------------------------------------------------------------------------------- */

iw_ref iw_pack_space(iw_packer* p, size_t size, size_t align)
{
	iw_ref r = {0, 0};
	size_t at, end;
	IW_CHECK(align != 0 && align <= 8 && (align & (align - 1)) == 0);
	if (p->failed || !iw_add_size(p->used, align - 1, &at))
	{
		p->failed = true;
		return r;
	}
	at &= ~(align - 1);
	if (!iw_add_size(at, size, &end) || end > UINT32_MAX)
	{
		p->failed = true;
		return r;
	}
	if (p->base != NULL)
	{
		IW_CHECK(end <= p->cap);
		memset(p->base + p->used, 0, end - p->used);
	}
	r.off = (uint32_t)at;
	r.len = (uint32_t)size;
	p->used = end;
	return r;
}

iw_ref iw_pack_bytes(iw_packer* p, iw_view_u8 bytes)
{
	iw_ref r = iw_pack_space(p, bytes.len, 1);
	if (p->base != NULL && !p->failed && bytes.len != 0) memcpy(p->base + r.off, bytes.p, bytes.len);
	return r;
}

iw_ref iw_pack_string(iw_packer* p, iw_string s)
{
	iw_ref r = {0, 0};
	size_t size;
	if (!iw_add_size(s.len, 1, &size))
	{
		p->failed = true;
		return r;
	}
	r = iw_pack_space(p, size, 1);
	if (p->failed)
	{
		iw_ref none = {0, 0};
		return none;
	}
	if (p->base != NULL && s.len != 0) memcpy(p->base + r.off, s.p, s.len);
	r.len = (uint32_t)s.len; /* the zero after it, which iw_pack_space wrote, is not counted */
	return r;
}

iw_ref iw_pack_array(iw_packer* p, size_t count, size_t record_size, size_t record_align)
{
	size_t size;
	if (!iw_mul_size(count, record_size, &size))
	{
		iw_ref none = {0, 0};
		p->failed = true;
		return none;
	}
	return iw_pack_space(p, size, record_align);
}

void* iw_packer_at(const iw_packer* p, iw_ref r)
{
	if (p->base == NULL || p->failed) return NULL;
	IW_CHECK(r.off <= p->cap && r.len <= p->cap - r.off);
	return p->base + r.off;
}

const iw_block* iw_pack(iw_layout_fn layout, const void* draft, uint32_t magic, uint32_t version)
{
	iw_packer m = {NULL, 0, 0, false};
	layout(&m, draft);
	if (m.failed) return NULL;
	IW_CHECK(m.used >= sizeof(iw_block));
	uint8_t* block = (uint8_t*)iw_mem_alloc_uninit(m.used);
	if (block == NULL) return NULL;
	iw_packer w = {block, m.used, 0, false};
	layout(&w, draft);
	IW_CHECK(!w.failed && w.used == m.used);
	iw_block* b = (iw_block*)block;
	b->magic = magic;
	b->version = version;
	b->size = (uint32_t)m.used;
	b->zero = 0;
	return b;
}

iw_view_u8 iw_block_bytes(const iw_block* b, iw_ref r)
{
	iw_view_u8 v = {NULL, 0};
	if (b == NULL || r.off > b->size || r.len > b->size - r.off) return v;
	v.p = (const uint8_t*)b + r.off;
	v.len = r.len;
	return v;
}

iw_string iw_block_string(const iw_block* b, iw_ref r)
{
	iw_string s = {NULL, 0};
	if (b == NULL || r.off >= b->size || r.len >= b->size - r.off) return s;
	const uint8_t* p = (const uint8_t*)b + r.off;
	if (p[r.len] != 0) return s;
	s.p = p;
	s.len = r.len;
	return s;
}

const void* iw_block_array(const iw_block* b, iw_ref r, size_t record_size, size_t record_align, size_t* count)
{
	IW_CHECK(record_size != 0 && record_align != 0 && (record_align & (record_align - 1)) == 0);
	*count = 0;
	if (b == NULL || r.off > b->size || r.len > b->size - r.off) return NULL;
	if (r.off % record_align != 0 || r.len % record_size != 0) return NULL;
	*count = r.len / record_size;
	return (const uint8_t*)b + r.off;
}

const iw_block* iw_block_check(iw_view_u8 bytes, uint32_t magic, uint32_t version)
{
	const iw_block* b;
	if (bytes.p == NULL || bytes.len < sizeof(iw_block) || ((uintptr_t)bytes.p & 7) != 0) return NULL;
	b = (const iw_block*)bytes.p;
	if (b->magic != magic || b->version != version || b->size != bytes.len || b->zero != 0) return NULL;
	return b;
}

void iw_block_free(const iw_block* b)
{
	iw_mem_free((void*)b);
}

/* ---- Slot pools -------------------------------------------------------------------------------------------------- */

/* The bytes of a slot as stored: stride bytes at the slot's place in its chunk. */
static uint8_t* iw_pool_raw(iw_pool* pool, uint32_t slot)
{
	IW_CHECK(slot < pool->fresh);
	const uint32_t chunk = slot / pool->per_chunk;
	IW_CHECK(chunk < pool->chunk_count);
	return pool->chunks[chunk] + (size_t)(slot % pool->per_chunk) * pool->stride;
}

bool iw_pool_init(iw_pool* pool, size_t slot_size, uint32_t per_chunk)
{
	size_t rounded;
	IW_CHECK(slot_size != 0 && per_chunk != 0);
	if (!iw_add_size(slot_size, 7, &rounded)) return false;
	pool->chunks = NULL;
	pool->chunk_cap = 0;
	pool->chunk_count = 0;
	pool->slot_size = slot_size;
	pool->stride = rounded & ~(size_t)7;
	pool->per_chunk = per_chunk;
	pool->fresh = 0;
	pool->free_head = IW_SLOT_NONE;
	pool->in_use = 0;
	return true;
}

void iw_pool_free(iw_pool* pool)
{
	for (uint32_t i = 0; i < pool->chunk_count; ++i) iw_mem_free(pool->chunks[i]);
	iw_mem_free(pool->chunks);
	pool->chunks = NULL;
	pool->chunk_cap = 0;
	pool->chunk_count = 0;
	pool->slot_size = 0;
	pool->stride = 0;
	pool->per_chunk = 0;
	pool->fresh = 0;
	pool->free_head = IW_SLOT_NONE;
	pool->in_use = 0;
}

/* Takes one more chunk, growing the chunk table first when it is full. Chunks never move: only the table does. */
static bool iw_pool_add_chunk(iw_pool* pool)
{
	if (pool->chunk_count == pool->chunk_cap)
	{
		if (pool->chunk_cap > UINT32_MAX / 2) return false;
		const uint32_t cap = pool->chunk_cap == 0 ? 8 : pool->chunk_cap * 2;
		size_t table_bytes;
		if (!iw_mul_size(cap, sizeof *pool->chunks, &table_bytes)) return false;
		uint8_t** table = (uint8_t**)iw_mem_alloc(table_bytes);
		if (table == NULL) return false;
		if (pool->chunk_count != 0) memcpy(table, pool->chunks, pool->chunk_count * sizeof *pool->chunks);
		iw_mem_free(pool->chunks);
		pool->chunks = table;
		pool->chunk_cap = cap;
	}
	size_t chunk_bytes;
	if (!iw_mul_size(pool->stride, pool->per_chunk, &chunk_bytes)) return false;
	uint8_t* chunk = (uint8_t*)iw_mem_alloc(chunk_bytes);
	if (chunk == NULL) return false;
	pool->chunks[pool->chunk_count++] = chunk;
	return true;
}

bool iw_pool_alloc(iw_pool* pool, uint32_t* slot)
{
	IW_CHECK(pool->per_chunk != 0);
	if (pool->free_head != IW_SLOT_NONE)
	{
		const uint32_t index = pool->free_head;
		uint8_t* raw = iw_pool_raw(pool, index);
		uint32_t next;
		memcpy(&next, raw, sizeof next);
		pool->free_head = next;
		memset(raw, 0, pool->slot_size);
		pool->in_use++;
		*slot = index;
		return true;
	}
	if (pool->fresh == IW_SLOT_NONE) return false;
	if (pool->fresh / pool->per_chunk == pool->chunk_count && !iw_pool_add_chunk(pool)) return false;
	*slot = pool->fresh++;
	pool->in_use++;
	return true;
}

void iw_pool_release(iw_pool* pool, uint32_t slot)
{
	uint8_t* raw = iw_pool_raw(pool, slot);
	IW_CHECK(pool->in_use != 0);
	memcpy(raw, &pool->free_head, sizeof pool->free_head);
	pool->free_head = slot;
	pool->in_use--;
}

iw_slice_u8 iw_pool_slot(iw_pool* pool, uint32_t slot)
{
	return iw_slice_u8_make(iw_pool_raw(pool, slot), pool->slot_size);
}
