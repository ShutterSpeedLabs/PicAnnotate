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
| YOLO | yes | yes | A `.txt` per image. Boxes, polygons, pose. `data.yaml` or `classes.txt` give the names; without them the classes are `class_0`, `class_1` ... |
| Pascal VOC | yes | yes | An XML file per image, as labelImg writes. Also roLabelImg's rotated boxes |
| LabelMe | yes | yes | A JSON file beside each image, as LabelMe and X-AnyLabeling write |
| Mask images | yes | yes | A PNG per image with a value or colour per class: Cityscapes, BDD100K, Pascal VOC, CamVid |
| Classification folders | yes | yes | A folder per class |
| MOT | yes | yes | The tracks of a video with all of its frames: `img1`, `gt/gt.txt`, `seqinfo.ini`, as MOTChallenge has them |
| DOTA | yes | yes | A `.txt` per image with the four corners of turned boxes |
| BDD100K | yes | no | Boxes, polygons, lanes and masks; weather, scene and time of day become image classes |
| CVAT | yes | no | *CVAT for images* and *CVAT for video*. Its attributes become [fields](FINDING_AND_REVIEW.md#fields) |
| Label Studio | yes | no | The JSON and JSON-MIN exports |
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
  CVAT does it. Boxes that a dataset marks as not to be scored are left out when it is opened.
- *DOTA* has no spaces in class names, so they are written with hyphens. Outlines become the
  smallest turned box around them.
- *Pascal VOC* holds upright boxes only, so outlines and rotated boxes are written
  as the box around them.
- Masks that number the objects instead of the classes (Cityscapes instance ids,
  BDD100K bitmasks) and COCO panoptic files are not read.

**File > Import Dataset** adds labels to the images that are open, and lets you
choose the type yourself.
