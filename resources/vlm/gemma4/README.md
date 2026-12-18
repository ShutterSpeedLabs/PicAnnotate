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

- `train_gemma4.py`, `requirements.txt` — a starter LoRA training script that
  follows Google's "Vision fine-tuning with Gemma 4" guide.

## Answers

Boxes are `box_2d: [ymin, xmin, ymax, xmax]` on a 0–1000 grid, the format
Gemma 4 itself uses for detection. Answers made of objects are JSON in a
```` ```json ```` fence:

| task | prompt | answer objects |
|---|---|---|
| `detect_all`, `detect_class` | `Detect car, bus and person. Output only JSON.` | `box_2d`, `label` (`[]` if none) |
| `segment` | `Segment car. Output only JSON with box_2d, polygon and label.` | adds `polygon: [[y, x], ...]` |
| `keypoints` | `Find the keypoints of every person. Output only JSON.` | `points: [{"name", "point": [y, x], "occluded"}]` |
| `refer` | `Detect the red car on the left. Output only JSON.` | `box_2d`, `label` |
| `region_text` | `Find every piece of text in this image and read it. Output only JSON.` | `box_2d`, `text` |
| `caption` | `Describe this image in Hindi.` | the caption |
| `question` | the question | the answer |
| `ocr` | `Read all the text in this image.` | the text |

Polygons and keypoints are not formats Google documents for Gemma 4; the model
learns them from your data.

## Training on an RTX 5090 (32 GB)

1. Use Linux or WSL2 (Ubuntu) if you can; native Windows also works for bf16
   LoRA.
2. Install PyTorch for CUDA 12.8, then the rest:

   ```
   pip install torch torchvision --index-url https://download.pytorch.org/whl/cu128
   pip install -r requirements.txt
   ```

3. Accept the Gemma terms on the model's Hugging Face page, then
   `huggingface-cli login`.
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
to `gemma4-lora/`, then the validation split is scored (box precision/recall at
IoU 0.5, exact match for text). `--eval-only` scores a saved adapter again.

The script has not been run by PicAnnotate's authors on every model size;
check the first log lines before a long run.
