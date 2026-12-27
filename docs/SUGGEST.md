<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Suggest labels

*AI > Suggest Labels* (Ctrl+Shift+G) has AI models suggest every kind of label for a whole folder of
images, or a video, from one window. **Everything stays a suggestion until you accept it**, and no
export writes what nobody has accepted.

## 1. What is on the images

**Propose Classes** has a model that sees look at 20 images from all over the folder. It lists the kinds
of objects that could be labelled, and what can be said of whole images, such as *night* or *rain*. What
is on a good part of the images is ticked. Untick, rename, remove and add before you go on: nothing runs
by itself. *For example ...* above takes what the model cannot know, such as "thermal images from a car".

You can also type the classes yourself. Those of the project stand there already.

## 2. What to suggest

| | |
|---|---|
| Boxes around objects | with their exact outlines by SAM, or in a video followed as tracks |
| Words in the image | with their places, by the [built-in reader](DRAFTS.md#the-built-in-text-reader) for Hindi and English |
| A caption, questions with answers | in English, Hindi or both |
| Classes of the whole image | you see how many images each class would get before you take them |

## 3. With what

**Finds objects.** PicAnnotate suggests one of three when it knows your classes:

- the **detector**, when it knows all of them. It is the quickest. On thermal and other unusual images
  it misses much. It also understands other words for its classes: a *pedestrian* is found as a *person*, and called as you called it.
- a model that **finds what is written**, Grounding DINO or SAM 3, when it is there
  ([Model Manager](AI_SETUP.md#2-model-files)).
- **the model that sees**, for everything else, and worth a try on thermal images. A large one such as
  Qwen with 35 billion parameters gives good boxes; small ones often put them beside the objects.

**On which computer** objects, outlines and words are found is asked for every run, when you have
[another computer](REMOTE.md). When its graphics card is nearly full, because a language model runs there,
the window says so.

**Writes and sees** is a server for vision-language models, as for [drafts](DRAFTS.md#the-server):
Ollama, llama.cpp, LM Studio or vLLM on one of your computers, or a [service](AI_SERVICES.md).

## Try ten, then all

**Try 10 Images** takes ten from all over the folder. Look through them, change classes or how sure it has
to be, and try again. Then **The Other ...** does the rest, in batches. **Pause** ends after the image that
is being looked at; what is finished stays, and you can go on later, also on another computer.

In a video, objects are looked for about six times a second and followed in between, so that each keeps one
number. *Try Two Seconds* shows how well that goes from the place where you are. Texts and classes of images are written for one frame every
five seconds.

## Accept

| | |
|---|---|
| **Next to Check** | goes to the next image with suggestions |
| **Accept This Image** | takes its boxes and texts, and goes on |
| *Predictions* panel | one by one, or everywhere; *Min score* hides unsure ones before |
| *Text* panel | captions and questions one by one, or corrected |

Of a track, one box accepted or rejected is the whole track. Undo takes each of these steps back.
Everything can be edited afterwards like labels made by hand.
