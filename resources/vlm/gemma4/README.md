# Gemma 4 fine-tuning data (exported by PicAnnotate)

## What is here

- `images/` — every exported frame.
- `train.jsonl`, `val.jsonl`, `test.jsonl` — one chat sample per line:

  ```json
  {"messages": [
     {"role": "user", "content": [{"type": "image", "image": "images/x.jpg"},
                                  {"type": "text", "text": "Detect car and bus. Output only JSON."}]},
     {"role": "assistant", "content": [{"type": "text", "text": "```json\n[{\"box_2d\":[120,40,410,300],\"label\":\"car\"}]\n```"}]}],
   "task": "detect_all"}
  ```

- `train_gemma4.py`, `vlm_chat_training.py`, `vlm_run.py`, `vlm_scoring.py`, `requirements.txt` — a
  starter LoRA training script that follows Google's "Vision fine-tuning with Gemma 4" guide,
  and its scoring.

An image keeps its split in later exports of the same project, so scores stay
comparable.

## What the samples claim

Samples that list everything of a kind (`detect_all`, `detect_class`, `segment`,
`keypoints`, `region_text`), or that answer with nothing, come only from images
marked *Boxes Complete* in PicAnnotate. Other images give their captions,
questions, image text and phrases only. `segment` is left out for an image where
one object of the class has an outline and another only a box, and likewise for
keypoints. Text a model wrote is left out until you accept it in the Text panel,
unless you chose to include it.

## Answers

Boxes are `box_2d: [ymin, xmin, ymax, xmax]` on a 0–1000 grid, the format
Gemma 4 itself uses for detection. Answers made of objects are JSON in a
```` ```json ```` fence:

| task | prompt | answer objects |
|---|---|---|
| `detect_all`, `detect_class` | `Detect car, bus and person. Output only JSON.` | `box_2d`, `label` (`[]` if none) |
| `segment` | `segment car`, after a system message that describes the format | `label`, `outline: [[y, x], ...]` |
| `keypoints` | `Find the keypoints of every person. Output only JSON.` | `points: [{"name", "point": [y, x], "occluded"}]` |
| `refer` | `Detect the red car on the left. Output only JSON.` | `box_2d`, `label` |
| `region_text` | `Find every piece of text in this image and read it. Output only JSON.` | `box_2d`, `text` |
| `caption` | `Describe this image in Hindi.` | the caption |
| `question` | the question | the answer |
| `question_count`, `question_present`, ... | `How many cars?`, `Is there a car in this image?` | `3`, `yes` |
| `refer_segment` | `segment the red car on the left`, after the same system message | as `segment` |
| `region_caption` | `What is in the box [120,40,410,300]? Its numbers are [ymin, xmin, ymax, xmax] from 0 to 1000.` | the phrase |
| `ocr` | `Read all the text in this image.` | the text |

The `question_...` samples are worked out from the boxes, with balanced answers:
as many "no" as "yes" for every class, and the numbers, places and sides as evenly
as the images allow. Keep it so if you filter the samples.

The outline format and its system message are the ones in Google's segmentation
notebook, which shows them for the 12B and larger models. Use the same system
message when you ask the trained model:

```
when asked to segment objects in an image, return a JSON with the following format: [{"label": "...", "outline": [[y, x], ...]}]
```

An object that something in front splits into parts has one entry per part.
Keypoints are not a format Google documents for Gemma 4; the model learns it from
your data.

## Training on an RTX 5090 (32 GB)

1. Use Linux or WSL2 (Ubuntu) if you can; native Windows also works for bf16
   LoRA.
2. Install PyTorch for CUDA 13 (driver 580 or later), then the rest:

   ```
   pip install torch torchvision --index-url https://download.pytorch.org/whl/cu132
   pip install -r requirements.txt
   ```

3. Accept the Gemma terms on the model's Hugging Face page, then
   `hf auth login`.
4. Train:

   ```
   python train_gemma4.py                                   # E4B, bf16 LoRA
   python train_gemma4.py --model google/gemma-4-12B-it     # needs ~24 GB
   python train_gemma4.py --model google/gemma-4-31B-it --qlora --batch 1 --grad-accum 8
   ```

   Check the exact model names on Hugging Face. Google's guide puts E2B/E4B at
   about 16 GB, 12B at 24 GB, and 26B A4B / 31B at 48–80 GB in its setup, so the
   largest two only fit a 32 GB card with `--qlora`, if at all.

`--image-tokens` sets Gemma 4's visual token budget (70–1120). Detection and
small text need 560 or more; captions are fine with 280. The adapter is saved
to `gemma4-lora/`, then the validation split is scored, one line per task.
`--eval-only` scores a saved adapter again, and `--eval-split test` uses the test
split. The default of 3 epochs suits captions and questions; boxes and outlines
usually need more, so try `--epochs 10` and compare.

The easiest way is *AI > Train a Vision-Language Model* in PicAnnotate, which runs this script and shows
how it goes. In a terminal, `--save-steps 200` keeps a checkpoint every 200 steps, a file
named `STOP` in the output folder ends the training after the step it is at, and
`--resume` goes on from the last checkpoint.

## Reading the scores

- **detect, refer, region_text, segment:** an answer counts when its label is
  right and it overlaps the labelled box or outline by at least half.
  *Precision* is the share of the model's objects that are right, *recall* the
  share of yours it found, *F1* both in one number.
- **keypoints:** the share of points within a tenth of the object's longer side.
- **caption, question, ocr:** the share that matches your text exactly. That is
  strict for captions; read a few of the printed answers as well.
- **question_present, question_side_yes_no:** half right is no better than
  guessing. The line also says how often the model said yes: far more often than
  "right would be" means that it has learnt to say yes.

The script was run by PicAnnotate's authors on a miniature model without a GPU, to
see that every step works; not on the full sizes. Check the first log lines before a
long run, and try `--steps 20` first.

What the model said to each scored sample is in `answers_val.jsonl` in the output folder.
*AI > Compare a Trained Model* in PicAnnotate shows where that differs from your labels.
`--eval-split train --eval-samples 2000 --eval-only` does the same for the training
samples, which finds labels that are wrong or missing.

## Clips and chats

Samples about a clip have its frames in the first message:
`{"type": "video", "frames": ["images/a.jpg", ...], "rate": 2.0}`, with `rate` in frames a
second. `--clip-side` (448) is the largest side of a frame. A chat with several answers is
trained on once for each answer, with what was said before. Times in answers count from
the start of the clip.
