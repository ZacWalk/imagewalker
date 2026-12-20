/* The foundation's unit checks, run through the in-app harness (iw_test.h): the base's arenas, the slot pool, packed
   blocks, the byte reader and writer, the text conversions and comparisons, and the rule that reads /test. Built as
   iw2x_unit, which links the foundation alone. */

#include "iw_test.h"

#include <stdint.h>

#define IW_UNIT_MAGIC 0x55544E49u /* "INTU" in little-endian bytes: any value that names this test's block */
#define IW_UNIT_VERSION 3u

typedef struct iw_unit_draft
{
	iw_string text;
	uint32_t count;
} iw_unit_draft;

typedef struct iw_unit_result
{
	iw_block header;
	iw_ref text;
	iw_ref values;
	uint32_t count;
} iw_unit_result;

static void iw_unit_layout(iw_packer* p, const void* draft_v)
{
	const iw_unit_draft* draft = draft_v;
	const iw_ref root = iw_pack_space(p, sizeof(iw_unit_result), 8);
	const iw_ref text = iw_pack_string(p, draft->text);
	const iw_ref values = iw_pack_array(p, draft->count, sizeof(uint32_t), 4);
	iw_unit_result* result = iw_packer_at(p, root);
	if (result != NULL)
	{
		result->text = text;
		result->values = values;
		result->count = draft->count;
	}
	uint32_t* at = iw_packer_at(p, values);
	for (uint32_t i = 0; at != NULL && i < draft->count; ++i) at[i] = i * 3;
}

static void iw_unit_arena_allocates_zeroed_and_aligned(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena_init_growable(&arena, 64);
	uint8_t* p = iw_arena_alloc(&arena, 24, 16);
	IW_TEST_CHECK(ctx, p != NULL);
	IW_TEST_CHECK(ctx, ((uintptr_t)p & 15) == 0);
	bool zero = true;
	for (size_t i = 0; p != NULL && i < 24; ++i) zero = zero && p[i] == 0;
	IW_TEST_CHECK(ctx, zero);
	iw_arena_free(&arena);
}

static void iw_unit_arena_grows_by_chunks_and_restores(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena_init_growable(&arena, 128);
	const iw_arena_mark start = iw_arena_save(&arena);
	uint8_t* first = iw_arena_alloc(&arena, 100, 1);
	uint8_t* second = iw_arena_alloc(&arena, 100, 1);
	IW_TEST_CHECK(ctx, first != NULL && second != NULL);
	IW_TEST_CHECK(ctx, arena.chunks != NULL);
	if (first != NULL) first[0] = 7;
	IW_TEST_CHECK(ctx, first != NULL && first[0] == 7);
	iw_arena_restore(&arena, start);
	IW_TEST_CHECK(ctx, arena.chunks == start.chunks);
	IW_TEST_CHECK(ctx, !arena.failed);
	iw_arena_free(&arena);
}

static void iw_unit_fixed_arena_refuses_past_its_end(iw_check_ctx* ctx)
{
	uint8_t storage[32];
	iw_arena arena;
	iw_arena_init(&arena, iw_slice_u8_make(storage, sizeof storage));
	const iw_arena_mark start = iw_arena_save(&arena);
	IW_TEST_CHECK(ctx, iw_arena_alloc(&arena, 24, 8) != NULL);
	IW_TEST_CHECK(ctx, iw_arena_alloc(&arena, 16, 8) == NULL);
	IW_TEST_CHECK(ctx, arena.failed);
	iw_arena_restore(&arena, start);
	IW_TEST_CHECK(ctx, !arena.failed && arena.used == 0);
	iw_arena_free(&arena);
}

