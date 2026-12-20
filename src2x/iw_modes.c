/* ImageWalker 2.0, 2.2 and 2.3 in C: the mode selectors' shared hooks (iw_modes.h). */

#include "iw_modes.h"

#include <stddef.h>

static iw_modes_hooks selector;

void iw_modes_register(const iw_modes_hooks* hooks)
{
	selector = hooks != NULL ? *hooks : (iw_modes_hooks){0};
}

void iw_modes_layout(RECT* client)
{
	if (selector.layout != NULL && client != NULL)
	{
		selector.layout(client);
	}
}

void iw_modes_apply_state(uint32_t id, bool enabled, bool checked)
{
	if (selector.apply_state != NULL)
	{
		selector.apply_state(id, enabled, checked);
	}
}

void iw_modes_favourites_changed(void)
{
	if (selector.favourites_changed != NULL)
	{
		selector.favourites_changed();
	}
}
