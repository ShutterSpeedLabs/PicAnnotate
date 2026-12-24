<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Drawing and arranging

The tools for boxes, polygons, lines and points are in the toolbar; the brush and the magic wand
have [a page of their own](FINDING_AND_REVIEW.md#brush-eraser-and-magic-wand). This page has the
rest.

## Shapes

| Tool | Key | How |
|---|---|---|
| Ellipse | `U` | drag; with Shift a circle. It can be turned and resized like a box |
| Curve | in the polygon and polyline tools | hold and pull while you set a point: it gets handles. Click a point of a curve to see its handles; with Alt one of them moves alone, which makes a corner. *Edit > Outlines* makes a whole outline curved or straight |
| Scissors | `I` | click along an edge; the line between two clicks follows it |
| Cut | `X` | draw a line through an object: it becomes two |
| Snap to Neighbours | `G` | new points sit on the outline beside them, so nothing is left between two areas |

Formats that know no ellipses or curves get fine polygons.

## Several objects

**Edit > Arrange**:

- **Group**: objects that belong together, such as a rider and a bicycle. They stay objects of
  their own.
- **Link**: how one belongs to the other, with a word: *rides*, *holds*.
- **To the Front, To the Back**: which one covers the other. Mask images show the one in front.
- **Partly Hidden, Cut Off by the Edge**: written to VOC, KITTI, CVAT and COCO.

**Edit > Copy to Other Images** puts the selected objects on the next images, for a camera that
does not move.

## Classes in levels, and fields that depend on others

A class can be a kind of another: *vehicle > car > taxi*. Set *Is a kind of* when you
add or edit the class. Searching for *vehicle* then finds cars too.

A [field](FINDING_AND_REVIEW.md#fields) can depend on another one: *plate* only where
*kind = vehicle*. Fields can also belong to the image as a whole, such as *weather*.

## Quicker with the keyboard

- **Annotate > Next Image after Each Shape**: draw one box, and the next image comes.
- **Annotate > Fill in Fields**: goes from object to object; you only answer.

## Turned view

**View > Turn** shows the image turned, by 90 degrees or any angle. Images and labels stay as
they are; it only makes drawing easier.

## Tracks

In the *Tracking* panel, for selected tracks: make one of boxes that you drew one by one, **cut**
it in two where it went over to another object, **join** two that are one object, and **swap** two
from a frame on.

## History

**Edit > History of This Image** (`Ctrl+H`) lists every change of an image, by hand, by a model or
by an agent, with a picture of what it did. *Restore* brings an earlier state back. It is kept
beside the project when you save, so it goes back further than undo.
