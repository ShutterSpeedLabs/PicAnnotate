# Training data for vision-language models

These models learn from pairs of a prompt and an answer about an image. *File >
Export Dataset* writes them from what is in the project, with a training script
for one GPU. This page is about the models, the samples made from your boxes,
what the classes are called, the check before an export, small objects, video, the
training itself, and comparing the result with your labels. Captions and questions can
be drafted by an AI model of your own: [Drafts](DRAFTS.md).

## Models

| Format | For | Boxes | Outlines | Keypoints | Languages |
|---|---|---|---|---|---|
| PaliGemma | PaliGemma, PaliGemma 2 (224, 448, 896 px) | yes | yes | learnt | many |
| Gemma 4 | all sizes | yes | yes | learnt | many |
| Qwen3-VL and newer | Qwen3-VL, Qwen3.5, 3.6, 3.8 | yes | no | yes | many |
| InternVL 3 and 3.5 | the versions whose names end in `-HF` | yes | no | no | many |
| Florence-2 | base (0.23 billion parameters) and large (0.77) | yes | yes | no | English |

Every format words its prompts and answers as the model's own makers do, so
training starts from what the model knows. "Learnt" means that the model has no form
of its own for it and learns ours from your data. Where it says no, such samples are
left out and the export says how many; polygons still count as boxes.

**Not for Qwen2.5-VL.** It counts boxes in pixels of the resized image, so the
numbers would be wrong for it.

Which one? Florence-2 trains in the shortest time and answers fastest, and is a good
first try for finding objects. For questions, descriptions and Hindi take Qwen,
InternVL, Gemma 4 or PaliGemma. *Check Dataset* says for each model and image size how
many of your objects are too small to be seen, which often decides it.

The Qwen and InternVL exports can also write their samples as LLaMA-Factory and
ms-swift read them. Every export has a `README.md` with the prompts it uses and the
commands to train.

## Which images are used

Lists of objects, counting and "nothing here" come only from images marked
*Boxes Complete* (Annotate menu). Other images still give their captions,
questions, image text and phrases.

## Questions made from your boxes

| Choice in the export window | Asked | Answered |
|---|---|---|
| Is it there? | Is there a car in this image? | yes / no |
| How many? | How many cars? | 3 |
| What is there? | What objects are in the image? | car, person |
| Where in the image? | Where is the bus in the image? | on the left / in the middle / on the right |
| Left or right of another | Is the car to the left of the bus? | yes / no |
| | On which side of the bus is the car? | left / right |
| Find "the car on the left" | the outermost object of a class, by its place | its box |

They need no typing and are as right as the boxes are. What makes them useful is
which of them are chosen. A model that is mostly asked about things that are
there learns to say yes. So, over all training images, and over the validation
and test images each by themselves:

- every class gets as many questions with "no" as with "yes", and half of the
  "no" images are ones where the class would be expected, because it often comes
  with what is on the image;
- numbers, places and lists are spread as evenly as the images allow, and the
  commonest answer is never more common than the second;
- left and right, yes and no come in equal numbers.

A question is left out when the boxes do not settle it: "the bus" needs exactly
one bus, left and right need a clear gap, and a class is passed over on images
where one of its objects is smaller than 1.5% of the image, or is part of a
crowd region. A class that is on every image gets no "is it there?". A question
you wrote yourself is not asked a second time. No image gets more than the number
you choose, 5 to begin with. While nothing changes, a project gives the same
questions in every export.

Two more kinds come from the phrases you write on shapes in the Text panel: the
box is given and the phrase is the answer (*Name what is in a box*), and for
shapes with an outline, the outline is asked for by the phrase.

## Names and questions

*Annotate > Names and Questions for Training* holds what the datasets call your
classes. Your own class names stay as they are.

- **Name in training:** everyday words, as the model knows those already:
  "traffic light" and not `TrafficLight_01`. *Suggest Names* fills them in. Two
  classes with the same name become one class in the dataset.
- **Several of them:** for "How many ...?", when it is not worked out right. For
  what nobody counts, such as vegetation, type the name itself.
- **Other words:** used in some of the questions, so that the model understands
  them too.
- **Hindi name:** questions in Hindi are made for classes that have one. Choose
  Hindi in the export window. *Hindi, several* is the form that goes before
  "की संख्या", such as कारों for कार; it is worked out, and can be typed where that is
  wrong.

The table shows the classes that have objects. Tick the box below it for the
others.

