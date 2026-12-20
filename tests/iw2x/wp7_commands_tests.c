/* WP7 command table checks: the rows of the running release's table are the legacy's, row for row. The golden
   (IW2X_GOLDEN_DIR/frame/commands-NN.txt) is the dump of AppCommands.cpp's s_commands, lines 14 to 261, made by a
   source-derived dump script that is not in the repository: each row's image, ID, update flags, toolbar style and
   string. A command that nothing claims is disabled and unchecked. */

#include "wp7_fixture.h"

#include "iw_commands.h"

static void wp7_commands_match_legacy_rows(iw_check_ctx* ctx)
{
	static char golden[WP7_GOLDEN_BYTES];
	size_t length = 0;
	size_t cursor = 0;
	size_t row = 0;
	wp6_text line;

	if (!wp7_golden_read("commands", golden, sizeof golden, &length))
	{
		iw_test_fail(ctx, "commands golden could not be read from IW2X_GOLDEN_DIR/frame", __FILE__, __LINE__);
		return;
	}
	IW_TEST_CHECK_EQ(ctx, iw_command_count(), (size_t)95);
	while (wp6_next_line(golden, length, &cursor, &line))
	{
		char actual[128];
		char message[384];
		const iw_command* command;
		if (line.len == 0 || line.p[0] == '#') continue;
		command = iw_command_at(row);
		if (command == NULL) break;
		(void)snprintf(actual, sizeof actual, "row %zu image=%d id=%u update=%u style=%u string=%d", row,
		               command->image, command->id, command->update, (unsigned)command->style, command->string_id);
		if (!wp6_text_is(line, actual))
		{
			(void)snprintf(message, sizeof message, "row %zu: legacy \"%.*s\", table \"%s\"", row, (int)line.len,
			               line.p, actual);
			iw_test_fail(ctx, message, __FILE__, __LINE__);
		}
		++row;
	}
	IW_TEST_CHECK_EQ(ctx, row, iw_command_count());
}

static void wp7_commands_unclaimed_command_is_disabled_and_unchecked(iw_check_ctx* ctx)
{
	bool enabled = true;
	bool checked = true;
	if (!wp7_frame_open())
	{
		iw_test_fail(ctx, "the main window could not be created", __FILE__, __LINE__);
		return;
	}
	iw_command_state(1u, &enabled, &checked);
	IW_TEST_CHECK(ctx, !enabled && !checked);
	iw_frame_destroy();
}

static const iw_test_case iw2x_wp7_commands_cases[] = {
	{"TableMatchesTheLegacyRowForRow", wp7_commands_match_legacy_rows},
	{"UnclaimedCommandIsDisabledAndUnchecked", wp7_commands_unclaimed_command_is_disabled_and_unchecked},
};

const iw_test_suite iw2x_wp7_commands = IW_TEST_SUITE("commands", iw2x_wp7_commands_cases);
