# PicAnnotate on an Ubuntu workstation with an NVIDIA card

For Ubuntu 24.04 or later and a card such as the RTX 5090. One script does everything:
it builds the program, with CUDA for an NVIDIA card, puts it into a folder that is ready to run, makes the
Python environment for training, installs Ollama for drafts, and checks each part on
your card.

## Before

1. **The card's driver, 580 or later.** `nvidia-smi` shows it. If it is missing or
   older:

   ```
   sudo ubuntu-drivers install
   ```

   Then restart the computer.
2. **Room on the disk:** 40 GB for the program and its tools, and 5 to 60 GB for each
   model you train.
3. **The project folder,** copied from the other computer as it is. The folder
   `bundled-models` (0.5 GB) must be in it: it holds the built-in models and is not in
   git. The folder `build` is not needed.

## Set it up

In the project folder:

```
bash tools/ubuntu/setup.sh
```

It asks before each large part and for your password where Ubuntu needs it. It takes
about an hour, most of it for downloads. If something fails it says what, and stops;
run it again when that is put right, and it goes on from there. Single steps can be
run by name, for example `bash tools/ubuntu/setup.sh build app` after a change to the
program.

| Step | What it does |
|---|---|
| `look` | the system, the card and the driver |
| `packages` | compilers, FFmpeg and what Qt needs, from Ubuntu |
| `qt`, `opencv`, `onnx` | Qt 6.11.0, OpenCV 4.14 (compiled there) and ONNX Runtime 1.32 with its parts for graphics cards |
| `training` | Python with PyTorch for your card and the training packages |
| `build`, `app` | PicAnnotate, and the folder that is ready to run |
| `tests` | the program's own tests, on the processor and on the card |
| `ollama` | the AI server for drafts and a model for it |
| `try` | each training script for ten steps |

Everything is in `~/picannotate`. Start the program from the applications menu, or with
`~/picannotate/app/PicAnnotate`.

**If something did not work,** send the file `~/picannotate/report.txt`. It holds the
versions, what worked, and the last lines of what did not. The Linux version was
written on a Windows computer without an NVIDIA card. Every source file was compiled for
Linux there as a check, but nothing was linked or run, so the first run is also its first
test.

## Other cards

The script also knows AMD and Intel cards and computers without one. Models then run
through Vulkan, and PyTorch is the one for ROCm, XPU or the processor. None of these has
been tried yet. See [Systems and graphics cards](GRAPHICS_CARDS.md).

## What uses the card

- **YOLO, MobileSAM and the text reader** run on it through CUDA. Preferences >
  Run models on says where models run. CLIP's built-in models are made for the processor
  and stay there.
- **Drafts** by an AI model, through Ollama: [Drafts](DRAFTS.md).
- **Training,** from *AI > Train a Model*: [Training data](TRAINING_DATA.md#train).

A chat model for drafts and a training do not fit on the card together. Starting a
training ends a run of drafts and makes Ollama free its memory.

## Models that need your consent

Google wants you to accept its terms for PaliGemma and Gemma on their pages at
huggingface.co. Do that, make an access token there (Settings > Access Tokens), and log
in on the workstation:

```
~/picannotate/training-env/bin/hf auth login
```

Then `bash tools/ubuntu/setup.sh try` tries these two as well. Qwen, InternVL and
Florence-2 need no consent.
