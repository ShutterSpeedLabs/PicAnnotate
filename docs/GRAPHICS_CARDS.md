# Systems and graphics cards

PicAnnotate runs on Windows, Linux and Mac, on any graphics card and without one.

| | Windows 10 and 11 | Linux | Mac |
|---|---|---|---|
| Processor alone | yes | yes | yes |
| Intel, also built in | Direct3D 12 | Vulkan | – |
| AMD, also built in | Direct3D 12 | Vulkan | – |
| NVIDIA | Direct3D 12, or CUDA | Vulkan, or CUDA | – |
| Apple M1 and later | – | – | Metal |

64-bit Intel and AMD processors on Windows and Linux; on a Mac, Apple's own chips with
macOS 14 or later. Intel Macs are left out: ONNX Runtime no longer supports them.

## What runs on the card

- **YOLO, MobileSAM and the text reader.** CLIP's built-in models are made for the
  processor and stay there.
- **Drafts** by an AI model: Ollama uses the card itself, whoever made it.
- **Training:** see below.

## How the program chooses

*Preferences > Run models on* and the Model Manager offer *Automatic*, the processor, and
the cards' parts that this copy of the program has. Automatic takes the fastest that was
found to work.

A few seconds after the first start the program tries the card. It does so in a second,
invisible process: the built-in models run on the processor and on the card, and the
results are compared. So a bad driver ends that process and not your work. What came of
it is remembered until the card or its driver changes:

- **works:** the card is used.
- **works, but is not clearly faster** (less than 1.25 times): the processor is used, unless
  you choose the card. This is usual for graphics that are built into a laptop's processor.
- **cannot be used:** the processor is used, and Preferences says why.
- **the last trial did not come to its end:** the computer or the program went down with
  it. It is not tried again by itself.

**Old drivers.** A card whose driver is more than three years old is not tried by itself,
as such drivers can freeze the screen for every program. Update the driver, or press *Try
the Card* after saving your work. Current drivers: [Intel](https://www.intel.com/content/www/us/en/download-center/home.html),
[AMD](https://www.amd.com/en/support), [NVIDIA](https://www.nvidia.com/en-us/drivers/).

On Linux the Vulkan loader must be there: `sudo apt install libvulkan1 mesa-vulkan-drivers`.
NVIDIA's driver brings its own part.

`PicAnnotate --version` lists the cards and what came of trying them. `PicAnnotate
--try-gpu webgpu` (or `cuda`) tries one and prints the result.

## NVIDIA and CUDA

NVIDIA cards work without anything else. CUDA is faster on them, but its part is large
(150 to 240 MB, and 2 GB of NVIDIA's libraries), so it is not in the installers. The
[Ubuntu setup](WORKSTATION_UBUNTU.md) puts it in. By hand:

1. `python tools/get_runtime.py --to deps --only-cuda` fetches it.
2. Put the folder `deps/gpu/cuda` into the folder `gpu` beside the program.
3. Put NVIDIA's libraries for CUDA 13 and cuDNN 9 into the same folder, or install them.
4. Preferences > *Try the Card*.

## Training

The training scripts take the first of these that is there: NVIDIA (CUDA), AMD (ROCm),
Intel (XPU), Apple (Metal), the processor. PyTorch must be the one for the card:

| Card | Install PyTorch with |
|---|---|
| NVIDIA | `pip install torch torchvision --index-url https://download.pytorch.org/whl/cu132` |
| AMD, Linux | `pip install torch torchvision --index-url https://download.pytorch.org/whl/rocm10.2` |
| Intel Arc | `pip install torch torchvision --index-url https://download.pytorch.org/whl/xpu` |
| Apple | `pip install torch torchvision` |

4-bit training (QLoRA) works on NVIDIA, AMD and Intel, not on Apple. The large models need
a card with much memory; without a card, training is only good for a trial.

## No usage data

ONNX Runtime 1.32 and its graphics parts report their use to Microsoft unless they are told
not to. PicAnnotate tells them (`ORT_DISABLE_TELEMETRY`) before they start, and does the
same for the libraries that training uses. The program itself collects nothing. Builds from
before 23 December 2026, 13:30 Indian time (commits up to `ea9c8ec`), did not do this yet.

## For developers

ONNX Runtime itself knows only the processor. Its parts for cards are libraries that the
program loads while it runs, from `gpu/webgpu` and `gpu/cuda` beside it (on a Mac in
`Contents/Frameworks/gpu`). One program therefore runs on every computer.

```
python tools/get_runtime.py --to ../PicAnnotate-deps
qmake PicAnnotate.pro ONNXRUNTIME_DIR=../PicAnnotate-deps/onnxruntime ONNXRUNTIME_WEBGPU_DIR=../PicAnnotate-deps/gpu/webgpu
```

- `ai/graphicscards.*` lists the cards without touching them.
- `ai/gputrials.*` tries them and keeps the results.
- `ai/onnxsession.*` loads the parts, and compares each model's first run on a card with
  the processor's.
- `tests/run_all.sh inference-webgpu drafts-webgpu` tests on a real card.
- `tools/package/` builds OpenCV and the installers; `.github/workflows/build.yml` does it
  for all three systems.

## Decided on 23 December 2026

- One engine for every maker's cards (WebGPU), and CUDA for NVIDIA. No OpenVINO, MIGraphX
  or CoreML for now. DirectML is gone: its makers no longer develop it.
- Macs with Apple's chips only.
- GitHub builds and tests all three systems. Nobody has a Mac to try it on yet.
- Training on NVIDIA, AMD, Intel and Apple.
- Installers for people: a setup program for Windows, an AppImage and a .deb for Linux, a
  .dmg for Mac.
- The installers leave out YOLO (AGPL-3.0) and PaliGemma's mask encoder (Gemma's terms):
  their licences ask for more than a notice.

**Tried so far:**

- Windows with Intel Iris Xe graphics (driver 32.0.101.7095 of November 2026): YOLO,
  MobileSAM and the text reader give the processor's results, about 1.3 times as fast (1.15
  to 1.5 in three trials on battery). The driver of May 2022 froze the screen with DirectML.
- The processor on Windows, on Ubuntu 22.04 and on macOS 26 with an Apple chip (GitHub's
  computers). All tests pass there, and the installers are made there.

- Metal, on GitHub's virtual M1 chip: the processor's results, 5 times as fast.
- Vulkan on Linux, on GitHub without a card, where the processor plays the card: the right
  results. That is very slow and says nothing about speed.

**Not yet:** real NVIDIA, AMD, Intel Arc and Apple graphics, CUDA, and Linux and Mac outside
GitHub's computers. Nobody has installed the program from its installers yet.
