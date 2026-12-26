# What PicAnnotate is made with

The installers contain these works of others, each under its own licence.

| Work | Licence | Where from |
|---|---|---|
| Qt 6 | LGPL-3.0 | <https://www.qt.io>, source: <https://download.qt.io/archive/qt/> |
| OpenCV 4 | Apache-2.0 | <https://opencv.org> |
| FFmpeg | LGPL-2.1 or later | <https://ffmpeg.org>; on Linux 7.1.6 for videos and sound, built by `tools/package/opencv.sh`; elsewhere for sound the one that comes with Qt Multimedia; on Windows OpenCV's plug-in, <https://github.com/opencv/opencv_3rdparty> |
| ONNX Runtime and its WebGPU part | MIT | <https://github.com/microsoft/onnxruntime>; the licences of what it contains are in the folder `licences` |
| Lucide, the icons | ISC | <https://lucide.dev> |
| D-FINE S | Apache-2.0 | <https://github.com/Peterande/D-FINE>, converted by <https://huggingface.co/onnx-community/dfine_s_coco-ONNX> |
| RF-DETR, in detectors that you train or download | Apache-2.0 | <https://github.com/roboflow/rf-detr>, the ready ones converted by <https://huggingface.co/onnx-community> |
| Names of the classes of Open Images | CC BY 4.0, by Google | <https://storage.googleapis.com/openimages/web/index.html> |
| MobileSAM | Apache-2.0 | <https://github.com/ChaoningZhang/MobileSAM> |
| CLIP ViT-B/32 | MIT | <https://github.com/openai/CLIP>, converted by <https://huggingface.co/Xenova/clip-vit-base-patch32> |
| PP-OCRv5, the text reader | Apache-2.0 | <https://github.com/PaddlePaddle/PaddleOCR> |
| Qwen3 0.6B, a small language model | Apache-2.0 | <https://huggingface.co/Qwen/Qwen3-0.6B>, converted by <https://huggingface.co/onnx-community/Qwen3-0.6B-ONNX> |
| NanoTrack, the tracker | Apache-2.0 | <https://github.com/HonglinChu/SiamTrackers> |

Qt, and FFmpeg on Windows and in the AppImage, are separate library files. You may replace
them with versions of your own.

The Windows installer also contains Microsoft's Visual C++ runtime, which ONNX Runtime
needs, under the terms for distributable code of Visual Studio.

The GCC runtime libraries in the Windows installer are under the GPL-3.0 with the GCC
Runtime Library Exception.

Models that you add yourself have licences of their own. SAM 3 is under Meta's SAM License,
which does not allow military, weapons, nuclear or espionage use. YOLO by Ultralytics is
AGPL-3.0, and PaliGemma and Gemma have Google's terms; neither is in the installers.

Not in the installers, but fetched onto a computer when you tick it there
([the list](REMOTE.md#what-is-there-and-what-is-missing)): Python, built by
<https://github.com/astral-sh/python-build-standalone> (the licences are in its folder), PyTorch
(BSD-3-Clause), NVIDIA's CUDA libraries (NVIDIA's own terms), and Ollama (MIT). Models for
Ollama have licences of their own, which `ollama show` prints.
