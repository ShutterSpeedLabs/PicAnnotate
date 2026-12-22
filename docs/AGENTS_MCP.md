<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Using PicAnnotate with AI agents (MCP)

PicAnnotate has a [Model Context Protocol](https://modelcontextprotocol.io)
server built in. An agent such as Claude can open images and videos, draw and
check labels, follow objects, run the models, and export datasets. It works in
the window you have open, so you see each change, and Undo takes it back.

## Turn it on

1. In PicAnnotate, open **AI > Agents (MCP)**.
2. Tick **Let agents use PicAnnotate**.
3. Add the folders agents may use. They cannot open, save or export anywhere
   else, and a project of yours that lies outside them stays closed to them.
4. Pick your agent under **Connect an agent** and copy what it shows.

Agents do not ask before each step. Work that Undo cannot bring back needs an
explicit argument from the agent (`overwrite`, `replace_previous`,
`discard_unsaved`), but no click from you.

## Connect

| Agent | How |
|---|---|
| Claude Code | `claude mcp add --scope user picannotate -- "C:\path\PicAnnotate.exe" --mcp-stdio` |
| Claude Desktop | Settings > Developer > Edit Config, then the JSON below |
| Cursor | The JSON below as `.cursor/mcp.json` |
| VS Code | `.vscode/mcp.json`, with `servers` instead of `mcpServers` |
| Anything else | `http://127.0.0.1:47800/mcp` (Streamable HTTP) with the header `Authorization: Bearer <key>` |

```json
{
  "mcpServers": {
    "picannotate": {
      "command": "C:\\path\\PicAnnotate.exe",
      "args": ["--mcp-stdio"]
    }
  }
}
```

`--mcp-stdio` connects to the open window, and opens one if there is none.
`--mcp-headless` instead gives the agent its own PicAnnotate with no window, for
batch jobs nobody needs to watch.

**From other PCs**, tick *Accept agents on other PCs* and use the address and
key the dialog shows. The connection is not encrypted, so use it only on a
network you trust, or through an SSH tunnel or VPN. Windows may ask whether to
let PicAnnotate through its firewall.

`PicAnnotate.exe` must start on its own, without Qt on the PATH: run
`windeployqt` on it once (see `docs/BUILDING_MINGW.md`), and copy
`qoffscreen.dll` from Qt's `plugins\platforms` into its `platforms` folder for
`--mcp-headless`.

## What agents can do

| Area | Tools |
|---|---|
| Project | `get_state`, `open_source`, `save_project`, `import_dataset`, `export_dataset`, `create_dataset`, `undo`, `redo` |
| Frames | `get_image`, `list_frames`, `go_to_frame`, `set_frame_status`, `set_image_texts` |
| Classes | `add_class`, `edit_class`, `remove_class`, `list_skeletons`, `add_skeleton` |
| Shapes | `get_annotations`, `add_shapes`, `edit_shapes`, `delete_shapes`, `copy_shapes`, `convert_box_polygons` |
| Video | `list_tracks`, `track_object`, `edit_track` |
| Models | `run_detection`, `get_predictions`, `resolve_predictions`, `segment_object`, `classify_shapes`, `list_models`, `manage_model` |
| Window and settings | `control_window`, `see_window`, `get_settings`, `change_settings`, `list_commands`, `run_command`, `set_shortcut` |
| Long work | `job_status`, `cancel_job` |

Frames count from 1 and geometry is in pixels of the full image, as in the
window. Long work answers with a `job_id` if it takes longer than
`wait_seconds`.

## For developers

The server speaks revision 2026-07-28 and, for older agents, 2025-11-25 back to
2024-11-05. `mcp/mcpserver.*` is the protocol, `mcp/mcphttp.*` and
`mcp/mcpstdio.*` carry it, `mcp/mcpaccess.*` holds the key and folder rules, and
`mcp/mcptools*.cpp` has the tools. A new feature needs one `add(...)` call there.