The second tab holds the wordings of the questions, several for each, in English
and Hindi. Write one a line; `{class}`, `{a}` (with "a" or "an"), `{classes}`,
`{first}`, `{second}` and `{side}` are filled in. The English ones start with the
form PaliGemma was trained on, where there is one.

## Check before training

*File > Check Dataset*, or *Check First* in the export window, looks at what an
export would write and says what to put right. It changes nothing. Click an image
to go to it, where the boxes in question are selected; correct it, and check
again.

| It finds | Why it matters |
|---|---|
| Images that are not marked complete, or not used at all | They give fewer samples than they could |
| Objects too small for the model and image size you chose | Under one and a half image tokens a side the model has to guess |
| Validation images that look almost like a training image | The score comes out too high. *Move Them into Training* settles it |
| The same image twice in training | Extra weight, and perhaps two different labels |
| Objects boxed twice, boxes under 3 pixels, boxes outside the image | They teach mistakes |
| Classes with few objects, or only on validation images | They cannot be learnt |
| Class names that look like codes, names missing in Hindi | See above |
| Questions with two answers, or nearly always the same one | The model learns the answer and not to look |
| Captions used on several images, or naming something that has no box | One of the two is wrong |
| Answers longer than the model is used to, or can write at all | It may stop before the end |
| What the chosen model has no answer for | Those samples are left out |
| Text nobody has reviewed | Left out, or its mistakes are learnt |
| Too few training or validation images | The score says little |

The *Samples* tab counts each kind of sample and shows examples exactly as the
model gets them.

The limits are rules of thumb. The size limits are worked out from how the models
cut an image into tokens; they are not measured on your images.

## Small objects

A model gets every image at one size, so that a person far away can become smaller than
anything it can see. *Check Dataset* says how many of your objects that is. In the
export window, *Model sees* is the size you will train with, and *Small objects: Also
parts* cuts out parts of the images as further training images:

- only where an object is too small in the whole image and large enough in a part, and
  in as few parts as that needs;
- only from images marked *Boxes Complete*;
- the edges of the parts move a little, so that they pass between objects where they can;
- an object at the edge of a part is cut where most of it is inside. Where less is
  inside, that part gives no list of its class, as nobody can say whether the object
  belongs in it.

Parts stay in the same part of the dataset as their image. When you use the trained
model, cut images in the same way and put the results together.

*Frames to use: One in 10* takes every tenth frame of a video. Neighbouring frames are
nearly the same and mostly cost time.

## Clips, chats and events

Qwen, Gemma 4 and InternVL take several images at once. The *Clips* panel is for that:

- **Clip chat:** questions about a stretch of the video. *Here* sets its beginning or end
  to the frame shown.
- **Image chat:** questions about several images, or several questions in a row about one.
  Later questions may refer to what was said before.
- **Event:** something that happens, with its beginning and end. From events the export
  makes "When does it happen?" and "What happens from 3.2 to 5.0 seconds?".

When all events of these kinds are marked, tick *All events of these kinds are marked*.
Then the model is also asked for everything that happens, and for things that do not.

For a folder with the frames of a video, say how many images make a second. The export
gives the model 2 frames a second and at most 32 of a clip; both can be changed.

Clips that show the same frames are all in training or all held out. Where one event follows
the other all the time, one stretch of the video is held out, and the export says so.

## Train

*AI > Train a Vision-Language Model* runs the script that lies beside an export, with the Python
environment that the [workstation's setup script](WORKSTATION_UBUNTU.md) makes.

1. Choose the exported folder, or export one from there.
2. Tick *Only a quick try* the first time: 20 steps show within minutes whether
   everything works.
3. Press *Start*. The window shows the loss, the time left and the memory of the card.

The training is a program of its own. It goes on when you close the window or
PicAnnotate, and is found again when you open the window. *Stop* saves after the step
it is at, and *Continue* goes on from there. Afterwards the model answers the held-out
samples, and the window shows a score for each kind.

If the memory is not enough: fewer samples *at once* (and more times), a smaller image
size, a smaller model, or *4-bit*.

The same from a terminal: `python train_qwen.py --help` in the exported folder.

## Compare with your labels

*AI > Compare a Trained Model* shows where the model's answers differ from the labels:
for each class how much it found and how much of that is right, and the images that
differ most. Click one: labels the model missed are selected, and what it found besides
is drawn dashed. Accept it in the Predictions panel where a label is missing.

This finds mistakes in the labels as often as in the model. For that, choose *training*
samples in *Then score*, raise their number, and press *Score Again*.
