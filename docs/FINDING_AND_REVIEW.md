<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Finding objects, fields and review

Four ways to let models do the first pass, and two that help you put it right.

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

## Detectors

| | Licence | Size |
|---|---|---|
| D-FINE S, M, X | Apache-2.0, also for products | 42, 79, 251 MB |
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
