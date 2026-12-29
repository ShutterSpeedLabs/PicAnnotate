<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Finding objects, fields and review

Ways to let models do the first pass, and ways to put right what is wrong.

| You want to | Use |
|---|---|
| find anything that you can name | [Find by text](#find-by-text) |
| have outlines instead of boxes | [Outlines](#outlines), or paint them: [the brush](#brush-eraser-and-magic-wand) |
| find all tracks of a video | [Find tracks](#find-tracks) |
| track what you have marked, and watch | [Track and correct](#track-and-correct) |
| follow what you have marked, in one go | [Follow with SAM](#follow-with-sam) |
| know what to label next, or sort images | [Similar images](#similar-images) |
| find mistakes in the labels | [Label mistakes](#label-mistakes) |
| check what others have done | [Review](#review) |
| check images and labels by measuring, or search | [Quality, search and scores](QUALITY.md) |
| label things that look like a selected one | [Find More Like These](QUALITY.md#find-more-like-these) |

## Find by text

**AI > Find by Text** switches the *Predictions* panel to *Find by text*. Write what to
look for, with commas between: `forklift, yellow helmet, pallet`. Then *Run on frame* or
*Run on all frames*.

- What is found appears as predictions, drawn dashed, until you accept it.
- Plain English words for things work best. "Person with a red bag" is understood in part
  only: the model finds persons and bags.
- Leave the field empty to look for the classes of your project, by the names that they
  have in training data.
- What was found as "pedestrian" goes to the class that is called so, or that has it as a
  training name or as one of its other words (Annotate > Names and Questions for Training).
- The scores are lower than those of a detector. Set *Min score* to about 0.3.

The model is Grounding DINO. The Model Manager fetches it: the light one (204 MB) for a
processor, which takes some seconds an image, and the full one (719 MB) for a graphics card.

**SAM 3** does the same better, and draws the outline of each object as well. It also says
whether there is any such thing in the image at all, so it does not take a cat for an
elephant. It comes in two sizes, and both are large:

| | Size | For |
|---|---|---|
| SAM 3 (light) | 770 MB | a processor: 15 to 30 seconds an image, with 6 GB of free memory |
| SAM 3 (full) | 1.7 GB | a strong graphics card |

SAM 3 is under Meta's own [SAM License](https://github.com/facebookresearch/sam3/blob/main/LICENSE).
It is free, also for products, but **not for military, weapons, nuclear or espionage use**, and
whoever downloads it agrees to that. The Model Manager says so before it fetches anything, and
the installers do not contain it.

## Predictions stay

What a model found and you have not accepted yet is saved with the project, in a section of its
own: exports never contain it. So a run over ten thousand images can be looked through on
another day. *Run on all frames* notices what the same model has looked at already and offers to
go on with the rest: after a stop, or when the folder has grown. With autosave on, the recovery
copy has the results of a run that is still going. *Preferences > Save predictions in the
project file* turns this off.

## Outlines

Tick **Outlines, traced by SAM** in the *Predictions* panel, and everything that is found as
a box gets an outline as well.

**AI > Boxes to Outlines** does it for boxes that are there already: the selected ones, those
of this image, or all, of one class or of every class. Class, texts and fields stay. A box
stays a box where the outline does not fit it, and so do locked boxes, boxes of tracks, and
those of classes that may not be polygons. One undo takes all of it back.

Both use the SAM that is chosen in the Model Manager. MobileSAM is built in. **SAM 2.1** draws
closer outlines; its two halves are fetched together:

| | Size | For |
|---|---|---|
| SAM 2.1 tiny | 155 MB | a processor (3 seconds an image) |
| SAM 2.1 base+ | 327 MB | a graphics card |
| SAM 2.1 large | 910 MB | a strong graphics card |
| SAM 3 | 949 MB | a strong graphics card; [its licence](#find-by-text) |

Outlines by SAM 2.1 large were wrong through Vulkan on a simulated card; the program notices
that and calculates them on the processor ([details](GRAPHICS_CARDS.md#decided-on-23-december-2026)).

## Find tracks

**AI > Find Tracks** looks at every frame of a video, or of a folder with the frames of one,
and makes a track of each object: a detector finds the boxes, and they are linked by where
the object should be next (after ByteTrack). Boxes that the detector is unsure of continue a
track but never start one, so an object that is half hidden keeps its track.

- *What the detector knows* finds the 80 everyday classes; name the ones you want. *Words
  that you write* finds anything, more slowly.
- Each track gets keyframes only where its movement changes, so it is easy to correct.
- An object that is gone for more than a third of a second is marked as gone, and comes back
  into the same track within a second.
- Objects that have a track already are left out: run it again after correcting some.

How good it is depends on what the detector sees. Measured on four of FLIR's street videos
(the first 60 frames of each) against FLIR's own tracks of people and vehicles, with the
smallest detector, D-FINE S:

| Video | FLIR's tracks | Tracks found | FLIR's boxes found | Boxes that FLIR does not have | Changes to another object |
|---|---|---|---|---|---|
| `FkqC...` | 7 | 6 | 58% of 420 | 74 | 0 |
| `RMxN...` | 30 | 27 | 71% of 1,309 | 324 | 25 |
| `dvZB...`, against the sun | 11 | 1 | 2% of 490 | 0 | 0 |
| `YnfP...`, glare at night | 1 | 2 | 0% of 60 | 87 | 0 |

So it is a first pass that wants checking, and on hard videos it finds next to nothing. The
larger detectors have not been measured.

## Track and correct

Mark the objects on the first frame, with boxes or outlines, and choose **Track From Here** in the
*Tracking* panel. The video goes on in the window, and every object keeps its class.

1. **Pause** with Space, or a click on the image.
2. **Correct** what is wrong, **draw** what is new, delete what should end here.
3. **Go On** (Space): everything on this frame is followed from here, as it is now.

- **Each frame follows from the one before**, so after a correction the next frames follow it.
  What you drew or corrected on a later frame earlier on stays as it is: tracking goes on from it.
  Only what tracking itself wrote is replaced.
- **It pauses by itself** when an object is lost or the model is unsure, when a new object of your
  classes is seen, and after so many frames. Each can be switched off.
  - *Lost*: **It Has Left** ends the search for it; **Place It Here** puts its last box on this frame,
    to be moved. Going on without either keeps looking.
  - *New*: drawn dashed. Enter accepts all, a click one, Delete refuses them; those are not asked about
    again. The detector has to know the class by its name.
- **One frame in** 5 tracks every fifth frame; the boxes between are filled in.
- **Show each for** keeps every frame on the screen for up to 5 seconds.
- *Only the Selected Shapes* tracks what is selected.
- Each stretch between two pauses is one step to undo.

| Model | What it follows | Hidden objects |
|---|---|---|
| Automatic | EdgeTAM on a processor, SAM 2.1 on a graphics card or another computer | found again |
| EdgeTAM, SAM 2.1, SAM 3 | boxes and outlines, several | found again |
| Simple tracker | boxes, several; fast | mostly lost |

## Follow with SAM

Select one or more boxes or outlines and choose **AI > Follow with SAM** (or the button in the
*Tracking* panel). SAM follows them forward or back through the video and makes a track of
each:

- with **an outline on every frame**, or
- with **a box and few keyframes**, which is quicker to correct by hand.

It keeps a memory of what each object looks like. So it notices when one is hidden, marks the
gap, and finds the object again afterwards. *Stop* keeps what was followed by then. Where it
goes wrong, correct that frame, select the object and follow again from there: what lies before
stays. All of it is one step to undo.

| Model | Size | A frame takes |
|---|---|---|
| EdgeTAM | 65 MB | about a second on a laptop's processor |
| SAM 2.1 tiny | 166 MB | about 4 seconds there; for a graphics card |
| SAM 3 | 1.9 GB | too long on a processor; for a strong graphics card ([its licence](#find-by-text)) |

Each further object adds about half of that. The window offers ten seconds of video at first,
since a mistake in the middle spoils the rest.


## Brush, eraser and magic wand

For outlines that are quicker to paint than to click:

| Tool | Key | What it does |
|---|---|---|
| Ellipse | `U` | drag; with Shift a circle |
| Brush | `B` | adds to the selected outline, or begins a new one |
| Eraser | `E` | takes away from the selected outline, or from the one you begin on |
| Magic wand | `W` | takes the area of one colour; hold and pull right for more, left for less |

- `[` and `]`, or Shift with the wheel, change the size of the brush.
- The right button, or Alt, does the opposite: the brush takes away, the eraser adds.
- Ctrl+click chooses another outline to go on with. Esc begins a new one, and once more goes
  back to *Select*.
- Erasing through the middle leaves two parts of **one** object; painting a bridge joins them.
  Holes stay holes.

What you paint is kept as a polygon, exact to about a pixel, so everything else works with it:
SAM, fields, tracks and every export. *Edit > Outlines* has **Join**, **Cut Out** (the smaller
selected ones out of the largest), **Fill Holes** and **Simplify**.

## Similar images

**AI > Find Similar Images** looks at every image once with the built-in CLIP, about ten a
second (of a video, one frame a second), and answers three questions:

- **Images like the one that is shown.**
- **Images that show:** what you write in English, such as *a street at night in the rain*.
- **Images worth labelling first:** those that differ the most from what is labelled already and
  from each other. Labelling these teaches a model more than labelling neighbours in a video.

*Show Only These in Frames* lists them in the *Frames* panel, to go through them, and *Give Them
This Class* sets a class of the whole image for all of them at once. What CLIP saw is kept in the
program's cache folder, never beside your images; an image that has changed is looked at again.

## Label mistakes

**AI > Find Label Mistakes** has a model look at the images that you have labelled. Where it
sees something else than the label says, one of the two is wrong. The list has the likeliest
mistakes first:

- an object **without a label**,
- **another class** than what the model sees,
- a **box that does not fit**,
- a label where **nothing is seen**. Small and hidden objects are often missed by models, so
  these come last.

A click goes to the image, with the model's view drawn dashed. One button corrects the label as
the model sees it, the other says that the label is right. The detector judges the everyday
classes it knows; *find by text* judges all of them by their names, less surely. Images without
labels that are not marked done are left out: they are unfinished and not wrong.

The model is often the one that is wrong. This finds candidates; you decide.

## Detectors

| | Licence | Size |
|---|---|---|
| D-FINE S, M, X | Apache-2.0, also for products | 42, 79, 251 MB |
| RF-DETR Nano, Small, Medium | Apache-2.0, also for products | 108, 115, 121 MB |
| your own | what you decide | [trained here](TRAIN_DETECTOR.md) |
| YOLOv8, YOLO11 | AGPL-3.0 | [made by you](AI_SETUP.md#3-exporting-the-models) |

D-FINE S is in the installers.

## Fields

A class can have fields: what is said about every object of it, such as *colour* (red, blue,
white), *damaged* (yes or no), *wheels* (a number) or *plate* (a text). Edit the class in the
*Labels* panel to add them. When a shape of the class is selected, its fields are below the
list of shapes; with several selected, all of them are set at once.

On a track a field counts for the whole track. Tick *Changes* for one that may change on the
way, such as *braking*: then it counts from the current frame on.

The values are in the project and in COCO's `attributes`. CVAT's attributes come in as fields.

## Review

When images are marked done (Annotate > Mark Frame Done), **Annotate > Review** goes through them:

- **Right** marks the image checked and goes to the next one.
- **Needs Fixing** asks what is wrong. Whoever opens the image sees the note above it, and
  *Annotate > Next Image to Fix* goes from one to the next. **Fixed** puts it back in line.

In a project where nobody marks images done, the review takes every image with something on
it. The *Frames* panel shows and filters all of this: *Done, not checked*, *Needs fixing*,
*Checked*.

Exports leave out images that need fixing, and can be limited to those that were checked.
