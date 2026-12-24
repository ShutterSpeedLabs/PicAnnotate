<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Recordings

**File > Recordings** labels sound: what is heard from when to when, who speaks, and what is said.
It opens folders with WAV, MP3, FLAC, OGG and other recordings, and videos. *File > Sound of This
Video* takes the video that is open. The labels are a project of their own; your recordings are
only read.

## Marks

- **Drag on a lane** to mark a stretch. Its ends and its middle can be moved. Lanes are lines below
  each other, for things that are heard at the same time; name them under *Classes*.
- **Give it** a class, a speaker, a text, and the [fields](FINDING_AND_REVIEW.md#fields) of its
  class. Whole recordings have classes too.
- **Wheel:** wider and narrower. **Shift and wheel:** along. A click on the wave sets the red line.
- **Find Loud Parts** marks everything that is not silent, as a start.

| Key | |
|---|---|
| `Ctrl+Space` | play, pause |
| `Ctrl+P` | play the selected mark; so does a double-click |
| `Ctrl+Down`, `Ctrl+Up` | the next or previous mark, and play it |
| `Ctrl+X` | cut the mark at the red line |

Below the wave are the pitches: low ones at the bottom, up to 8 kHz.

## Writing down

**Write Down** has a speech model on your own computer or network write what is said, with the
times and, when the model can, who says it. These are drafts, in italics, until you have checked
them: *Ctrl+Down* goes from one to the next and plays it.

It asks the server of [audio.cpp](https://github.com/0xShug0/audio.cpp), which has models for many
languages and for telling voices apart, or any other that takes recordings as OpenAI's Whisper
service does. Set it up under *AI > Speech Server*. Recordings never go to the internet.

## Speaking instead of typing

Click into any text field of the program, press **F9**, speak, and press **F9** again. The same
speech server writes it down where the cursor is. The recording is not kept.

## Files

| Export | |
|---|---|
| JSON lines | everything about each mark |
| CVAT | *Generic TSV 1.0*, with a column for each field |
| Audacity | a label track for each recording |
| Subtitles | SRT, for each recording or video |
| Who speaks when | RTTM |
| Speech recognition | each stretch as a WAV file with its text, for Hugging Face and NeMo |

CVAT's table, Audacity's labels, subtitles and RTTM can be opened as well. Texts that nobody has
checked are left out of exports unless you tick them.
