<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Opening and exporting datasets

**File > Open Folder** looks through the folder you choose and everything below
it. When it finds labels of a type it knows, it shows what it found before it
opens anything: the type, the number of images and labels, and the classes. If
the guess is wrong, or the folder holds several sets of labels, pick another one
under *Type*. *Images only* opens the pictures without labels.

A folder of plain images opens as it is, without a question.

Your dataset is only read. What you change is kept in a PicAnnotate project when
you save.

## Types

| Type | Opens | Exports | What it is |
|---|---|---|---|
| COCO | yes | yes | One JSON file, or one each for train and val. Boxes, polygons, run-length masks, keypoints |
| YOLO | yes | yes | A `.txt` per image. Boxes, polygons, pose. `data.yaml` or `classes.txt` give the names; without them the classes are `class_0`, `class_1` ... The file may also be called after the dataset (`coco128.yaml`). What it says under `train`, `val` and `test`, folders or lists of images, decides the parts; else the names of the folders do. |
| Pascal VOC | yes | yes | An XML file per image, as labelImg writes. Also roLabelImg's rotated boxes |
| LabelMe | yes | yes | A JSON file beside each image, as LabelMe and X-AnyLabeling write |
| Mask images | yes | yes | A PNG per image with a value or colour per class: Cityscapes, BDD100K, Pascal VOC, CamVid |
| Classification folders | yes | yes | A folder per class |
| MOT | yes | yes | The tracks of a video with all of its frames: `img1`, `gt/gt.txt`, `seqinfo.ini`, as MOTChallenge has them |
| DOTA | yes | yes | A `.txt` per image with the four corners of turned boxes |
| BDD100K | yes | yes | Boxes, polygons, lanes and masks; weather, scene and time of day become image classes |
| CVAT | yes | yes | *CVAT for images* and *CVAT for video*. Its attributes become [fields](FINDING_AND_REVIEW.md#fields) |
| Label Studio | yes | yes | The JSON and JSON-MIN exports; written so that it can be imported there |
| KITTI | yes | yes | A `.txt` per image with boxes, hidden and cut-off objects. The 3D part is not read |
| Open Images | yes | yes | Tables (CSV) of boxes in parts of the image |
| TFRecord | yes | yes | Files for TensorFlow's object detection, boxes |
| CreateML | yes | yes | Apple's JSON for boxes |
| VGG (VIA) | yes | yes | Boxes, circles, ellipses, polygons, points |
| VoTT | yes | yes | Microsoft's tool |
| Supervisely | yes | yes | A project folder with `meta.json`; its painted areas are read as well |
| Labelbox | yes | yes | NDJSON. Masks that lie on Labelbox's servers are not fetched |
| WIDER Face | yes | yes | Boxes of faces |
| ICDAR | yes | yes | Text in images: four corners and the words |
| MOTS | yes | yes | Tracks with outlines |
| Instance masks | yes | yes | A PNG per image that numbers the objects: Cityscapes, KITTI |
| COCO panoptic | yes | yes | A PNG per image with every object and area |
| PaliGemma, Gemma 4, Qwen3-VL and newer, InternVL, Florence-2 | no | yes | Fine-tuning samples with a training script ([more](TRAINING_DATA.md)) |

**Where the images are does not matter much.** They are found by the path the
label file gives, or by their name anywhere below the folder. If you open the
image folder itself, labels beside it or up to three folders above are found too.

**Training, validation and test.** Folders or files named train, val, valid or
test are opened together, and every image keeps its part when you export.

**Several versions of the same images**, such as infrared and visible: the one
the labels were made on is chosen when that can be told, and you can choose
another under *Image version*. If that version shows a different view, the
labels will not fit; the notes say so when the sizes differ.

**Classes of whole images** are in the *Image Classes* panel. Tick them there, or
with Alt+1 to Alt+9. *Only one class per image* is what a classifier needs; leave
it off for tags such as weather and time of day.

## Things to know

- Images with labels are marked *boxes complete* when they are opened, because a
  dataset normally labels every object. Untick Annotate > Boxes Complete where
  that is not so.
- A mask does not tell touching objects of one class apart: each separate region
  becomes one polygon. Holes in a region are kept.
- *Classification folders* can hold one class per image. If any image has several,
  the export writes the images unsorted with a table, `labels.csv`, that has a
  column per class.
- *Mask images* need outlines. An object with only a box is marked 255 in the
  mask, which training code skips. Value 0 is the background; `classes.txt` lists
  the rest in order.
- *MOT* holds tracks only; shapes without a track are left out. All frames are written, also
  those without objects, and named by their number. Class names go into `gt/labels.txt`, as
  CVAT does it. As the images get new names, *MOT* and *MOTS* are not written into the folder
  that your images are in, unless they are called so already. Boxes that a dataset marks as
  not to be scored are left out when it is opened.
- *DOTA* has no spaces in class names, so they are written with hyphens. Outlines become the
  smallest turned box around them.
- *Pascal VOC* holds upright boxes only, so outlines and rotated boxes are written
  as the box around them.
- *WIDER Face* knows only faces, so all boxes are written as such. *KITTI*, *Open Images*,
  *CreateML*, *TFRecord* and *WIDER Face* hold upright boxes only.
- An object in several pieces, such as a car behind a pole, gets one box around them all.
  A *crowd*, one mark for many objects, is left out where a format has no word for it (*YOLO*,
  *CreateML*, *VoTT*); the report says how many.
- Pose datasets (*COCO*, *YOLO*) give each person a box as well, larger than the points. It is
  kept and written again. A person without marked points opens as a box or an outline.

- Photos of phones often lie on their side in the file, with a mark to turn them. Exports write
  such a photo upright, as you see it here, because not every program for training follows the
  mark. All other images are copied as they are.

**File > Import Dataset** adds labels to the images that are open, and lets you
choose the type yourself.

## Public datasets

**File > Get a Public Dataset** lists well-known datasets with their size and licence. Of COCO and
Open Images you choose classes and how many images; only those are fetched, one by one, not
archives of many gigabytes. Pascal VOC comes as a whole. For thermal datasets such as FLIR ADAS
it opens the website, because their owners ask who you are.

Nothing is fetched before you press the button. A stopped one goes on where it was.

## Changing images and classes on the way out

*Change images and classes* in the export window changes what is written; the project and your
images stay as they are:

- **Classes:** rename, join (the same name twice), leave out.
- **Size:** stretch, fit with grey beside it, crop, or cut into parts for small objects in large
  images.
- **Look:** grey, or more contrast for flat thermal images.
- **More training images:** copies that are mirrored, turned, cropped, darkened, blurred, or put
  together from four. Only training images are copied, never those for validation or test. For
  infrared, leave *colour* at 0.

Texts go along where they are still true: what is mirrored, turned, cut or put together keeps
neither its captions and questions nor the phrases and read words of its objects. Chats about
several images, clips and events are left out.

A preview shows the result with its labels. Objects of which less than a third is left on an
image are not labelled there; the number can be changed. Our own training changes images by
itself while it runs, so copies are for other programs.

**The split** between training and validation keeps the share of each class, as far as the images
of one video, which always stay together, allow it. So do the changed copies of one photograph
that Roboflow makes (`car_jpg.rf.….jpg`).

## Merging

**Dataset > Merge Datasets** makes one dataset of several, in a new folder with one project.
It suggests which classes are the same (*Car*, *cars* and *car*), and you can change that. Images
that are in two of them, also resized or brighter, are kept once, with the labels of both if you
like. Images keep their part, training or validation.

## Versions

**Dataset > Versions** keeps labels, classes and settings under a name, for example what a model
was trained on. Images are not copied; a fingerprint of each tells later whether the file has
changed. A version can be compared with how things are now, exported again, and brought back;
how things are now is kept as a version first.

They are in a folder beside the project, `<name>.versions`, together with the
[history](DRAWING.md#history) of the images. Move it along with the project.
