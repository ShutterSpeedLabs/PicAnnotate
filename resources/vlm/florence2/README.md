# Florence-2 fine-tuning data (exported by PicAnnotate)

Florence-2 is a small model (base 0.23 and large 0.77 billion parameters): quick to
train and fast to run. It knows only English, so samples in other languages are left
out.

## What is here

- `images/` — every exported frame.
- `train.jsonl`, `val.jsonl`, `test.jsonl` — one training sample per line:
  `{"image": "images/x.jpg", "prefix": "<OD>", "suffix": "car<loc_40><loc_120><loc_300><loc_410>", "task": "detect_all"}`.
- `train_florence2.py`, `vlm_run.py`, `vlm_scoring.py`, `requirements.txt` — a starter training
  script and its scoring.

An image keeps its split in later exports of the same project, so scores stay
comparable.

## What the samples claim

Samples that list everything of a kind (finding every object of a class, reading
and locating all the text), or that answer with nothing, come only from images
marked *Boxes Complete* in PicAnnotate. Other images give their captions,
questions, image text and phrases only. Text a model wrote is left out until you
accept it in the Text panel, unless you chose to include it.

## Answers

Coordinates are `<loc_0>` to `<loc_999>`, x first. A name is written once, with all of
its boxes after it. This is how Florence-2 itself writes its answers.

| task | prefix | suffix |
|---|---|---|
| `detect_all` | `<OD>` | `car<loc×4><loc×4>bus<loc×4>` (empty if none) |
| `detect_class` | `<OPEN_VOCABULARY_DETECTION>car` | `car<loc×4><loc×4>` (empty if none) |
| `refer` | `<CAPTION_TO_PHRASE_GROUNDING>the red car on the left` | `the red car on the left<loc×4>` |
| `segment`, `refer_segment` | `<REFERRING_EXPRESSION_SEGMENTATION>car` | the corners, `<loc_x><loc_y>...`; several objects each in `<poly>...</poly>` |
| `region_caption` | `<REGION_TO_DESCRIPTION><loc×4>` | `the red car on the left<loc×4>` |
| `region_text` | `<OCR_WITH_REGION>` | `STOP<loc×8>`: four corners, clockwise from the top left |
| `caption` | `<CAPTION>` | the caption |
| `ocr` | `<OCR>` | the text |
| `question`, `question_count`, ... | `<VQA>How many cars?` | the answer |

`<VQA>` is not one of Florence-2's own tasks and is learnt from your data. It has no
format for keypoints, so these are left out. Outlines have only the corners that shape
them, as an answer has room for 1024 tokens. Use the same prefixes when you ask the
trained model.

## Training on an RTX 5090 (32 GB)

```
python -m venv venv
venv\Scripts\activate
pip install torch torchvision --index-url https://download.pytorch.org/whl/cu132
pip install -r requirements.txt
python train_florence2.py --steps 20      # a quick try
python train_florence2.py
```

The whole model is trained, not an adapter, and saved to `florence2-tuned/`; then the
validation split is scored, one line per task. `--model florence-community/Florence-2-large`
is the larger one. With only a few hundred images try `--freeze-vision`. `--eval-only`
scores a saved model again, and `--eval-split test` uses the test split.

Every image is squeezed to 768 x 768 pixels, whatever its shape. *Check Dataset* in
PicAnnotate says how many of your objects are too small for that.

The easiest way is *AI > Train a Vision-Language Model* in PicAnnotate, which runs this script and shows
how it goes. In a terminal, `--save-steps 200` keeps a checkpoint every 200 steps, a file
named `STOP` in the output folder ends the training after the step it is at, and
`--resume` goes on from the last checkpoint.

## Reading the scores

- **detect, refer, region_text, segment:** a box counts when its label is right and it
  overlaps the labelled one by at least half. *Precision* is the share of the
  model's boxes that are right, *recall* the share of yours it found, *F1* both in
  one number.
- **caption, question, ocr:** the share that matches your text exactly. That is
  strict for captions; read a few of the printed answers as well.
- **question_present, question_side_yes_no:** half right is no better than
  guessing. The line also says how often the model said yes: far more often than
  "right would be" means that it has learnt to say yes.

The script was run by PicAnnotate's authors with the base model on a computer without a
GPU: after 45 steps it gave back the 12 samples it had been trained on. That shows that
every step works, not how well a model does on new images. Check the first log lines
before a long run, and try `--steps 20` first.

What the model said to each scored sample is in `answers_val.jsonl` in the output folder.
*AI > Compare a Trained Model* in PicAnnotate shows where that differs from your labels.
`--eval-split train --eval-samples 2000 --eval-only` does the same for the training
samples, which finds labels that are wrong or missing.
