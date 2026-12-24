# InternVL fine-tuning data (exported by PicAnnotate)

For InternVL 3 and 3.5.

## What is here

- `images/` — every exported frame.
- `train.jsonl`, `val.jsonl`, `test.jsonl` — one chat sample per line:

  ```json
  {"messages": [
     {"role": "user", "content": [{"type": "image", "image": "images/x.jpg"},
                                  {"type": "text", "text": "Please detect and label all objects in the following image and mark their positions. Categories: car."}]},
     {"role": "assistant", "content": [{"type": "text", "text": "<ref>car</ref><box>[[120, 40, 410, 300], [500, 52, 610, 210]]</box>"}]}],
   "task": "detect_class"}
  ```

- `train_internvl.py`, `vlm_chat_training.py`, `vlm_run.py`, `vlm_scoring.py`, `requirements.txt` — a
  starter LoRA training script and its scoring.

An image keeps its split in later exports of the same project, so scores stay
comparable.

## What the samples claim

Samples that list everything of a kind (finding every object of a class, reading
and locating all the text), or that answer with nothing, come only from images
marked *Boxes Complete* in PicAnnotate. Other images give their captions,
questions, image text and phrases only. Text a model wrote is left out until you
accept it in the Text panel, unless you chose to include it.

## Answers

Boxes are `<ref>name</ref><box>[[x1, y1, x2, y2], ...]</box>`, x first, from 0 to 1000
of the image's width and height: one line per class with all of its boxes, as in
InternVL's documentation.

| task | prompt | answer |
|---|---|---|
| `detect_all`, `detect_class` | `Please detect and label all objects in the following image and mark their positions. Categories: car, bus.` | one line per class; `None` if there are none |
| `refer` | `Please provide the bounding box coordinate of the region this sentence describes: <ref>the red car on the left</ref>` | the phrase and its box |
| `region_text` | `Please read all the text in the image and mark its positions.` | one line per piece of text |
| `region_caption` | `Please provide a short description for this region: <box>[[120, 40, 410, 300]]</box>` | the phrase |
| `caption` | `Please describe the image.` or `Please describe the image in Hindi.` | the caption |
| `question`, `question_count`, ... | the question | the answer |
| `ocr` | `Please extract the text in the image.` | the text |

`Categories: ...` and the answer `None` are not InternVL's own and are learnt from your
data. It has no format for outlines or keypoints: polygons are used as boxes, and
keypoints are left out. Use the same prompts when you ask the trained model.

## Training on an RTX 5090 (32 GB)

```
python -m venv venv
venv\Scripts\activate
pip install torch torchvision --index-url https://download.pytorch.org/whl/cu132
pip install -r requirements.txt
python train_internvl.py --steps 20      # a quick try
python train_internvl.py
```

The default is InternVL3_5-4B-HF. `--model OpenGVLab/InternVL3_5-8B-HF` fits too. The
script needs the Hugging Face form of the model, whose name ends in `-HF`.

`--image-tiles` (12) sets into how many tiles of 448 x 448 pixels an image is cut at
most. Fewer need less memory and show small objects worse: *Check Dataset* in
PicAnnotate says how many of yours are too small at each setting.

The LoRA adapter goes to `internvl-lora/`, then the validation split is scored, one line
per task. `--eval-only` scores a saved adapter again, and `--eval-split test` uses the
test split. If you run out of memory, lower `--batch` and raise `--grad-accum`, use
fewer `--image-tiles`, or add `--qlora`.

## Training with LLaMA-Factory or ms-swift

`messages_train.jsonl` and `messages_val.jsonl` hold the same samples in the layout
these two programs read. The boxes are already in the numbers InternVL uses, so no
conversion must be switched on. Run both from this folder, as the image paths start
here.

- **LLaMA-Factory:** `dataset_info.json` lists the files as `picannotate_train` and
  `picannotate_val`. The template is `intern_vl` for InternVL 2.5 to 3.5.

  ```
  llamafactory-cli train --stage sft --do_train --finetuning_type lora ^
      --model_name_or_path OpenGVLab/InternVL3_5-8B-HF --template intern_vl ^
      --dataset_dir . --dataset picannotate_train --eval_dataset picannotate_val ^
      --output_dir out --bf16 true
  ```

- **ms-swift:** it trains a LoRA adapter unless told otherwise. `--use_hf true` fetches
  the model from Hugging Face and not from ModelScope.

  ```
  swift sft --model OpenGVLab/InternVL3_5-8B-HF --use_hf true ^
      --dataset messages_train.jsonl --val_dataset messages_val.jsonl ^
      --torch_dtype bfloat16 --output_dir out
  ```

These commands follow the two programs' documentation of December 2026 and have not been
run by PicAnnotate's authors. If ms-swift does not find the images, set the environment
variable `ROOT_IMAGE_DIR` to the full path of this folder.

The easiest way is *AI > Train a Vision-Language Model* in PicAnnotate, which runs this script and shows
how it goes. In a terminal, `--save-steps 200` keeps a checkpoint every 200 steps, a file
named `STOP` in the output folder ends the training after the step it is at, and
`--resume` goes on from the last checkpoint.

## Reading the scores

- **detect, refer, region_text:** a box counts when its label is right and it
  overlaps the labelled one by at least half. *Precision* is the share of the
  model's boxes that are right, *recall* the share of yours it found, *F1* both in
  one number.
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
