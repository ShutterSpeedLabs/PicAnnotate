<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Labelling screens

**Dataset > Labelling Screens** puts your own questions beside images, pairs of images or videos.
Build a screen from parts, or begin with one that is ready:

- one image with questions
- the better of several answers
- two images side by side
- a video in pieces

## Designing

Buttons on the left add parts; drag them on the grid, and pull the lower right corner to make them
larger. On the right you write the question, its options, and the name that the answer has in
exports.

| Shows | Asks |
|---|---|
| Image, with all drawing tools if you like | Choice, one or several |
| Second image | Stars |
| Video, with a line of time | Number, date, text |
| Sound: a recording beside the image with the same name, or the video's own | Order: drag into the right order |
| Heading, explanation | Better answer |

- **Only when:** a question that is shown only for some answers, such as `usable = no`.
- **Has to be answered:** *Next* waits for it.
- **Also a class of the image:** the choice is set as [image class](DATASETS.md) as well.
- **Try It** opens the screen without keeping anything.

## Using one

The keys `1` to `9` answer the first open question, `Ctrl+Enter` goes on, `Ctrl+Backspace` goes
back. With drawing tools, the image of the main window moves into the screen, with all its tools
and undo, and comes back when you close it. You can stop at any time; next time it opens at the
first image without an answer.

Answers are saved with the project. *Save Answers* writes them as JSON lines or as a table.

## Pairs of images

*Second Images* says which belongs to which: by the name (`_visible` becomes `_infrared`), or by a
table with two columns. The second images are in the same project or in another folder.
Where every sequence has the same names, the folders say which one belongs to it.

Both are zoomed and moved together. **Copy Labels Across** gives the second image the labels of
the first one. When two cameras do not see quite the same, press **Match Points** and click three
spots on both images, far from each other: from then on labels are moved to fit. For a second
folder, *Labels for the Second Images* makes a project with all of them.

## Better answers

Models learn what you prefer from pairs of answers. Bring them in **from a file** (JSON, JSON lines
or CSV with the image, the question and the answers), or **ask two models** the same questions.
Then choose with a screen that has the part *Better answer*. The answers come in a mixed order and
without the names of the models, so that these do not sway you.

*Save for Training* writes them as chosen and rejected answers, as the `DPOTrainer` of
[TRL](https://huggingface.co/docs/trl/dpo_trainer) reads them, with a script to start from.
Questions about one image stay together in training or in validation.
