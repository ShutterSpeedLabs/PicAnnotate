# Qwen fine-tuning data (exported by PicAnnotate)

For Qwen3-VL and the later Qwen models that see images (Qwen3.5, 3.6 and 3.8). **Not
for Qwen2.5-VL:** it counts boxes in pixels of the resized image, so these numbers
would be wrong for it.

## What is here

- `images/` — every exported frame.
- `train.jsonl`, `val.jsonl`, `test.jsonl` — one chat sample per line:

  ```json
  {"messages": [
     {"role": "user", "content": [{"type": "image", "image": "images/x.jpg"},
                                  {"type": "text", "text": "Locate every instance that belongs to the following categories: \"car\". Report bbox coordinates in JSON format."}]},
     {"role": "assistant", "content": [{"type": "text", "text": "```json\n[\n\t{\"bbox_2d\": [120, 40, 410, 300], \"label\": \"car\"}\n]\n```"}]}],
   "task": "detect_class"}
  ```

- `train_qwen.py`, `vlm_chat_training.py`, `vlm_run.py`, `vlm_scoring.py`, `requirements.txt` — a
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

Boxes are `bbox_2d: [x1, y1, x2, y2]`, x first, from 0 to 999 of the image's width and
height. The prompts and the layout of the answers are those of Qwen's own notebooks,
so the model starts from what it knows.

| task | prompt | answer |
|---|---|---|
| `detect_all`, `detect_class` | `Locate every instance that belongs to the following categories: "car, bus". Report bbox coordinates in JSON format.` | a list of `bbox_2d`, `label` (`[]` if none) |
| `refer` | `Locate the red car on the left, output its bbox coordinates using JSON format.` | the same, with the phrase as label |
| `region_text` | `Spotting all the text in the image with line-level, and output in JSON format as [...]` | `bbox_2d`, `text_content` |
| `region_caption` | `What is in this region of the image: {"bbox_2d": [120, 40, 410, 300]}?` | the phrase |
| `keypoints` | `Locate every instance ... report bbox coordinates and keypoints in JSON format like this: ...` | `bbox_2d`, `label`, `keypoints: [{"point_2d": [x, y], "label"}]` |
| `caption` | `Describe this image.` or `Describe this image in Hindi.` | the caption |
| `question`, `question_count`, ... | the question | the answer |
| `ocr` | `Read all the text in the image.` | the text |

The points are Qwen's own format; several of them under one object, and the prompt for
a region, are learnt from your data. Qwen has no format for outlines, so polygons are
used as boxes. Use the same prompts when you ask the trained model.

Qwen's makers say that it may write without end when there are more than 40 to 50
objects of a kind on an image.

## Training on an RTX 5090 (32 GB)

```
python -m venv venv
venv\Scripts\activate
pip install torch torchvision --index-url https://download.pytorch.org/whl/cu132
pip install -r requirements.txt
python train_qwen.py --steps 20      # a quick try
python train_qwen.py
```

The default is Qwen3-VL-4B-Instruct; `--model Qwen/Qwen3-VL-8B-Instruct` fits too.

Qwen3.5 and later (`Qwen/Qwen3.5-4B`, `Qwen/Qwen3.5-9B`; `Qwen/Qwen3.8-27B` only with
`--qlora --batch 1`) use a kind of attention that is slow without the package
`flash-linear-attention`, which is made for NVIDIA cards on Linux or WSL2. Without it
training is right but much slower. The script trains them with thinking off, and asks
them that way afterwards; do the same when you use them (`enable_thinking=False`).

`--image-tokens` (1024) sets how large the model gets each image, one token for 32 x 32
pixels. Small images are enlarged to it. Small objects need more: *Check Dataset* in
PicAnnotate says how many of yours are too small at each size.

The LoRA adapter goes to `qwen-lora/`, then the validation split is scored, one line
per task. `--eval-only` scores a saved adapter again, and `--eval-split test` uses the
test split. If you run out of memory, lower `--batch` and raise `--grad-accum`, use
fewer `--image-tokens`, or add `--qlora`.

## Training with LLaMA-Factory or ms-swift

`messages_train.jsonl` and `messages_val.jsonl` hold the same samples in the layout
these two programs read. The boxes are already in the numbers Qwen uses, so no
conversion must be switched on. Run both from this folder, as the image paths start
here.

- **LLaMA-Factory:** `dataset_info.json` lists the files as `picannotate_train` and
  `picannotate_val`. The template is `qwen3_vl_nothink` for Qwen3-VL-Instruct,
  `qwen3_5_nothink` for Qwen3.5 and `qwen3_8` for Qwen3.8.

  ```
  llamafactory-cli train --stage sft --do_train --finetuning_type lora ^
      --model_name_or_path Qwen/Qwen3-VL-8B-Instruct --template qwen3_vl_nothink ^
      --dataset_dir . --dataset picannotate_train --eval_dataset picannotate_val ^
      --output_dir out --bf16 true
  ```

- **ms-swift:** it trains a LoRA adapter unless told otherwise. `--use_hf true` fetches
  the model from Hugging Face and not from ModelScope.

  ```
  swift sft --model Qwen/Qwen3-VL-8B-Instruct --use_hf true ^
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
