<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Training your own detector

**AI > Train a Detector** trains a model on your labels and gives it back to you as a model of
this program. For models that read and write text, see [Training data](TRAINING_DATA.md).

| It learns | With | From |
|---|---|---|
| boxes | RF-DETR Nano, Small, Medium, Large | boxes, or the boxes around outlines |
| outlines | RF-DETR's outline models | polygons and painted areas |
| turned boxes | the same; the smallest turned box around the outline is taken | turned boxes |
| keypoints | RF-DETR's keypoint model, a preview by its makers | skeletons |
| classes of whole images | a small network of torchvision | *Image Classes* |

RF-DETR is under the Apache License 2.0, also for products, and so is what you train with it.
YOLO is not offered, because its AGPL licence would reach your own program.

## What it needs

- An NVIDIA graphics card. Without one, only *classes of images* is of use.
- Python 3.11 or newer with the packages. On Ubuntu, `tools/ubuntu/setup.sh` sets them up; on
  other systems the window says what is missing and how to get it.
- From about 100 labelled images of each class. Mark images without objects as done: they teach
  the model what is not there.

## How it goes

1. Choose what it is to learn, the size of the model, and how many rounds through the images
   (*epochs*). The window says how many images there are and what is wrong with them.
2. **Start.** The curve shows the score on your validation images after every round. *Stop*
   keeps what was learnt; *Go on* continues from there.
3. Afterwards the model is written as ONNX and compared with the original. **Use in
   PicAnnotate** puts it into the Model Manager: for predictions, tracks, label mistakes and
   scores.

Larger images find smaller objects, and take more memory and time. Images are turned, mirrored
and changed a little while it trains; for infrared images the colours are left alone.

## In rounds

Label some images, train, have the model find the images it is
[least sure about](QUALITY.md#scores-of-a-model), label those, and train again. The window keeps
the score of every round, so you see when more labels no longer help.

**Few images?** For classes of whole images take *Nano* then. On 60 simple images it had them all
right after 4 rounds, while *Small* was at 92 % after 20.

**It finds too little?** After a short training a model is right long before it is sure: in our
trial with 60 steps it knew every object, but gave half of them less than 0.3. Move *Min score*
in the Predictions panel down. [Scores](QUALITY.md#scores-of-a-model) shows the best limit for
each class.

## Your own models

**AI > Model Manager > Add a Trained Model** takes the `model.json` that a training wrote, on
this or another computer. ONNX files of other programs for boxes, outlines, keypoints and turned
boxes can be added with **Add a Model**: YOLO (v8 and later), RF-DETR, D-FINE and RT-DETR. Which of
them a file is, PicAnnotate sees itself; one that it cannot read is refused when it is first used.

**AI > Classes of Images** has a trained model say what class each image is.

## On another computer

Choose it in the bar at the bottom of the main window; the training windows then work with its
graphics card and its Python. The training goes on there when this computer is switched off.
How to set it up: [Heavy work on another computer](REMOTE.md).

## Classes of images on a computer without a card

A test with 60 small images took seconds and went from 33 to 78 % right. Thousands of photographs
take hours without a card.
