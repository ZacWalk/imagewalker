# ImageWalker 3.0 MCP server

`imagewalker30 -mcp [-profile:<folder>] [<folder-or-file>]` serves ImageWalker
3.0 over the Model Context Protocol (MCP) on stdin and stdout so an agent can
browse folders, inspect photo/video/audio metadata, select and compare items,
preview and run reviewed batch tasks (Convert, Batch Rename, Edit), drive
playback and take screenshots. The shared protocol, switches, generic window
tools, `-tool:` mode and Python client belong to
[libdesktop's docs/mcp.md](../../libdesktop/docs/mcp.md).

## Configuration

Register `imagewalker30.exe` (or `build/<preset>/exe/imagewalker30` on Linux/macOS) as a
stdio MCP server. Pass `-profile:<folder>` to keep session settings separate
from your personal profile, and optionally pass a starting folder. The session
reads `imagewalker30.ini` in that folder and keeps setting changes in memory.
If it cannot open the requested profile, it stops instead of using the normal
one. On Linux/macOS a leading `/` starts an absolute path, not an option.

**VS Code (`.vscode/mcp.json`):**

```json
{
  "servers": {
    "imagewalker": {
      "type": "stdio",
      "command": "C:\\path\\to\\imagewalker30.exe",
      "args": ["-mcp", "-mcp-allow:capture", "-profile:C:\\Temp\\iw30-agent"]
    }
  }
}
```

**GitHub Copilot CLI (`%USERPROFILE%\.copilot\mcp-config.json`), Claude Desktop or Cursor:**

```json
{
  "mcpServers": {
    "imagewalker": {
      "type": "stdio",
      "command": "C:\\path\\to\\imagewalker30.exe",
      "args": ["-mcp", "-mcp-allow:capture", "-profile:C:\\Temp\\iw30-agent"]
    }
  }
}
```

Add `write` to `-mcp-allow` when you want the agent to run file operations,
tasks (`task_run`), saves or `ui_act`/`ui_input`. Pass `-mcp-ui:visible` to
watch the window on the desktop.

## Permission tiers

| Tier | Allows in ImageWalker 3.0 |
|------|---------------------------|
| (none) | `status`, `help`, `ui_state`, `ui_controls`, `command_list`, `command_run` (navigation, views, zoom, playback, `favorite`, `verbose_metadata`, `pin`, `split_compare`, media filters, opening tasks, closing tasks), `navigate`, `select`, `item_info`, `task_state`, `task_set`, cancelling dialogs/menus, `diagnostics`, `log_read` |
| `write` | File operations and clipboard (`copy`, `cut`, `paste`, `rename`, `delete`, `copy_to_folder`, `move_to_folder`, `rotate_left`, `rotate_right`, `undo`, `task_run`, `*save*`), dialog buttons other than Cancel, `ui_act`, `ui_input` |
| `capture` | `screenshot` (window, dialog, or other-screen presentation) |
| `network` | `check_for_updates` |
| `launch` | `open_with`, `open_with_menu`, `show_in_folder`, `help` |
| Refused | `exit`, `close_window` (left to a user watching `-mcp-ui:visible`), `new_version` |

## Application tools

| Tool | Tier | Window needed | Purpose |
|------|------|---------------|---------|
| `navigate` | `read` | Yes | Opens a folder (or a file's folder with the file selected and shown) and answers once scanning/decoding settles |
| `select` | `read` | Yes | Selects items in the current folder by file name; `open: true` activates the first as a double-click does |
| `item_info` | `read` | No | Reads file size, upright dimensions, colour profile, EXIF/camera/lens, GPS, rating, keywords and audio/video metadata for `path` (or the first selected item when omitted) |
| `task_state` | `read` | Yes | Reads the open Convert, Rename or Edit task: title, status, commands, panel controls and values, plus paginated `plan_rows` (`source`, `destination`, `state`, `change`, `replace`, `detail`) |
| `task_set` | `read` | Yes | Sets a control in the open task panel by `label` and `value` (changes no files until `command_run task_run`) |

`ui_state` reports `folder`, `view`, `display` (`photo`, `player`, `comparison`,
`summary`, etc.), `fullscreen`, `folder_tree`, `mode_bar`, `photos_only`,
`favorite`, `verbose_metadata`, `split_compare`, `pinned`, `appearance`, `scanning`,
`status`, `items`, `shown`, `selected`, `selection`, `focused`, `shown_picture`,
`slideshow`, `zoom`, `other_screen`, `media`, `playback` and active `task`.

## Example workflows

**Review a batch conversion or rename before modifying files:**

1. Call `navigate` (`path="C:\\Photos\\Trip"`), `select` (`names=["IMG_01.jpg", "IMG_02.jpg"]`), and `command_run` (`command="convert"` or `"batch_rename"`).
2. Configure options with `task_set`, then inspect `task_state`'s `plan_rows`, `collisions` and `can_run`.
3. With `-mcp-allow:write`, call `command_run` (`command="task_run"`) to execute the reviewed plan.

**Inspect photo metadata from the command line without opening a window:**

```powershell
& .\exe\imagewalker30.exe -tool:item_info path=C:\Photos\IMG_01.jpg 2>&1 | Out-Host
```

## Testing

```powershell
.\dd.ps1 test-app iw30   # Debug, then Release: every test labelled iw30, imagewalker30-agent and imagewalker30-mcp among them
```

`imagewalker30-agent` runs libdesktop's smoke test and `imagewalker30-mcp`
([tools/test_iw30_mcp.py](../tools/test_iw30_mcp.py)) exercises read-only and
write sessions end to end (`navigate`, `select`, `item_info`, `task_state`
including `plan_rows`, `task_set`, dialogs, menus, zoom and file workflows).
