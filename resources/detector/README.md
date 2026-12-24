# Training a detector

This folder was written by PicAnnotate. It holds images, their labels and the scripts that
train a model on them.

- `train/`, `valid/`, `test/`: images with `_annotations.coco.json`, or `images.jsonl` for
  classes of whole images
- `task.json`: what is to be learnt, and the names of the classes
- `train_detector.py`: boxes, outlines, turned boxes or keypoints, with RF-DETR
- `train_classes.py`: classes of whole images, with torchvision

## In PicAnnotate

AI > Train a Detector starts it and shows how it goes.

## By hand

Python 3.11 or newer. With an NVIDIA card, install PyTorch for it first:

    python -m venv env
    env/bin/pip install torch torchvision --index-url https://download.pytorch.org/whl/cu128
    env/bin/pip install -r requirements.txt
    env/bin/python train_detector.py --model small --epochs 30

`--batch` is the number of images at once. Without it, the script finds out what fits the
card. `--resume` goes on after a stop. The result is `trained/model.onnx` with
`trained/model.json`: add it in PicAnnotate with AI > Model Manager > Add a Trained Model.

## Licences

RF-DETR N, S, M, L, its outline models and its keypoint model are under the Apache License
2.0. So is what you train with them. Its XL models have another licence and are not
offered here. The networks for classes come from torchvision (BSD-3-Clause); their first
weights were trained on ImageNet.
