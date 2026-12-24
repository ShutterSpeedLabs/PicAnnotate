# PaliGemma fine-tuning data (exported by PicAnnotate)

## What is here

- `images/` — every exported frame.
- `train.jsonl`, `val.jsonl`, `test.jsonl` — one training sample per line:
  `{"image": "images/x.jpg", "prefix": "...", "suffix": "...", "task": "..."}`.
  `task` names the kind of sample and is only used for the scores.
- `train_paligemma.py`, `vlm_run.py`, `vlm_scoring.py`, `requirements.txt` — a starter LoRA
  training script and its scoring.

The validation and test splits are only written when you asked for them in the
export dialog. An image keeps its split in later exports of the same project, so
scores stay comparable.

## What the samples claim

Samples that list everything of a kind (`detect <class>`, `segment`,
`keypoints`, `read text`), or that answer with nothing, come only from images
marked *Boxes Complete* in PicAnnotate. Other images give their captions,
questions, image text and phrases only. `segment car` is left out for an image
where one car has an outline and another only a box, and likewise for keypoints.
Text a model wrote is left out until you accept it in the Text panel, unless you
chose to include it.

## Sample types

| Prefix | Suffix | From |
|---|---|---|
| `detect car ; bus ; person` | `<loc×4> car ; <loc×4> bus` (empty if none) | boxes, all classes at once |
| `detect car` | the cars only | boxes, one class at a time |
| `segment car` | `<loc×4><seg×16> car ; ...` | polygons |
| `keypoints person` | `<loc×4> person <locY><locX> nose <locY><locX> left_eye occluded ...` | skeletons and points |
| `caption hi` | the caption | Text panel |
| `answer en <question>` | the answer | Text panel |
| `answer en How many cars?` | `3` | boxes: counted, and likewise "is there ...?", "what objects ...?", "where is ...?" and "left or right ...?" |
| `ocr` | the text in the image | Text panel |
| `detect the red car on the left` | `<loc×4> the red car on the left` | text on a shape ("describes it") |
| `segment the red car on the left` | `<loc×4><seg×16> the red car on the left` | the same, on a polygon |
| `caption <loc×4>` | `the red car on the left` | the same, asked the other way round; `caption hi <loc×4>` for Hindi |
| `read text` | `<loc×4> STOP ; <loc×4> NO ENTRY` | text on shapes ("words in it") |

The box tokens are `ymin xmin ymax xmax`, each `round(v × 1023)` of the
normalised coordinate, as in PaliGemma's own training data. `keypoints` and
`read text` are not tasks PaliGemma was pre-trained on; it learns them from
your data, so ask it with exactly these words afterwards.

The answers of the questions made from boxes are balanced: as many "no" as
"yes" for every class, and the numbers, places and sides as evenly as the images
allow. Keep it so if you filter the samples.

PaliGemma gives `;`, `<` and `>` a meaning of their own. In class names and
phrases they are written as `,`, `(` and `)`.

Segmentation codes come from PaliGemma's mask encoder, which PicAnnotate runs
itself (AI › Model Manager › "PaliGemma mask encoder"). Without it,
segmentation samples are left out of the export.

## Training on an RTX 5090 (32 GB)

1. Use Linux or WSL2 (Ubuntu) if you can; it is the smoothest path for CUDA,
   bitsandbytes and flash attention. Native Windows also works for bf16 LoRA.
2. Create an environment and install PyTorch for CUDA 13 (driver 580 or later), then the rest:

   ```
   pip install torch torchvision --index-url https://download.pytorch.org/whl/cu132
   pip install -r requirements.txt
   ```

3. Accept the PaliGemma licence on the model's Hugging Face page, then
   `hf auth login`.
4. Train:

   ```
   python train_paligemma.py                                   # PaliGemma 2 3B, 448 px
   python train_paligemma.py --model google/paligemma2-10b-pt-448
   python train_paligemma.py --model google/paligemma2-3b-pt-896  # small objects, fine text
   ```

   The LoRA adapter is saved to `paligemma-lora/`, then the validation split is
   scored, one line per task. `--eval-only` scores a saved adapter again, and
   `--eval-split test` uses the test split.

The default of 3 epochs suits captions and questions. Boxes and masks usually
need more: Google trained the full model for 50 epochs on detection and 100 on
segmentation. Try `--epochs 10` and compare the scores.

Boxes and masks are put in a new random order each time they are trained on, as
in Google's detection recipe. `--keep-box-order` keeps them from top to bottom.

The easiest way is *AI > Train a Vision-Language Model* in PicAnnotate, which runs this script and shows
how it goes. In a terminal, `--save-steps 200` keeps a checkpoint every 200 steps, a file
named `STOP` in the output folder ends the training after the step it is at, and
`--resume` goes on from the last checkpoint.

## Reading the scores

- **detect, read text, segment boxes:** a box counts when its label is right and
  it overlaps the labelled one by at least half. *Precision* is the share of the
  model's boxes that are right, *recall* the share of your boxes it found, *F1*
  both in one number.
- **segment masks:** the same, by the overlap of the masks. This needs
  PaliGemma's mask checkpoint beside the script: download
  <https://storage.googleapis.com/big_vision/paligemma/vae-oid.npz> (part of the
  PaliGemma release, under its terms). Your masks are compared after passing
  through the same 16 codes, so a perfect answer scores 1.
- **keypoints:** the share of points within a tenth of the object's longer side.
- **caption, question, ocr:** the share that matches your text exactly. That is
  strict for captions; read a few of the printed answers as well.
- **question_present, question_side_yes_no:** half right is no better than
  guessing. The line also says how often the model said yes: far more often than
  "right would be" means that it has learnt to say yes.

Start with the `pt` (pre-trained) checkpoints for fine-tuning. If you run out
of memory, lower `--batch` and raise `--grad-accum`, or add `--qlora`.

The script was run by PicAnnotate's authors on a miniature model without a GPU, to
see that every step works; not on the full sizes. Check the first log lines before a
long run, and try `--steps 20` first.

What the model said to each scored sample is in `answers_val.jsonl` in the output folder.
*AI > Compare a Trained Model* in PicAnnotate shows where that differs from your labels.
`--eval-split train --eval-samples 2000 --eval-only` does the same for the training
samples, which finds labels that are wrong or missing.
