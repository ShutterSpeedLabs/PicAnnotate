# PaliGemma fine-tuning data (exported by PicAnnotate)

## What is here

- `images/` — every exported frame.
- `train.jsonl`, `val.jsonl`, `test.jsonl` — one training sample per line:
  `{"image": "images/x.jpg", "prefix": "...", "suffix": "..."}`.
- `train_paligemma.py`, `requirements.txt` — a starter LoRA training script.

The validation and test splits are only written when you asked for them in the
export dialog.

## Sample types

| Prefix | Suffix | From |
|---|---|---|
| `detect car ; bus ; person` | `<loc×4> car ; <loc×4> bus` (empty if none) | boxes, all classes at once |
| `detect car` | the cars only | boxes, one class at a time |
| `segment car` | `<loc×4><seg×16> car ; ...` | polygons |
| `keypoints person` | `<loc×4> person <locY><locX> nose <locY><locX> left_eye occluded ...` | skeletons and points |
| `caption hi` | the caption | Text panel |
| `answer en <question>` | the answer | Text panel |
| `ocr` | the text in the image | Text panel |
| `detect the red car on the left` | `<loc×4> the red car on the left` | text on a shape ("describes it") |
| `read text` | `<loc×4> STOP ; <loc×4> NO ENTRY` | text on shapes ("words in it") |

The box tokens are `ymin xmin ymax xmax`, each `round(v × 1023)` of the
normalised coordinate, as in PaliGemma's own training data. `keypoints` and
`read text` are not tasks PaliGemma was pre-trained on; it learns them from
your data.

Segmentation codes come from PaliGemma's mask encoder, which PicAnnotate runs
itself (AI › Model Manager › "PaliGemma mask encoder"). Without it,
segmentation samples are left out of the export.

## Training on an RTX 5090 (32 GB)

1. Use Linux or WSL2 (Ubuntu) if you can; it is the smoothest path for CUDA,
   bitsandbytes and flash attention. Native Windows also works for bf16 LoRA.
2. Create an environment and install PyTorch for CUDA 12.8, then the rest:

   ```
   pip install torch torchvision --index-url https://download.pytorch.org/whl/cu128
   pip install -r requirements.txt
   ```

3. Accept the PaliGemma licence on the model's Hugging Face page, then
   `huggingface-cli login`.
4. Train:

   ```
   python train_paligemma.py                                   # PaliGemma 2 3B, 448 px
   python train_paligemma.py --model google/paligemma2-10b-pt-448
   python train_paligemma.py --model google/paligemma2-3b-pt-896  # small objects, fine text
   ```

   The LoRA adapter is saved to `paligemma-lora/`, then the validation split is
   scored (box precision/recall at IoU 0.5, exact match for text).
   `--eval-only` scores a saved adapter again.

Start with the `pt` (pre-trained) checkpoints for fine-tuning. If you run out
of memory, lower `--batch` and raise `--grad-accum`, or add `--qlora`.

The script has not been run by PicAnnotate's authors on every model size;
check the first log lines (sample counts, trainable parameters) before a long
run.
