# PicAnnotate on an Ubuntu workstation with an NVIDIA card

For Ubuntu 24.04 or later and a card such as the RTX 5090. One script does everything:
it builds the program, with CUDA for an NVIDIA card, puts it into a folder that is ready to run, makes the
Python environment for training, installs Ollama for drafts, and checks each part on
your card.

You can also keep the window on your laptop and have only the heavy work done on the
workstation: [Heavy work on another computer](REMOTE.md). What this script makes is found
there by itself.

## Before

1. **The card's driver, 580 or later.** `nvidia-smi` shows it. If it is missing or
   older:

   ```
   sudo ubuntu-drivers install
   ```

   Then restart the computer.
2. **Room on the disk:** 40 GB for the program and its tools, and 5 to 60 GB for each
   model you train.
3. **The project folder,** from GitHub or copied from the other computer. The built-in models
   (folder `bundled-models`) are not in git; without them the script downloads the free ones,
   200 MB. Copy that folder to have YOLO and MobileSAM too. The folder `build` is not needed.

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
| `detector` | A second Python environment with RF-DETR, for training detectors |
| `build`, `app` | PicAnnotate, and the folder that is ready to run |
| `models` | the strong models for your card, 2.2 GB: D-FINE X, SAM 2.1, Grounding DINO and EdgeTAM; it asks about SAM 3 (3.7 GB), which has [a licence of its own](FINDING_AND_REVIEW.md#find-by-text) |
| `tests` | the program's own tests, on the processor and on the card |
| `ollama` | the AI server for drafts and a model for it |
| `try` | each training script for ten steps |

Everything is in `~/picannotate`. Start the program from the applications menu, or with
`~/picannotate/app/PicAnnotate`.

**If something did not work,** send the file `~/picannotate/report.txt`. It holds the
versions, what worked, and the last lines of what did not. GitHub runs the whole script on a
new Ubuntu 24.04 after every change to it, as if there were an NVIDIA card. What only a real
card can show is left: whether it calculates rightly, and how fast. The program compares
every model's first run on the card with the processor's, and uses the processor if they differ.
That makes the first image with a large model slow, once.

## Other cards

The script also knows AMD and Intel cards and computers without one. Models then run
through Vulkan, and PyTorch is the one for ROCm, XPU or the processor. None of these cards has
been tried yet. See [Systems and graphics cards](GRAPHICS_CARDS.md).

## What uses the card

- **Detectors, SAM, finding by text and the text reader** run on it through CUDA. Preferences >
  Run models on says where models run. CLIP's built-in models are made for the processor
  and stay there.
- **Drafts** by an AI model, through Ollama: [Drafts](DRAFTS.md).
- **Training,** from *AI > Train a Vision-Language Model*: [Training data](TRAINING_DATA.md#train).

- **Training a detector,** from *AI > Train a Detector*: [Training your own detector](TRAIN_DETECTOR.md).
  It has a Python environment of its own (step `detector`), as RF-DETR asks for other packages.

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
