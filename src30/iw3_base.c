// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: iw3_base.h's vocabulary: the allocator door, text in fixed buffers, the intern pool, growable arrays, the hash
// table, shared blocks and their slots, pictures, cancellation and the log. A shared block's count is the one thing
// written through a const pointer to it, here alone, as dd_block_free frees a const block.

#include "iw3_base.h"

#include "libdesktop/platform/app.h"
#include "libdesktop/platform/image.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/heap.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/sys/log.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/time.h"
#include "libdesktop/text/case.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/utf.h"

/* ---- The allocator ------------------------------------------------------------------------------------------- */

static uintptr_t installed_alloc;

const dd_allocator* iw3_alloc(void)
{
	const uintptr_t a = sys_atomic_load_uptr(&installed_alloc);
	return a != 0 ? (const dd_allocator*)a : sys_heap_allocator();
}

void iw3_alloc_use(const dd_allocator* alloc)
{
	sys_atomic_store_uptr(&installed_alloc, (uintptr_t)alloc);
}

const dd_allocator* iw3_alloc_process(void)
{
	return sys_heap_allocator();
}

/* ---- Text in fixed buffers ----------------------------------------------------------------------------------- */

/* The longest prefix of text, at most limit bytes, that ends on a character's boundary. */
static size_t utf8_fit(dd_string text, size_t limit)
{
	size_t n = text.len < limit ? text.len : limit;
	if (n < text.len)
	{
		while (n > 0 && txt_utf8_is_continuation(text.p[n]))
		{
			--n;
		}
	}
	return n;
}

dd_string iw3_text_copy(dd_slice_u8 out, dd_string text)
{
	LD_CHECK(out.p != NULL && out.len > 0);
	const size_t n = utf8_fit(text, out.len - 1);
	if (n > 0)
	{
		memmove(out.p, text.p, n);
	}
	out.p[n] = 0;
	return dd_string_make(out.p, n);
}

dd_string iw3_text_append(dd_slice_u8 out, dd_string text)
{
	LD_CHECK(out.p != NULL && out.len > 0);
	const dd_string have = iw3_text_of(dd_slice_u8_view(out));
	const size_t room = out.len - 1 - have.len;
	const size_t n = utf8_fit(text, room);
	if (n > 0)
	{
		memmove(out.p + have.len, text.p, n);
	}
	out.p[have.len + n] = 0;
	return dd_string_make(out.p, have.len + n);
}

dd_string iw3_text_of(dd_view_u8 buffer)
{
	size_t n = 0;
	while (n < buffer.len && buffer.p[n] != 0)
	{
		++n;
	}
	return dd_string_make(buffer.p, n);
}

bool iw3_text_ieq(dd_string a, dd_string b)
{
	return txt_icmp(a, b) == 0;
}

/* ---- Interned strings ---------------------------------------------------------------------------------------- */

enum
{
	INTERN_CHUNK = 256 * 1024,
	INTERN_FIRST_SLOTS = 4096
};

typedef struct intern_chunk
{
	struct intern_chunk* next;
	size_t size; /* the chunk's whole bytes, this header included */
	size_t used; /* bytes handed out after the header */
} intern_chunk;

typedef struct intern_slot
{
	uint64_t hash; /* 0: empty */
	const uint8_t* p;
	size_t len;
} intern_slot;

typedef struct intern_pool
{
	sys_mutex lock;
	intern_chunk* chunks; /* newest first: strings are taken from the first */
	intern_slot* slots;
	size_t capacity; /* slots, a power of two */
	size_t count;
	uint64_t bytes;
	bool failed_logged;
} intern_pool;

static intern_pool pool;

static uint64_t fnv1a(dd_view_u8 bytes)
{
	uint64_t h = UINT64_C(14695981039346656037);
	for (size_t i = 0; i < bytes.len; ++i)
	{
		h ^= bytes.p[i];
		h *= UINT64_C(1099511628211);
	}
	return h != 0 ? h : UINT64_C(0x9E3779B97F4A7C15);
}

/* Room for n bytes in the pool's newest chunk, taking a new chunk where it has none. Called under the lock. */
static uint8_t* pool_take(size_t n)
{
	intern_chunk* c = pool.chunks;
	if (c == NULL || c->size - sizeof(intern_chunk) - c->used < n)
	{
		size_t size = 0;
		if (!dd_add_size(n, sizeof(intern_chunk), &size))
		{
			return NULL;
		}
		if (size < INTERN_CHUNK)
		{
			size = INTERN_CHUNK;
		}
		c = (intern_chunk*)dd_alloc(iw3_alloc_process(), size);
		if (c == NULL)
		{
			return NULL;
		}
		c->next = pool.chunks;
		c->size = size;
		c->used = 0;
		pool.chunks = c;
		pool.bytes += (uint64_t)size;
	}
	uint8_t* at = (uint8_t*)c + sizeof(intern_chunk) + c->used;
	c->used += n;
	return at;
}

