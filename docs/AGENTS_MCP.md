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
   else, and a project of yours that lies outside them stays closed to them. That
   counts for the images as well: a project file in an allowed folder whose images
   lie elsewhere is refused.
   A folder in the network (`\\server\share`) is not even looked for unless one on the
   same share is in this list.
4. Pick your agent under **Connect an agent** and copy what it shows.

Agents do not ask before each step. Work that Undo cannot bring back needs an
explicit argument from the agent (`overwrite`, `replace_previous`,
`discard_unsaved`), but no click from you. What you do while `create_dataset` writes
images counts as well: the agent then hears where they are, and your project stays open.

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
| Project | `get_state`, `inspect_folder`, `open_source`, `dataset_configurations`, `save_project`, `import_dataset`, `check_dataset`, `export_dataset`, `create_dataset`, `merge_datasets`, `versions`, `undo`, `redo` |
| Frames | `get_image`, `list_frames`, `go_to_frame`, `set_frame_status`, `set_boxes_complete`, `set_image_texts`, `set_image_classes` |
| Classes | `edit_image_classes`, `add_class`, `edit_class`, `remove_class`, `list_question_wordings`, `set_question_wordings`, `list_skeletons`, `add_skeleton` |
| Quality and search | `search_dataset`, `sort_images`, `check_quality`, `check_quality_ai`, `dataset_statistics`, `image_history` |
| Shapes | `get_annotations`, `add_shapes`, `edit_shapes`, `arrange_shapes`, `edit_outlines`, `delete_shapes`, `copy_shapes`, `convert_box_polygons` |
| Video | `list_tracks`, `find_tracks`, `follow_objects`, `track_object`, `edit_track` |
| Clips and chats | `list_chats_and_events`, `set_chat`, `set_events`, `remove_chats_and_events` |
| Texts by a local AI model | `list_ai_models`, `write_drafts`, `discard_drafts` |
| Models | `run_detection`, `get_predictions`, `resolve_predictions`, `segment_object`, `boxes_to_outlines`, `classify_shapes`, `classify_images`, `find_alike`, `find_label_mistakes`, `find_similar_images`, `score_model`, `list_model_runs`, `least_sure_images`, `compare_labels`, `list_models`, `manage_model`, `computers`, `browse_folder`, `training_status`, `compare_model_answers` |
| Screens and sound | `labelling_screens`, `better_answers`, `recordings` |
| Texts | `texts` |
| Window and settings | `control_window`, `see_window`, `get_settings`, `change_settings`, `list_commands`, `run_command`, `set_shortcut` |
| Long work | `job_status`, `cancel_job` |

Frames count from 1 and geometry is in pixels of the full image, as in the
window. Long work answers with a `job_id` if it takes longer than
`wait_seconds`; one such job runs at a time, and edits wait until it ends.

A refused edit changes nothing. Shapes that stick out of the image are clipped to
it while *Keep shapes inside the image* is on in Preferences. Opening another
folder keeps the classes, as it does in the window.

**Dataset folders.** `open_source` on a folder that holds a dataset opens it with
its labels; `inspect_folder` says beforehand which datasets are in it. A saved
[configuration](DATASETS.md#configurations) that fits is used. Without one, `class_names`,
`empty_label_files` and `recordings` say what the dataset leaves open, and `remember_as` keeps it.
For label files of [a format of your own](DATASETS.md#a-format-of-your-own), `inspect_folder` gives the
format that it suggests; pass it back as `custom_format`, corrected where it is wrong.
[Datasets](DATASETS.md) lists the types.

**Finding.** `run_detection` with `find: ["forklift", "yellow helmet"]` looks for anything that
can be named, and with `task: outlines` SAM traces it. `boxes_to_outlines` does that for boxes
that are there, `find_tracks` finds and links the objects of a video, and `follow_objects`
follows given ones with SAM. `run_detection` with `only_new` goes on with a run that was stopped.
`find_label_mistakes` says where a model disagrees with the labels and changes nothing;
`find_similar_images` also says which images are worth labelling first.
`edit_outlines` paints, erases, joins and cuts polygons.
[More](FINDING_AND_REVIEW.md).

**Quality and search.** `search_dataset` takes the same rules as the window, such as
`car >= 3 and part = val`, and `sort_images` gives what it found a tag, a class, a part, or leaves it
out. `check_quality` measures images and labels; `check_quality_ai` asks a model on your computer
or network. `score_model` measures a model by COCO's rules, `least_sure_images` says which images
to label next, and `compare_labels` finds where two sets of labels differ.
[More](QUALITY.md).

**Versions.** `versions` keeps the labels under a name before a large change, compares and goes
back; `image_history` lists what was changed on an image, also by the agent itself, and brings an
earlier state back.

**Fields and review.** `edit_class` gives a class `fields`; `edit_shapes` sets their values in
`attributes` and refuses a value that a field cannot have. `set_frame_status` with `checked` or
`needs_fix` and a `note` is what a review says.

**Text an agent writes is a draft.** Captions, questions, image text and text on
shapes are stored with the agent's name and left out of exports for
vision-language models until you press *Accept* in the Text panel or edit them. An agent can say
that a text is yours (`written_by: person`) or that you have checked it
(`reviewed: true`), and `include_unreviewed_text` exports drafts anyway.

**Screens and recordings.** `labelling_screens` designs screens, reads and sets their answers;
`better_answers` collects questions with several answers and saves the decided ones for TRL.
`recordings` marks sound in time. `texts` writes questions with answers about texts; they stay
suggestions until the user accepts them. [Texts](TEXTS.md), [Screens](SCREENS.md), [Recordings](SOUND.md).

**AI services.** `list_ai_models` also lists the services. Agents cannot switch one on, see a key
or unlock a project, and use a service on the internet only when you ticked that for it
([AI services](AI_SERVICES.md)).

**Texts by a model of your own.** `write_drafts` has the model of your AI server write
captions, questions and phrases, or reads the text in images. They are drafts as well.
Agents can discard drafts but not accept them for you.

**Public datasets.** Agents cannot download them; that button is yours.

**Training.** Agents can read how a training goes and compare its result with the labels.
Starting one is left to you, as it runs a program from a folder that agents may write to.

**Boxes complete.** Those exports list objects, or say there are none, only for
frames marked complete. `set_boxes_complete` sets the mark;
`set_frame_status` with `done` sets it too, unless the frame holds only text.

**Checking a dataset.** `check_dataset` says what an export for a vision-language
model (`paligemma`, `gemma4`, `qwen`, `internvl` or `florence2`) would hold and what to put right first, with the frames each finding is about.
It writes nothing; `train_on_similar` moves validation images that look almost
like a training image into the training part. `edit_class` sets what the datasets
call a class (`training_name`, `other_words`, `hindi_name`).
[Training data](TRAINING_DATA.md) explains both.

## For developers

The server speaks revision 2026-07-28 and, for older agents, 2025-11-25 back to
2024-11-05. `mcp/mcpserver.*` is the protocol, `mcp/mcphttp.*` and
`mcp/mcpstdio.*` carry it, `mcp/mcpaccess.*` holds the key and folder rules, and
`mcp/mcptools*.cpp` has the tools. A new feature needs one `add(...)` call there.