static void iw_unit_pool_reuses_released_slots_and_never_moves_them(iw_check_ctx* ctx)
{
	iw_pool pool;
	IW_TEST_CHECK(ctx, iw_pool_init(&pool, 10, 4));
	uint32_t a = IW_SLOT_NONE;
	uint32_t b = IW_SLOT_NONE;
	uint32_t c = IW_SLOT_NONE;
	IW_TEST_CHECK(ctx, iw_pool_alloc(&pool, &a) && iw_pool_alloc(&pool, &b) && iw_pool_alloc(&pool, &c));
	IW_TEST_CHECK_EQ(ctx, a, 0u);
	IW_TEST_CHECK_EQ(ctx, b, 1u);
	IW_TEST_CHECK_EQ(ctx, c, 2u);
	IW_TEST_CHECK_EQ(ctx, iw_pool_slot(&pool, a).len, 10u);

	uint8_t* first = iw_pool_slot(&pool, a).p;
	first[9] = 0x5A;
	iw_pool_release(&pool, b);
	uint32_t d = IW_SLOT_NONE;
	IW_TEST_CHECK(ctx, iw_pool_alloc(&pool, &d));
	IW_TEST_CHECK_EQ(ctx, d, b);
	IW_TEST_CHECK_EQ(ctx, iw_pool_slot(&pool, d).p[9], 0u);

	for (uint32_t i = 0; i < 20; ++i)
	{
		uint32_t extra = IW_SLOT_NONE;
		IW_TEST_CHECK(ctx, iw_pool_alloc(&pool, &extra));
	}
	IW_TEST_CHECK(ctx, iw_pool_slot(&pool, a).p == first);
	IW_TEST_CHECK_EQ(ctx, first[9], 0x5A);
	IW_TEST_CHECK_EQ(ctx, pool.in_use, 23u);
	iw_pool_free(&pool);
}

static void iw_unit_packed_block_round_trips(iw_check_ctx* ctx)
{
	const iw_unit_draft draft = {IW_STR("three values"), 3};
	const iw_block* block = iw_pack(iw_unit_layout, &draft, IW_UNIT_MAGIC, IW_UNIT_VERSION);
	IW_TEST_CHECK(ctx, block != NULL);
	if (block == NULL) return;
	const iw_unit_result* result = (const iw_unit_result*)block;
	IW_TEST_CHECK(ctx, iw_string_eq(iw_block_string(block, result->text), IW_STR("three values")));
	size_t count = 0;
	const uint32_t* values = iw_block_array(block, result->values, sizeof(uint32_t), 4, &count);
	IW_TEST_CHECK_EQ(ctx, count, 3u);
	IW_TEST_CHECK(ctx, values != NULL && values[2] == 6);
	IW_TEST_CHECK(ctx, iw_block_check(iw_view_u8_make((const uint8_t*)block, block->size), IW_UNIT_MAGIC,
	                                  IW_UNIT_VERSION) == block);
	IW_TEST_CHECK(ctx, iw_block_check(iw_view_u8_make((const uint8_t*)block, block->size), IW_UNIT_MAGIC, 4) == NULL);
	IW_TEST_CHECK(ctx, iw_block_string(block, (iw_ref){0xFFFFFFF0u, 8}).p == NULL);
	iw_block_free(block);
}

static void iw_unit_reader_and_writer_stop_at_the_ends(iw_check_ctx* ctx)
{
	const uint8_t bytes[] = {0x34, 0x12, 0x00, 0x00, 0x01};
	iw_reader reader = iw_reader_make(iw_view_u8_make(bytes, sizeof bytes));
	IW_TEST_CHECK_EQ(ctx, iw_read_u16le(&reader), 0x1234u);
	IW_TEST_CHECK_EQ(ctx, iw_read_u16be(&reader), 0u);
	IW_TEST_CHECK(ctx, !reader.failed);
	IW_TEST_CHECK_EQ(ctx, iw_read_u32le(&reader), 0u);
	IW_TEST_CHECK(ctx, reader.failed);

	uint8_t out[4];
	iw_writer writer = iw_writer_make(iw_slice_u8_make(out, sizeof out));
	iw_write_u32be(&writer, 0x0A0B0C0Du);
	IW_TEST_CHECK(ctx, !writer.failed && out[0] == 0x0A && out[3] == 0x0D);
	iw_write_u8(&writer, 1);
	IW_TEST_CHECK(ctx, writer.failed);
}