/* Doubles the slot table. Called under the lock. */
static bool pool_grow(void)
{
	const size_t capacity = pool.capacity == 0 ? (size_t)INTERN_FIRST_SLOTS : pool.capacity * 2;
	size_t bytes = 0;
	if (!dd_mul_size(capacity, sizeof(intern_slot), &bytes))
	{
		return false;
	}
	intern_slot* slots = (intern_slot*)dd_alloc(iw3_alloc_process(), bytes);
	if (slots == NULL)
	{
		return false;
	}
	memset(slots, 0, bytes);
	for (size_t i = 0; i < pool.capacity; ++i)
	{
		const intern_slot* old = &pool.slots[i];
		if (old->hash != 0)
		{
			size_t at = (size_t)old->hash & (capacity - 1);
			while (slots[at].hash != 0)
			{
				at = (at + 1) & (capacity - 1);
			}
			slots[at] = *old;
		}
	}
	if (pool.slots != NULL)
	{
		dd_free(iw3_alloc_process(), pool.slots, pool.capacity * sizeof(intern_slot));
	}
	pool.slots = slots;
	pool.capacity = capacity;
	return true;
}

dd_string iw3_intern(dd_string s)
{
	if (s.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	const uint64_t hash = fnv1a(dd_string_bytes(s));
	dd_string result = dd_string_make(NULL, 0);
	bool failed = false;
	sys_mutex_lock_exclusive(&pool.lock);
	if ((pool.count + 1) * 4 > pool.capacity * 3 && !pool_grow())
	{
		failed = true;
	}
	else
	{
		size_t at = (size_t)hash & (pool.capacity - 1);
		for (;;)
		{
			intern_slot* slot = &pool.slots[at];
			if (slot->hash == 0)
			{
				size_t n = 0;
				uint8_t* copy = dd_add_size(s.len, 1, &n) ? pool_take(n) : NULL;
				if (copy == NULL)
				{
					failed = true;
				}
				else
				{
					memcpy(copy, s.p, s.len);
					copy[s.len] = 0;
					slot->hash = hash;
					slot->p = copy;
					slot->len = s.len;
					pool.count += 1;
					result = dd_string_make(copy, s.len);
				}
				break;
			}
			if (slot->hash == hash && slot->len == s.len && memcmp(slot->p, s.p, s.len) == 0)
			{
				result = dd_string_make(slot->p, slot->len);
				break;
			}
			at = (at + 1) & (pool.capacity - 1);
		}
	}
	const bool log_failure = failed && !pool.failed_logged;
	if (log_failure)
	{
		pool.failed_logged = true;
	}
	sys_mutex_unlock_exclusive(&pool.lock);
	if (log_failure)
	{
		iw3_log(iw3_cs("iw3_intern"), iw3_cs("the interned strings' memory was refused"));
	}
	return result;
}

bool iw3_is_interned(dd_string s)
{
	if (s.len == 0)
	{
		return true;
	}
	bool found = false;
	sys_mutex_lock_shared(&pool.lock);
	for (const intern_chunk* c = pool.chunks; c != NULL && !found; c = c->next)
	{
		const uint8_t* first = (const uint8_t*)c + sizeof(intern_chunk);
		const uintptr_t at = (uintptr_t)s.p;
		found = at >= (uintptr_t)first && at + s.len <= (uintptr_t)(first + c->used);
	}
	sys_mutex_unlock_shared(&pool.lock);
	return found;
}

uint64_t iw3_intern_bytes(void)
{
	sys_mutex_lock_shared(&pool.lock);
	const uint64_t bytes = pool.bytes + (uint64_t)(pool.capacity * sizeof(intern_slot));
	sys_mutex_unlock_shared(&pool.lock);
	return bytes;
}

void iw3_intern_shutdown(void)
{
	sys_mutex_lock_exclusive(&pool.lock);
	intern_chunk* c = pool.chunks;
	while (c != NULL)
	{
		intern_chunk* next = c->next;
		dd_free(iw3_alloc_process(), c, c->size);
		c = next;
	}
	if (pool.slots != NULL)
	{
		dd_free(iw3_alloc_process(), pool.slots, pool.capacity * sizeof(intern_slot));
	}
	pool.chunks = NULL;
	pool.slots = NULL;
	pool.capacity = 0;
	pool.count = 0;
	pool.bytes = 0;
	sys_mutex_unlock_exclusive(&pool.lock);
}

/* ---- Growable arrays ----------------------------------------------------------------------------------------- */

void iw3_array_init(iw3_array* a, size_t stride)
{
	LD_CHECK(stride > 0);
	a->p = NULL;
	a->count = 0;
	a->capacity = 0;
	a->stride = stride;
	a->alloc = NULL;
}

dd_status iw3_array_reserve(iw3_array* a, size_t capacity)
{
	LD_CHECK(a->stride > 0);
	if (capacity <= a->capacity)
	{
		return DD_OK;
	}
	size_t grown = a->capacity < 8 ? 8 : a->capacity;
	while (grown < capacity)
	{
		if (!dd_mul_size(grown, 2, &grown))
		{
			grown = capacity;
			break;
		}
	}
	size_t bytes = 0;
	if (!dd_mul_size(grown, a->stride, &bytes))
	{
		return DD_TOO_LARGE;
	}
	const dd_allocator* alloc = a->alloc != NULL ? a->alloc : iw3_alloc();
	uint8_t* p = (uint8_t*)dd_alloc(alloc, bytes);
	if (p == NULL)
	{
		return DD_NO_MEMORY;
	}
	if (a->count > 0)
	{
		memcpy(p, a->p, a->count * a->stride);
	}
	if (a->p != NULL)
	{
		dd_free(a->alloc, a->p, a->capacity * a->stride);
	}
	a->p = p;
	a->capacity = grown;
	a->alloc = alloc;
	return DD_OK;
}

void* iw3_array_push(iw3_array* a)
{
	return iw3_array_insert(a, a->count);
}

void* iw3_array_insert(iw3_array* a, size_t index)
{
	LD_CHECK(index <= a->count);
	size_t need = 0;
	if (!dd_add_size(a->count, 1, &need) || iw3_array_reserve(a, need) != DD_OK)
	{
		return NULL;
	}
	uint8_t* at = a->p + index * a->stride;
	if (index < a->count)
	{
		memmove(at + a->stride, at, (a->count - index) * a->stride);
	}
	memset(at, 0, a->stride);
	a->count += 1;
	return at;
}

dd_status iw3_array_append(iw3_array* a, dd_view_u8 records)
{
	LD_CHECK(records.len % a->stride == 0);
	const size_t n = records.len / a->stride;
	if (n == 0)
	{
		return DD_OK;
	}
	size_t need = 0;
	if (!dd_add_size(a->count, n, &need))
	{
		return DD_TOO_LARGE;
	}
	const dd_status status = iw3_array_reserve(a, need);
	if (status != DD_OK)
	{
		return status;
	}
	memcpy(a->p + a->count * a->stride, records.p, records.len);
	a->count = need;
	return DD_OK;
}

void* iw3_array_at(const iw3_array* a, size_t index)
{
	LD_CHECK(index < a->count);
	return a->p + index * a->stride;
}

void* iw3_array_last(const iw3_array* a)
{
	return a->count > 0 ? a->p + (a->count - 1) * a->stride : NULL;
}

void iw3_array_remove(iw3_array* a, size_t index)
{
	iw3_array_remove_range(a, index, 1);
}

void iw3_array_remove_range(iw3_array* a, size_t index, size_t count)
{
	LD_CHECK(index <= a->count && count <= a->count - index);
	const size_t after = a->count - index - count;
	if (after > 0)
	{
		memmove(a->p + index * a->stride, a->p + (index + count) * a->stride, after * a->stride);
	}
	a->count -= count;
}

void iw3_array_clear(iw3_array* a)
{
	a->count = 0;
}

void iw3_array_free(iw3_array* a)
{
	if (a->p != NULL)
	{
		dd_free(a->alloc, a->p, a->capacity * a->stride);
	}
	a->p = NULL;
	a->count = 0;
	a->capacity = 0;
	a->alloc = NULL;
}

dd_status iw3_array_copy(iw3_array* dst, const iw3_array* src)
{
	LD_CHECK(dst->stride == src->stride);
	if (dst == src)
	{
		return DD_OK;
	}
	const dd_status status = iw3_array_reserve(dst, src->count);
	if (status != DD_OK)
	{
		return status;
	}
	if (src->count > 0)
	{
		memcpy(dst->p, src->p, src->count * src->stride);
	}
	dst->count = src->count;
	return DD_OK;
}

dd_view_u8 iw3_array_bytes(const iw3_array* a)
{
	return dd_view_u8_make(a->p, a->count * a->stride);
}

/* A stable merge sort of n records of stride bytes in data, through scratch of the same size. Bottom-up, so its depth
   is fixed whatever the input. */
static void merge_sort(uint8_t* data, uint8_t* scratch, size_t n, size_t stride, iw3_compare_fn* cmp, void* ctx)
{
	uint8_t* from = data;
	uint8_t* to = scratch;
	for (size_t width = 1; width < n; width *= 2)
	{
		for (size_t lo = 0; lo < n; lo += 2 * width)
		{
			const size_t mid = lo + width < n ? lo + width : n;
			const size_t hi = lo + 2 * width < n ? lo + 2 * width : n;
			size_t i = lo;
			size_t j = mid;
			size_t k = lo;
			while (i < mid && j < hi)
			{
				if (cmp(ctx, from + j * stride, from + i * stride) < 0)
				{
					memcpy(to + k * stride, from + j * stride, stride);
					++j;
				}
				else
				{
					memcpy(to + k * stride, from + i * stride, stride);
					++i;
				}
				++k;
			}
			if (i < mid)
			{
				memcpy(to + k * stride, from + i * stride, (mid - i) * stride);
				k += mid - i;
			}
			if (j < hi)
			{
				memcpy(to + k * stride, from + j * stride, (hi - j) * stride);
			}
		}
		uint8_t* t = from;
		from = to;
		to = t;
	}
	if (from != data)
	{
		memcpy(data, from, n * stride);
	}
}

dd_status iw3_array_sort(iw3_array* a, iw3_compare_fn* cmp, void* ctx)
{
	if (a->count < 2)
	{
		return DD_OK;
	}
	const size_t bytes = a->count * a->stride;
	const dd_allocator* alloc = iw3_alloc();
	uint8_t* scratch = (uint8_t*)dd_alloc(alloc, bytes);
	if (scratch == NULL)
	{
		return DD_NO_MEMORY;
	}
	merge_sort(a->p, scratch, a->count, a->stride, cmp, ctx);
	dd_free(alloc, scratch, bytes);
	return DD_OK;
}

typedef struct index_sort
{
	const uint8_t* records;
	size_t stride;
	iw3_compare_fn* cmp;
	void* ctx;
} index_sort;

static int32_t compare_indexes(void* ctx, const void* a, const void* b)
{
	const index_sort* s = (const index_sort*)ctx;
	uint32_t ia = 0;
	uint32_t ib = 0;
	memcpy(&ia, a, sizeof ia);
	memcpy(&ib, b, sizeof ib);
	return s->cmp(s->ctx, s->records + (size_t)ia * s->stride, s->records + (size_t)ib * s->stride);
}

dd_status iw3_sort_indexes(dd_slice_u32 order, dd_view_u8 records, size_t stride, iw3_compare_fn* cmp, void* ctx)
{
	if (order.len < 2)
	{
		return DD_OK;
	}
	LD_CHECK(stride > 0);
	for (size_t i = 0; i < order.len; ++i)
	{
		LD_CHECK(((size_t)order.p[i] + 1) * stride <= records.len);
	}
	const size_t bytes = order.len * sizeof(uint32_t);
	const dd_allocator* alloc = iw3_alloc();
	uint8_t* scratch = (uint8_t*)dd_alloc(alloc, bytes);
	if (scratch == NULL)
	{
		return DD_NO_MEMORY;
	}
	index_sort s = {records.p, stride, cmp, ctx};
	merge_sort((uint8_t*)order.p, scratch, order.len, sizeof(uint32_t), compare_indexes, &s);
	dd_free(alloc, scratch, bytes);
	return DD_OK;
}

/* ---- A hash table of 64-bit keys ----------------------------------------------------------------------------- */

void iw3_hash_init(iw3_hash* h)
{
	h->slots = NULL;
	h->capacity = 0;
	h->count = 0;
	h->alloc = NULL;
}

static size_t hash_home(uint64_t key, size_t capacity)
{
	/* Keys are often hashes already, but may be small indexes: mix them so neighbours spread. */
	uint64_t x = key;
	x ^= x >> 33;
	x *= UINT64_C(0xFF51AFD7ED558CCD);
	x ^= x >> 33;
	return (size_t)x & (capacity - 1);
}

static dd_status hash_resize(iw3_hash* h, size_t capacity)
{
	size_t bytes = 0;
	if (!dd_mul_size(capacity, sizeof(iw3_hash_slot), &bytes))
	{
		return DD_TOO_LARGE;
	}
	const dd_allocator* alloc = h->alloc != NULL ? h->alloc : iw3_alloc();
	iw3_hash_slot* slots = (iw3_hash_slot*)dd_alloc(alloc, bytes);
	if (slots == NULL)
	{
		return DD_NO_MEMORY;
	}
	memset(slots, 0, bytes);
	for (size_t i = 0; i < h->capacity; ++i)
	{
		if (h->slots[i].key != 0)
		{
			size_t at = hash_home(h->slots[i].key, capacity);
			while (slots[at].key != 0)
			{
				at = (at + 1) & (capacity - 1);
			}
			slots[at] = h->slots[i];
		}
	}
	if (h->slots != NULL)
	{
		dd_free(h->alloc, h->slots, h->capacity * sizeof(iw3_hash_slot));
	}
	h->slots = slots;
	h->capacity = capacity;
	h->alloc = alloc;
	return DD_OK;
}

bool iw3_hash_get(const iw3_hash* h, uint64_t key, uint64_t* value)
{
	LD_CHECK(key != 0);
	if (h->count == 0)
	{
		return false;
	}
	size_t at = hash_home(key, h->capacity);
	while (h->slots[at].key != 0)
	{
		if (h->slots[at].key == key)
		{
			if (value != NULL)
			{
				*value = h->slots[at].value;
			}
			return true;
		}
		at = (at + 1) & (h->capacity - 1);
	}
	return false;
}

dd_status iw3_hash_put(iw3_hash* h, uint64_t key, uint64_t value)
{
	LD_CHECK(key != 0);
	if ((h->count + 1) * 4 > h->capacity * 3)
	{
		const dd_status status = hash_resize(h, h->capacity == 0 ? 16 : h->capacity * 2);
		if (status != DD_OK)
		{
			return status;
		}
	}
	size_t at = hash_home(key, h->capacity);
	while (h->slots[at].key != 0 && h->slots[at].key != key)
	{
		at = (at + 1) & (h->capacity - 1);
	}
	if (h->slots[at].key == 0)
	{
		h->slots[at].key = key;
		h->count += 1;
	}
	h->slots[at].value = value;
	return DD_OK;
}

bool iw3_hash_remove(iw3_hash* h, uint64_t key)
{
	LD_CHECK(key != 0);
	if (h->count == 0)
	{
		return false;
	}
	const size_t mask = h->capacity - 1;
	size_t at = hash_home(key, h->capacity);
	while (h->slots[at].key != key)
	{
		if (h->slots[at].key == 0)
		{
			return false;
		}
		at = (at + 1) & mask;
	}
	/* Backward-shift deletion: move each later slot of the run back where its home allows. */
	size_t hole = at;
	size_t next = (hole + 1) & mask;
	while (h->slots[next].key != 0)
	{
		const size_t home = hash_home(h->slots[next].key, h->capacity);
		const bool between = hole <= next ? (home > hole && home <= next) : (home > hole || home <= next);
		if (!between)
		{
			h->slots[hole] = h->slots[next];
			hole = next;
		}
		next = (next + 1) & mask;
	}
	h->slots[hole].key = 0;
	h->slots[hole].value = 0;
	h->count -= 1;
	return true;
}

bool iw3_hash_next(const iw3_hash* h, size_t* cursor, uint64_t* key, uint64_t* value)
{
	while (*cursor < h->capacity)
	{
		const iw3_hash_slot* slot = &h->slots[*cursor];
		*cursor += 1;
		if (slot->key != 0)
		{
			if (key != NULL)
			{
				*key = slot->key;
			}
			if (value != NULL)
			{
				*value = slot->value;
			}
			return true;
		}
	}
	return false;
}

void iw3_hash_clear(iw3_hash* h)
{
	if (h->slots != NULL)
	{
		memset(h->slots, 0, h->capacity * sizeof(iw3_hash_slot));
	}
	h->count = 0;
}

void iw3_hash_free(iw3_hash* h)
{
	if (h->slots != NULL)
	{
		dd_free(h->alloc, h->slots, h->capacity * sizeof(iw3_hash_slot));
	}
	iw3_hash_init(h);
}

uint64_t iw3_hash_bytes(dd_view_u8 bytes)
{
	return fnv1a(bytes);
}

uint64_t iw3_hash_string(dd_string s)
{
	return fnv1a(dd_string_bytes(s));
}

uint64_t iw3_hash_string_nocase(dd_string s)
{
	uint64_t h = UINT64_C(14695981039346656037);
	size_t at = 0;
	while (at < s.len)
	{
		const uint32_t cp = txt_to_lower(txt_utf8_pop(s, &at));
		for (uint32_t shift = 0; shift < 32; shift += 8)
		{
			h ^= (uint64_t)((cp >> shift) & 0xFFu);
			h *= UINT64_C(1099511628211);
		}
	}
	return h != 0 ? h : UINT64_C(0x9E3779B97F4A7C15);
}

uint64_t iw3_hash_combine(uint64_t a, uint64_t b)
{
	const uint64_t h = a ^ (b + UINT64_C(0x9E3779B97F4A7C15) + (a << 6) + (a >> 2));
	return h != 0 ? h : UINT64_C(0x9E3779B97F4A7C15);
}

/* ---- Immutable blocks shared between threads ----------------------------------------------------------------- */

iw3_shared* iw3_shared_alloc(size_t size, uint32_t kind, iw3_shared_release_fn* release)
{
	LD_CHECK(size >= sizeof(iw3_shared));
	const dd_allocator* alloc = iw3_alloc();
	iw3_shared* s = (iw3_shared*)dd_alloc(alloc, size);
	if (s == NULL)
	{
		return NULL;
	}
	memset(s, 0, size);
	s->refs = 1;
	s->kind = kind;
	s->size = size;
	s->alloc = alloc;
	s->release = release;
	return s;
}

const iw3_shared* iw3_shared_retain(const iw3_shared* s)
{
	if (s != NULL)
	{
		/* The count is the one field written through a const block: here and in iw3_shared_release alone.
		   sys_atomic_add_u32 answers the count before the add. */
		iw3_shared* w = (iw3_shared*)(uintptr_t)s;
		const uint32_t before = sys_atomic_add_u32(&w->refs, 1);
		LD_CHECK(before > 0);
	}
	return s;
}

void iw3_shared_release(const iw3_shared* s)
{
	if (s == NULL)
	{
		return;
	}
	iw3_shared* w = (iw3_shared*)(uintptr_t)s;
	const uint32_t before = sys_atomic_add_u32(&w->refs, UINT32_MAX);
	LD_CHECK(before != 0);
	if (before == 1)
	{
		if (w->release != NULL)
		{
			w->release(w);
		}
		dd_free(w->alloc, w, w->size);
	}
}

/* The slots' locks: a spin lock per stripe, chosen by the slot's address. A slot's critical section is a load or a swap
   and one count, so a spin is shorter than a wait. */
enum
{
	SLOT_STRIPES = 64
};

static uint32_t slot_locks[SLOT_STRIPES];

static uint32_t* slot_lock_for(const iw3_shared_slot* slot)
{
	const uintptr_t a = (uintptr_t)slot;
	return &slot_locks[(a >> 4) % SLOT_STRIPES];
}

static void slot_lock(uint32_t* lock)
{
	for (;;)
	{
		uint32_t expected = 0;
		if (sys_atomic_compare_exchange_u32(lock, &expected, 1))
		{
			return;
		}
		sys_cpu_pause();
	}
}

static void slot_unlock(uint32_t* lock)
{
	sys_atomic_store_u32(lock, 0);
}

const iw3_shared* iw3_shared_slot_load(iw3_shared_slot* slot)
{
	uint32_t* lock = slot_lock_for(slot);
	slot_lock(lock);
	const iw3_shared* s = (const iw3_shared*)sys_atomic_load_uptr(&slot->p);
	(void)iw3_shared_retain(s);
	slot_unlock(lock);
	return s;
}

void iw3_shared_slot_store(iw3_shared_slot* slot, const iw3_shared* s)
{
	(void)iw3_shared_retain(s);
	uint32_t* lock = slot_lock_for(slot);
	slot_lock(lock);
	const iw3_shared* old = (const iw3_shared*)sys_atomic_exchange_uptr(&slot->p, (uintptr_t)s);
	slot_unlock(lock);
	iw3_shared_release(old);
}

bool iw3_shared_slot_replace(iw3_shared_slot* slot, const iw3_shared* expected, const iw3_shared* desired)
{
	uint32_t* lock = slot_lock_for(slot);
	slot_lock(lock);
	const bool match = (const iw3_shared*)sys_atomic_load_uptr(&slot->p) == expected;
	if (match)
	{
		(void)iw3_shared_retain(desired);
		sys_atomic_store_uptr(&slot->p, (uintptr_t)desired);
	}
	slot_unlock(lock);
	if (match)
	{
		iw3_shared_release(expected);
	}
	return match;
}

const iw3_bytes* iw3_bytes_make(dd_view_u8 bytes)
{
	size_t size = 0;
	if (!dd_add_size(sizeof(iw3_bytes), bytes.len, &size))
	{
		return NULL;
	}
	iw3_bytes* b = (iw3_bytes*)iw3_shared_alloc(size, IW3_SHARED_BYTES, NULL);
	if (b == NULL)
	{
		return NULL;
	}
	b->len = bytes.len;
	if (bytes.len > 0)
	{
		memcpy((uint8_t*)b + sizeof(iw3_bytes), bytes.p, bytes.len);
	}
	return b;
}

dd_view_u8 iw3_bytes_view(const iw3_bytes* b)
{
	if (b == NULL)
	{
		return dd_view_u8_make(NULL, 0);
	}
	LD_CHECK(b->shared.kind == IW3_SHARED_BYTES);
	return dd_view_u8_make(b->len > 0 ? (const uint8_t*)b + sizeof(iw3_bytes) : NULL, b->len);
}

void iw3_bytes_release(const iw3_bytes* b)
{
	iw3_shared_release(b != NULL ? &b->shared : NULL);
}

/* ---- Decoded pictures ---------------------------------------------------------------------------------------- */

iw3_image* iw3_image_create(dd_pixel_format format, int32_t width, int32_t height)
{
	if (width <= 0 || height <= 0)
	{
		return NULL;
	}
	size_t stride = 0;
	size_t pixels = 0;
	if (!dd_image_layout(format, width, height, &stride, &pixels))
	{
		return NULL;
	}
	size_t header = 0;
	size_t size = 0;
	if (!dd_align_size(sizeof(iw3_image), 16, &header) || !dd_add_size(header, pixels, &size))
	{
		return NULL;
	}
	iw3_image* image = (iw3_image*)iw3_shared_alloc(size, IW3_SHARED_IMAGE, NULL);
	if (image == NULL)
	{
		return NULL;
	}
	image->pixels.pixels = (uint8_t*)image + header;
	image->pixels.stride = (ptrdiff_t)stride;
	image->pixels.width = width;
	image->pixels.height = height;
	image->pixels.format = format;
	image->pixels.chroma = NULL;
	image->pixels.chroma_stride = 0;
	if (format == DD_PIXEL_NV12 || format == DD_PIXEL_P010)
	{
		image->pixels.chroma = image->pixels.pixels + stride * (size_t)height;
		image->pixels.chroma_stride = (ptrdiff_t)stride;
	}
	image->orientation = DD_ORIENTATION_TOP_LEFT;
	return image;
}

static void release_video_surface(iw3_shared* shared)
{
	pf_video_surface_destroy(((iw3_image*)shared)->video);
}

iw3_image* iw3_image_from_video(pf_video_surface* video, int32_t width, int32_t height)
{
	if (video == NULL)
	{
		return NULL;
	}
	iw3_image* image = (iw3_image*)iw3_shared_alloc(sizeof(iw3_image), IW3_SHARED_IMAGE, release_video_surface);
	if (image == NULL)
	{
		pf_video_surface_destroy(video);
		return NULL;
	}
	image->video = video;
	image->pixels.width = width;
	image->pixels.height = height;
	image->pixels.format = DD_PIXEL_BGRX8;
	image->orientation = DD_ORIENTATION_TOP_LEFT;
	return image;
}

iw3_image* iw3_image_copy(dd_image_view view)
{
	iw3_image* image = iw3_image_create(view.format, view.width, view.height);
	if (image == NULL)
	{
		return NULL;
	}
	const size_t row = (size_t)view.width * dd_pixel_bytes(view.format);
	for (int32_t y = 0; y < view.height; ++y)
	{
		memcpy(image->pixels.pixels + (size_t)y * (size_t)image->pixels.stride,
		       view.pixels + (ptrdiff_t)y * view.stride, row);
	}
	if (view.format == DD_PIXEL_NV12 || view.format == DD_PIXEL_P010)
	{
		const uint8_t* chroma = view.chroma != NULL ? view.chroma : view.pixels + view.stride * view.height;
		const ptrdiff_t chroma_stride = view.chroma != NULL ? view.chroma_stride : view.stride;
		const int32_t rows = (view.height + 1) / 2;
		const size_t chroma_row = view.format == DD_PIXEL_NV12 ? (size_t)((view.width + 1) / 2) * 2
		                                                       : (size_t)((view.width + 1) / 2) * 4;
		for (int32_t y = 0; y < rows; ++y)
		{
			memcpy(image->pixels.chroma + (size_t)y * (size_t)image->pixels.chroma_stride,
			       chroma + (ptrdiff_t)y * chroma_stride, chroma_row);
		}
	}
	image->orientation = view.orientation;
	image->matrix = view.matrix;
	image->siting = view.siting;
	image->limited_range = view.limited_range;
	return image;
}

iw3_image* iw3_image_reuse(const iw3_image* existing, dd_pixel_format format, int32_t width, int32_t height)
{
	if (existing != NULL && existing->shared.kind == IW3_SHARED_IMAGE && existing->video == NULL &&
	    sys_atomic_load_u32(&existing->shared.refs) == 1u && existing->pixels.format == format &&
	    existing->pixels.width == width && existing->pixels.height == height)
	{
		iw3_image* reused = (iw3_image*)(uintptr_t)existing;
		reused->orientation = DD_ORIENTATION_NONE;
		reused->matrix = DD_YUV_DEFAULT;
		reused->siting = DD_CHROMA_CENTRE;
		reused->limited_range = false;
		reused->timestamp = 0;
		return reused;
	}
	return iw3_image_create(format, width, height);
}

dd_image_view iw3_image_view(const iw3_image* image)
{
	dd_image_view v;
	memset(&v, 0, sizeof v);
	if (image == NULL)
	{
		return v;
	}
	LD_CHECK(image->shared.kind == IW3_SHARED_IMAGE);
	if (image->video != NULL)
	{
		const dd_image_view* read = pf_video_surface_read(image->video);
		if (read == NULL)
		{
			return v;
		}
		v = *read;
	}
	else
	{
		v = dd_image_slice_view(image->pixels);
	}
	v.orientation = image->orientation;
	v.matrix = image->matrix;
	v.siting = image->siting;
	v.limited_range = image->limited_range;
	return v;
}

const iw3_image* iw3_image_retain(const iw3_image* image)
{
	(void)iw3_shared_retain(image != NULL ? &image->shared : NULL);
	return image;
}

void iw3_image_release(const iw3_image* image)
{
	iw3_shared_release(image != NULL ? &image->shared : NULL);
}

/* ---- Cancellation by generation ------------------------------------------------------------------------------ */

uint32_t iw3_cancel_begin(iw3_cancel* c)
{
	/* sys_atomic_add_u32 answers the generation before the add. */
	return sys_atomic_add_u32(&c->generation, 1) + 1u;
}

uint32_t iw3_cancel_current(const iw3_cancel* c)
{
	return sys_atomic_load_u32(&c->generation);
}

bool iw3_cancelled(const iw3_cancel* c, uint32_t generation)
{
	return iw3_cancel_current(c) != generation;
}

/* ---- The log ------------------------------------------------------------------------------------------------- */

void iw3_log(dd_string context, dd_string message)
{
	sys_log* log = pf_log();
	if (log != NULL)
	{
		sys_log_write(log, SYS_LOG_MESSAGE, context, message);
	}
}

void iw3_log_once(dd_string context, dd_string message)
{
	sys_log* log = pf_log();
	if (log != NULL)
	{
		sys_log_write(log, SYS_LOG_ONCE, context, message);
	}
}

void iw3_set_log_observer(iw3_log_observer_fn fn, void* ctx)
{
	sys_log* log = pf_log();
	if (log != NULL)
	{
		sys_log_set_observer(log, (sys_log_observer_fn)fn, ctx);
	}
}

/* ---- Small numeric helpers ----------------------------------------------------------------------------------- */

int64_t iw3_mul_div(int64_t value, int64_t numerator, int64_t denominator)
{
	if (denominator == 0)
	{
		return 0;
	}
	const double r = (double)value * (double)numerator / (double)denominator;
	return (int64_t)(r < 0.0 ? r - 0.5 : r + 0.5);
}

uint64_t iw3_now_ms(void)
{
	return sys_monotonic_ns() / UINT64_C(1000000);
}

uint8_t iw3_path_separator(void)
{
	return sys_environment_facts_now().family == SYS_FAMILY_WINDOWS ? (uint8_t)'\\' : (uint8_t)'/';
}

dd_string iw3_path_combine(dd_string folder, dd_string name, dd_slice_u8 out)
{
	const bool ends_in_separator = folder.len != 0 &&
	                               (folder.p[folder.len - 1] == '\\' || folder.p[folder.len - 1] == '/');
	const size_t separator = folder.len != 0 && !ends_in_separator ? 1u : 0u;
	if (out.p == NULL || folder.len + separator + name.len >= out.len)
	{
		if (out.p != NULL && out.len != 0)
		{
			out.p[0] = 0;
		}
		return dd_string_make(NULL, 0);
	}
	size_t at = 0;
	if (folder.len != 0)
	{
		memcpy(out.p, folder.p, folder.len);
		at = folder.len;
	}
	if (separator != 0)
	{
		out.p[at++] = iw3_path_separator();
	}
	if (name.len != 0)
	{
		memcpy(out.p + at, name.p, name.len);
		at += name.len;
	}
	out.p[at] = 0;
	return dd_string_make(out.p, at);
}

dd_string iw3_path_stem(dd_string path)
{
	const dd_string name = sys_path_file_name(path);
	size_t dot = name.len;
	while (dot > 0 && name.p[dot - 1] != '.')
	{
		--dot;
	}
	if (dot <= 1)
	{
		return name;
	}
	return dd_string_make(name.p, dot - 1);
}
