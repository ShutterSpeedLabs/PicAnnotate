<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Quality, search and scores

Everything here is in the **Dataset** menu. Nothing changes your image files, and every change
of labels can be undone.

| You want to | Use |
|---|---|
| see all images or objects at once, and change many together | [Explore and Search](#explore-and-search) |
| find bad images and labels that cannot be right | [Check Quality](#check-quality) |
| have an AI model judge labels, images and texts | [Check Quality with AI Models](#check-quality-with-ai-models) |
| know what is in the dataset | [Statistics](#statistics) and the [map](#map) |
| know how good a model is, and where it fails | [Scores](#scores-of-a-model) |
| compare two people's labels, or old and new ones | [Compare with Other Labels](#compare-with-other-labels) |
| label many things that look alike | [Find More Like These](#find-more-like-these) |

## Explore and Search

*Images* and *Objects* show everything as small pictures. Select many (click, Shift, Ctrl, or
drag) and give them a class, a tag, a part (training, validation, test), leave them out, or
delete them, in one step.

The line at the top searches:

| Write | To find |
|---|---|
| `car` | images with a car |
| `car >= 3 and not person` | at least three cars and nobody |
| `car(width < 20 and colour = red)` | a red car less than 20 pixels wide |
| `"traffic light" or truck` | names of several words go in quotes |
| `part = val`, `state = "needs fixing"`, `tag = night`, `name = clip_01*` | by part, state, tag or file name |
| `finding = blurred` | what the quality check found |
| `like = "a street at night"` | by what the image shows, as CLIP understands it |

The question mark beside the line lists all rules. A search can be kept under a name; it is
saved with the project.

**Tags** are words for sorting, such as *odd* or *ask later*. Exports do not contain them.
**Left out** images stay in the project; exports, checks and training skip them.

## Check Quality

Reads every image once and lists what is wrong or unusual, the worst first:

| Images | Labels |
|---|---|
| cannot be opened, or end too early | the same object labelled twice |
| blurred, dark, bright, flat | outside of the image, or without size |
| one even area | tiny, or of an unusual size or shape for the class |
| of another size than the others | outlines that cross themselves |
| there twice, or nearly | fields left empty that others have filled in |
| the same scene in training and in validation | classes with few examples, or missing in validation |
| grey and colour mixed | tracks that jump |

What is unusual is measured against your own images, not against fixed numbers: thermal images
are softer and flatter than photographs, and would all be reported otherwise.

Images from a camera that stands still are nearly the same, and yet worth keeping when people
or cars in them have moved. They only count as "there twice, or nearly" when their labels are
at the same places. Where nothing is labelled yet, the images are compared spot by spot instead;
a small object that moved a little can be missed, so look at them before you leave them out.

Each finding can be shown, tagged, or marked as right, which is remembered. Images can be left
out; doubled boxes can be removed and boxes cut at the edge. The report can be saved as a web
page or a table.

## Check Quality with AI Models

A vision-language model on your computer or network (Ollama, llama.cpp, vLLM, LM Studio)
answers what cannot be measured:

- **Labels:** is this really a *car*? Does the box fit?
- **Missing labels:** which of your classes are there without a box?
- **Images:** usable, or is something in the way?
- **Texts:** is the caption true, the answer right?
- **Your own questions**, about images or objects, with the answer that counts as a finding.

A small model looks at everything first. A stronger one gets only what the first objected to or
was not sure about, and is not told the first's answer. When both object, the finding comes
first in the list. The second step can be left out.

Start with the **trial**: 30 images, how long the whole will take, and, once you have said which
findings are right, how often each model was. Answers are kept, so a stopped run goes on, and
nothing is asked twice.

## Statistics

Objects and images of each class, sizes, places as a heat map, objects per image, classes that
appear together, values of fields, lengths of tracks. A click on a bar shows those images. The
tables can be saved as CSV. When you change labels while this page is open, **Count Again** brings
the numbers up to date.

## Map

Every image or object as a dot; those that look alike lie close together. Draw a line around
some to select them. Colour them by class, tag, part or finding: a dot in the wrong cloud is
often a wrong label.

## Scores of a Model

Runs a model over your labelled images, or reads the results of another program (COCO's
`results.json`, YOLO's text files), and measures it by the rules of COCO: AP, AP at 50 and 75 %,
by size, for each class; the curve of precision and recall; the best threshold; which classes
are taken for each other. The numbers are the same as those of COCO's own program, which our
tests compare.

Of images on which another program found nothing, its file mostly says nothing. The complete
ones count too, of the parts (training, validation, test) that its results are about. The page
says how many these are, what belongs to no image here, and how numbers of images were read.

- **Search first:** only `tag = night`, or only `part = val`.
- **Every number leads to its images**: what was missed, taken for something else, found twice,
  or put in the wrong place.
- **Two models:** choose another run to compare with, and see the images where one is right and
  the other is not.
- **Least sure images:** those where the model hesitates, each from another scene. Labelling
  these teaches it the most.

## Compare with Other Labels

Opens a second set of labels for the same images: another person's, an older project, any type
that PicAnnotate reads. It says how much both agree for each class (with Cohen's kappa, which
leaves out agreement by chance) and lists every difference. Take over single ones, or all of a
kind.

## Find More Like These

Select one or more objects and press `Ctrl+Shift+F`. OWLv2 finds things that look like them on
this image, on others, or on all, and proposes them for you to accept. No words and no training
are needed. The model is fetched in the Model Manager (155 MB) and takes about ten seconds an
image on a laptop.

How well it works depends on the example. On FLIR's thermal images it found cars about as well
from one good example as from the word "car" (AP 0.52 to 0.64 against 0.57), but one of five
examples led it to nothing useful. The window warns when an example looks poor: choose one that
is large, sharp and whole.
