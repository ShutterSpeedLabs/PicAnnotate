<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Opening and exporting datasets

**File > Open Folder** looks through the folder you choose and everything below
it. When it finds labels of a type it knows, it shows what it found before it
opens anything: the type, the number of images and labels, and the classes. If
the guess is wrong, or the folder holds several sets of labels, pick another one
under *Type*. *Images only* opens the pictures without labels.

A folder of plain images opens as it is, without a question.

Your dataset is only read. What you change is kept in a PicAnnotate project when
you save. (A format of your own can be kept in a file *beside* the folder, when you tick that.)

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
| [nuImages](#nuimages) | yes | yes | The tables of the nuScenes devkit: boxes, outlines, surfaces and properties of six cameras on a car |
| Hugging Face (picture folder) | as a format of your own | yes | `train`, `validation` and `test` with a `metadata.jsonl` each: boxes, outlines, captions, questions, classes. `load_dataset("imagefolder")` opens it |
| Hugging Face (Parquet) | as a format of your own | yes | The same with the images inside, `data/train-*.parquet`, as datasets on the hub are kept |
| Chats with images (LLaVA) | no | yes | A chat about each image, for LLaVA, SmolVLM, Llama Vision and others with LLaMA-Factory, Unsloth or their own scripts |
| Grounding (ODVG) | as a format of your own | yes | Boxes by class and by phrase, to fine-tune Grounding DINO |
| DAVIS, YouTube-VOS | yes | yes | Videos of masks where every object keeps its number, which becomes its track; to fine-tune SAM 2 |
| [A format of your own](#a-format-of-your-own) | yes | no | JSON, JSONL, YAML, XML, tables (CSV, TSV, text), Excel or Parquet with fields of any name |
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

## nuImages

Open the folder that holds `samples` and the folders with the tables, such as `v1.0-val`. The
smallest part is read first; choose another, or train and val together, under *Type*.

- **Boxes and outlines.** In nuImages a box goes around the whole object, also the part that is
  hidden, and the outline shows only what is visible. For more than a third of the objects the two
  differ a lot. You see the outline; the whole box is kept with it, and is used where boxes are
  exported, scored or trained. An outline that you move takes its box along.
- **Classes.** All 23 with the road and the own car, or the 10 that the official scores count,
  put together as the devkit does it. The colours are those of the devkit.
- **Cameras.** Load only some of the six.
- **More images.** Up to 12 frames around each labelled one. They have no labels, and there are
  more than a million of them.
- **Facts** about each image are [fields](FINDING_AND_REVIEW.md#fields) of it: camera, place, when
  it was recorded, car and speed. Properties such as *parked* or *moving* are fields of the objects.

The tables are large; the training part has 1.7 GB of them. nuImages may only be used for
purposes that are not commercial, unless you have agreed on something else with its makers.

An export as nuImages opens in the devkit. Where the cameras were is not known in PicAnnotate, so
these tables have neutral values.

nuScenes, the sister dataset with 3D boxes, is another format and is not read.

## Datasets that do not say everything

Many datasets leave out what whoever made them knew: labels that only number their classes,
every picture in three versions, a folder for each drive. The window that opens then asks:

- **Classes.** A table with each number, how many objects it has, and examples cut out of the
  images. Type what it is. Two classes with the same name become one.
- **Image version.** Pictures that lie with their label files come first. Other folders of the
  same pictures beside them, such as raw 16-bit files, can be chosen.
- **Empty label files.** Is there nothing on these images, or has nobody labelled them yet?
  PicAnnotate takes the second until you say otherwise: an image that is wrongly called empty
  teaches a model to overlook things.
- **Recordings.** Which images are frames of one recording. An export never divides one between
  training and validation. PicAnnotate reads it from the names; where they do not tell, choose
  the folder or the number in the name that does. It is kept in the project.

**In your own words** takes a sentence and fills in the fields: *3 is cyclist, empty files mean
nobody is there, use the images in rgb, every folder is a recording*. It says what it understood.
This goes by rules and is for English.

**Text files.** When the classes have no names, PicAnnotate looks for them in the text files of the
dataset, such as `readme.txt`, whatever they are called. Lists, tables and sentences in the usual
forms are read by rules. For others there is a small language model, Qwen3 0.6B, which is in the
installers. It takes some seconds on the processor, is only used for this, and what it says
counts only where the words are in the text. Nothing leaves your computer.

**Guess Names From the Pictures** compares the examples with about 90 everyday things. On infrared
and unusual pictures it is often wrong. Guesses are in slanted letters.

### Configurations

*Remember this as a configuration* keeps all of it under a name. The next folder that is laid out
alike, a new city or another day, is then read in the same way by itself; the window shows which
configuration it is, and you can choose another or none. What counts as alike: the type of the
labels, how label files and their folders are called apart from numbers, the versions of the images,
and the classes. Layouts that half of all datasets have (`images/12.jpg`, `labels/12.txt`) are only
offered as *may fit*, because their classes may be others.

**Dataset > Configurations** lists them, renames and deletes them, and saves one as a small file for
somebody else. Nothing is written into your datasets. *Open such a folder at once* is set there for each.

## A format of your own

Many labels are kept in files that a script or a program of one's own has written. PicAnnotate opens
these too. When a folder has label files that no known type fits, a window shows:

- **Every field** in the files, some of its values, and what PicAnnotate takes it for: the image's file,
  the class, the left side of a box.
- **Your images with the labels drawn on them** as they are read now. Boxes that sit on their objects
  mean that it is right. Otherwise change the meaning of a field, or what the four numbers of a box are,
  and the image shows it at once.
- **How well it fits**: how many images were found, and how many objects lie on their image. When the
  numbers can be read in more than one way, it says so.

What can be read: boxes in every usual way of writing them (corners, corner and size, middle and size;
pixels, parts, percent or thousandths of the image), turned boxes, outlines, run-length masks, pictures
of masks, key points, tracks, classes of objects and of whole images, captions, questions with
answers, words on objects, and other properties, which stay with the object.

The suggestion is made by rules: it tries the numbers on your images. Class names, and lists of
images or classes that are kept apart from the objects, are found as well. When a type was recognised
wrongly, **Custom Format...** beside *Type* opens the same window.

**Remember it.** The format becomes part of a [configuration](#configurations). The next folder with
such files is recognised by itself. *Next time, open such a folder at once* leaves out the window,
as long as nothing is new: a class that was never seen, a broken file or a missing image brings it back.

**A file beside the folder.** *Also keep it as a file beside the dataset's folder* writes
`city.dataset.json` next to the folder `city`, never into it. With this file PicAnnotate on any other
computer knows the format; there the window is shown once first.

**Broken files** do not stop anything. The rest is opened, *Notes* lists each file with the reason, and
images of which something could not be read do not count as *boxes complete*.

**Parquet** as Hugging Face writes it has the images inside. They are taken out into a folder of
PicAnnotate's own. Snappy, gzip and unpacked files can be read; Zstandard, Brotli and LZ4 cannot.

Formats of your own are only read. Export to any known type.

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
- *MOT* holds tracks only; shapes without a track are left out. An object in several
  pieces, such as a person behind a pole, keeps the number of its track on such frames, and gets one
  box. MOTS, DAVIS, COCO and BDD100K keep that number as well. All frames are written, also
  those without objects, and named by their number. Class names go into `gt/labels.txt`, as
  CVAT does it. As the images get new names, *MOT* and *MOTS* are not written into the folder
  that your images are in, unless they are called so already. Boxes that a dataset marks as
  not to be scored are left out when it is opened.
- *DOTA* has no spaces in class names, so they are written with hyphens. Outlines become the
  smallest turned box around them.
- *Pascal VOC* holds upright boxes only, so outlines and rotated boxes are written
  as the box around them.
- *WIDER Face* knows only faces, so all boxes are written as such; its marks for blur,
  expression, light, pose and how much is hidden go in and out. *KITTI*, *Open Images*,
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

## Was it written rightly?

After an export, **Read It Back** opens the folder as another program would and compares it with the
project, class by class. What a format has no place for shows there.

## Images with other names

When you save a project, it notes what is in each labelled image. If images are renamed later in the
same folder, their labels find them again. Two images that are exactly the same cannot be told apart.

## What stays together

*Together*, beside the split in the export window, says which images are one recording: by folder, by a number in
the name, or none. A recording goes into one part, training or validation, never into both.
