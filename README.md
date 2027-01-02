<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="resources/brand/wordmark-on-dark.svg">
    <img src="resources/brand/wordmark-on-light.svg" alt="PicAnnotate" width="420">
  </picture>
</p>

<p align="center">Image and video annotation for detection, segmentation, keypoints and tracking.</p>

PicAnnotate is a desktop annotation tool for Windows, Linux and Mac, built with Qt 6 and
OpenCV. Open a folder
of images or a video and label it with boxes, rotated boxes, polygons, polylines,
keypoints and skeletons; follow objects through a video with tracks and
keyframes; and let models propose annotations for you to accept or correct.

## Features

- **Shapes:** boxes (including rotated), polygons, ellipses, curves, polylines, keypoints and
  skeletons with templates, each with a class, attributes and optional text. Scissors that follow
  an edge, cutting, groups and links ([drawing](docs/DRAWING.md)), and a
  [brush, eraser and magic wand](docs/FINDING_AND_REVIEW.md#brush-eraser-and-magic-wand).
- **Video:** tracks with keyframes and interpolation, occlusion and
  outside-of-frame states, and NanoTrack object tracking.
- **Model assistance:** detection (D-FINE, RF-DETR, YOLO), finding more things like a selected one, finding whatever you write, outlines by
  clicking or for all boxes at once (MobileSAM, SAM 2.1, SAM 3), whole tracks found in a
  video, objects followed with SAM through hiding and back, CLIP classification and a text reader for Hindi and English, on the processor or on the
  graphics card of any maker: NVIDIA, Intel, AMD or Apple
  ([how](docs/GRAPHICS_CARDS.md)). [Finding objects](docs/FINDING_AND_REVIEW.md). The models can be compiled
  into the executable ([building](docs/BUILDING_MINGW.md)); others are added
  from AI > Model Manager.
- **Suggest labels:** one window in which AI models propose the classes and then suggest boxes,
  outlines, tracks, words, captions, questions and classes for a whole folder or video; a few images first, then
  all, and nothing counts before you accept it ([how](docs/SUGGEST.md)).
- **Fields and review:** say more about each object, such as its colour or whether it is
  damaged, and check what is done before it is exported ([how](docs/FINDING_AND_REVIEW.md#fields)).
- **Better datasets:** [check the quality](docs/QUALITY.md) of images and labels by measuring and
  with AI models of your own, search by rules, see statistics and a map of similar images, find
  likely [mistakes in the labels](docs/FINDING_AND_REVIEW.md#label-mistakes) and the images worth
  labelling first, and measure models by COCO's rules.
- **Your own detector:** [train RF-DETR](docs/TRAIN_DETECTOR.md) on boxes, outlines, turned boxes or
  keypoints from the window, and use it at once.
- **A stronger computer for the heavy work:** the window stays on your laptop, while AI models,
  trainings and Ollama run on another computer of yours, through SSH. Images, datasets and projects
  can lie there too ([how](docs/REMOTE.md)).
- **Versions and history:** keep the labels under a name, compare, go back; and every change of each
  image.
- **AI agents:** a built-in Model Context Protocol server lets Claude and other
  agents do everything the window does, inside the folders you allow
  ([how to connect](docs/AGENTS_MCP.md)).
- **Text for vision-language models:** captions, questions and answers, text in
  the image, and text per shape, in several languages.
- **Datasets:** open a dataset folder and its type is found out by itself: COCO,
  YOLO, Pascal VOC, LabelMe, MOT, DOTA, CVAT, Label Studio, BDD100K, nuImages, KITTI, Open Images,
  TFRecord and more than ten others ([which and how](docs/DATASETS.md)). Label files of a kind of your
  own, in JSON, YAML, XML, CSV, Excel or Parquet, are worked out, shown on your images for you to
  correct, and known the next time ([how](docs/DATASETS.md#a-format-of-your-own)). All can be exported
  too, also resized, cut into parts or with further changed images, as can fine-tuning sets for PaliGemma, Gemma 4, Qwen3-VL and newer, InternVL
  and Florence-2, with training scripts. Only
  images marked *boxes complete* teach a model that something is not there, and
  validation images stay validation images in every export.
- **Training data from boxes:** balanced questions in English and Hindi made from
  your boxes, and a check that says what to put right before training
  ([how](docs/TRAINING_DATA.md)).
- **Drafts by AI models:** captions, questions, phrases and boxes written by a model on your
  computer or network, for you to check ([how](docs/DRAFTS.md)). Services on the internet
  (Gemini, GPT, Claude, OpenRouter and others) with your own key, switched off until you want
  them ([how](docs/AI_SERVICES.md)).
- **Labelling screens:** your own questions beside images, pairs of images and videos, and
  choosing the better of two answers ([how](docs/SCREENS.md)).
- **Recordings:** label sound, write down speech with a model of your own, and speak instead of
  typing ([how](docs/SOUND.md)).
- **Texts:** a language model suggests questions with answers about a folder of texts; you check
  them, and export them to fine-tune a language model ([how](docs/TEXTS.md)).
- **Training and comparing:** train a vision-language model from the window, stop and
  continue it, and see where its answers differ from the labels
  ([how](docs/TRAINING_DATA.md#train)).
- **Video for training:** questions about clips, timed events, several images and longer
  chats ([how](docs/TRAINING_DATA.md#clips-chats-and-events)).
- **Safe with your work:** undo for every change, autosave with crash recovery,
  and a backup when an older project file is upgraded.

## Installing

Take your system's file from the [page of versions](https://github.com/ShutterSpeedLabs/PicAnnotate/releases). What is there now
are test versions, and no licence has been decided yet. Newer ones between them are among the *Artifacts* of
[GitHub's builds](https://github.com/ShutterSpeedLabs/PicAnnotate/actions/workflows/build.yml), for those who are signed in there.

| System | File |
|---|---|
| Windows 10 and 11 | `PicAnnotate-...-windows-x64-setup.exe` |
| Ubuntu 22.04 and later, Debian 12 and later | `picannotate_..._amd64.deb` |
| Other Linux | `PicAnnotate-...-x86_64.AppImage`: make it executable and start it |
| Mac with an Apple chip, macOS 14 and later | `PicAnnotate-...-mac-arm64.dmg` |

They are not signed, so Windows and Mac warn the first time. Windows: *More info > Run
anyway*. Mac: try to open it once, then *System Settings > Privacy & Security > Open Anyway*.

The detector D-FINE S is included. The YOLO models are not, because of their licence; add them
in *AI > Model Manager* ([how](docs/AI_SETUP.md#3-exporting-the-models)).

## Building

- [On Ubuntu](docs/WORKSTATION_UBUNTU.md), with or without a graphics card: one script
- [On Windows, with Qt's MinGW kit](docs/BUILDING_MINGW.md)
- [Systems and graphics cards](docs/GRAPHICS_CARDS.md): what runs where
- [Tests](tests/run_all.sh): `bash tests/run_all.sh`
- [Datasets](docs/DATASETS.md): the types that open and export
- [Drawing and arranging](docs/DRAWING.md)
- [Finding objects, fields and review](docs/FINDING_AND_REVIEW.md)
- [Quality, search and scores](docs/QUALITY.md)
- [Training a detector](docs/TRAIN_DETECTOR.md)
- [Training data](docs/TRAINING_DATA.md): questions from boxes, names, and the check
- [Drafts](docs/DRAFTS.md): texts by your own AI model, and the text reader
- [AI services](docs/AI_SERVICES.md): keys, privacy, your own model as a server, new images
- [Labelling screens](docs/SCREENS.md)
- [Recordings](docs/SOUND.md)
- [AI setup](docs/AI_SETUP.md): models, ONNX Runtime and the PaliGemma mask encoder

## Logo

The logo is the letter P drawn as an annotation polygon, in teal (`#12A594`).
Its sources are in [`resources/brand`](resources/brand):

| File | Use |
|---|---|
| `picannotate.svg` | The mark, for 64 px and up |
| `picannotate-medium.svg` | 32 to 48 px |
| `picannotate-small.svg` | 16 to 24 px |
| `picannotate.ico` | Windows icon for the `.exe`, 16 to 256 px |
| `wordmark-on-dark.svg`, `wordmark-on-light.svg` | Mark and name, for dark and light backgrounds |

## Third-party notices

What the installers contain, and under which licences: [the list](docs/THIRD_PARTY.md).

Most toolbar icons are from [Lucide](https://lucide.dev), under the ISC licence
([`resources/icons/LICENSE-lucide.txt`](resources/icons/LICENSE-lucide.txt)).