static void iw_unit_text_compares_and_converts(iw_check_ctx* ctx)
{
	IW_TEST_CHECK(ctx, iw_wstring_eq_ci(IW_WSTR("ImageWalker"), IW_WSTR("imagewalker")));
	IW_TEST_CHECK(ctx, !iw_wstring_eq(IW_WSTR("ImageWalker"), IW_WSTR("imagewalker")));

	/* "ImageWalker" then a copyright sign and a right single quotation mark, as UTF-8 bytes. */
	static const uint8_t utf8[] = "ImageWalker \xC2\xA9 Zac \xE2\x80\x99s";
	const iw_string text = {utf8, sizeof utf8 - 1};
	iw_arena arena;
	iw_arena_init_growable(&arena, 0);
	const iw_wstring wide = iw_utf8_to_wide(&arena, text);
	IW_TEST_CHECK(ctx, wide.p != NULL);
	if (wide.p != NULL)
	{
		IW_TEST_CHECK_EQ(ctx, wide.p[12], 0x00A9);
		IW_TEST_CHECK_EQ(ctx, wide.p[wide.len - 2], 0x2019);
		IW_TEST_CHECK_EQ(ctx, wide.p[wide.len], 0);
	}
	IW_TEST_CHECK(ctx, iw_string_eq(iw_wide_to_utf8(&arena, wide), text));
	const iw_wstring copy = iw_arena_wstring(&arena, IW_WSTR("ImageWalker"));
	IW_TEST_CHECK(ctx, copy.p != NULL && copy.p[copy.len] == 0 && iw_wstring_eq(copy, IW_WSTR("ImageWalker")));
	iw_arena_free(&arena);
}

static void iw_unit_wide_buffer_cuts_and_upper_cases(iw_check_ctx* ctx)
{
	wchar_t storage[4];
	iw_wbuf buffer = iw_wbuf_make((iw_wslice){storage, sizeof storage / sizeof storage[0]});
	iw_wbuf_add(&buffer, IW_WSTR("abcdef"));
	IW_TEST_CHECK_EQ(ctx, buffer.len, 3u);
	IW_TEST_CHECK(ctx, buffer.truncated);
	IW_TEST_CHECK_EQ(ctx, storage[3], 0);
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_wbuf_text(&buffer), IW_WSTR("abc")));
	iw_wslice_upper((iw_wslice){storage, 3});
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_wbuf_text(&buffer), IW_WSTR("ABC")));
}

static void iw_unit_test_switch_is_a_whole_token_outside_quotes(iw_check_ctx* ctx)
{
	IW_TEST_CHECK(ctx, iw_test_requested(IW_WSTR("ImageWalker.exe /test")));
	IW_TEST_CHECK(ctx, iw_test_requested(IW_WSTR("\"ImageWalker.exe\" -TEST")));
	IW_TEST_CHECK(ctx, iw_test_requested(IW_WSTR("\"C:\\a b\\x.jpg\" /test")));
	IW_TEST_CHECK(ctx, !iw_test_requested(IW_WSTR("\"C:\\photos\\/test\\x.jpg\"")));
	IW_TEST_CHECK(ctx, !iw_test_requested(IW_WSTR("ImageWalker.exe /testing")));
	IW_TEST_CHECK(ctx, !iw_test_requested(IW_WSTR("ImageWalker.exe C:\\test\\photo.jpg")));
	IW_TEST_CHECK(ctx, !iw_test_requested(IW_WSTR("ImageWalker.exe folder-test")));
}

static const iw_test_case iw_unit_cases[] = {
	{"arena allocates zeroed and aligned", iw_unit_arena_allocates_zeroed_and_aligned},
	{"arena grows by chunks and restores", iw_unit_arena_grows_by_chunks_and_restores},
	{"fixed arena refuses past its end", iw_unit_fixed_arena_refuses_past_its_end},
	{"pool reuses released slots and never moves them", iw_unit_pool_reuses_released_slots_and_never_moves_them},
	{"packed block round trips", iw_unit_packed_block_round_trips},
	{"reader and writer stop at the ends", iw_unit_reader_and_writer_stop_at_the_ends},
	{"text compares and converts", iw_unit_text_compares_and_converts},
	{"wide buffer cuts and upper-cases", iw_unit_wide_buffer_cuts_and_upper_cases},
	{"test switch is a whole token outside quotes", iw_unit_test_switch_is_a_whole_token_outside_quotes},
};

static const iw_test_suite iw_unit_foundation = IW_TEST_SUITE("foundation", iw_unit_cases);

static const iw_test_suite* const iw_unit_suites[] = {
	&iw_unit_foundation,
};

int main(void)
{
	return iw_test_run(iw_unit_suites, sizeof iw_unit_suites / sizeof iw_unit_suites[0],
	                   IW_WSTR("ImageWalker 2.x foundation"));
}
