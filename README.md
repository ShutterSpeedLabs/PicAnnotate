<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="resources/brand/wordmark-on-dark.svg">
    <img src="resources/brand/wordmark-on-light.svg" alt="PicAnnotate" width="420">
  </picture>
</p>

<p align="center">Image and video annotation for detection, segmentation, keypoints and tracking.</p>

PicAnnotate is a desktop annotation tool built with Qt 6 and OpenCV. Open a folder
of images or a video and label it with boxes, rotated boxes, polygons, polylines,
keypoints and skeletons; follow objects through a video with tracks and
keyframes; and let models propose annotations for you to accept or correct.

## Features

- **Shapes:** boxes (including rotated), polygons, polylines, keypoints and
  skeletons with templates, each with a class, attributes and optional text.
- **Video:** tracks with keyframes and interpolation, occlusion and
  outside-of-frame states, and NanoTrack object tracking.
- **Model assistance:** YOLO detection and segmentation through OpenCV DNN;
  MobileSAM click-to-segment and CLIP classification through ONNX Runtime, on
  the CPU or any DirectX 12 GPU through DirectML. The models can be compiled
  into the executable ([building](docs/BUILDING_MINGW.md)); others are added
  from AI > Model Manager.
- **AI agents:** a built-in Model Context Protocol server lets Claude and other
  agents do everything the window does, inside the folders you allow
  ([how to connect](docs/AGENTS_MCP.md)).
- **Text for vision-language models:** captions, questions and answers, text in
  the image, and text per shape, in several languages.
- **Datasets:** import and export COCO and YOLO (detect, segment, OBB and pose);
  export fine-tuning sets for PaliGemma and Gemma 4.
- **Safe with your work:** undo for every change, autosave with crash recovery,
  and a backup when an older project file is upgraded.

## Building

- [Building with Qt's MinGW kit](docs/BUILDING_MINGW.md)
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

Toolbar icons are from [Lucide](https://lucide.dev), under the ISC licence
([`resources/icons/LICENSE-lucide.txt`](resources/icons/LICENSE-lucide.txt)).
