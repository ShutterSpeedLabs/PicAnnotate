#!/usr/bin/env python3
"""Fine-tune Florence-2 on a dataset exported by PicAnnotate.

Florence-2 is small (base 0.23 and large 0.77 billion parameters), so the whole model
is trained and no LoRA is needed. --freeze-vision leaves the image encoder as it is,
which is faster and safer with a few hundred images.

On a 32 GB GPU (RTX 5090) both sizes train comfortably; so they do with 12 GB and
smaller batches.

    python train_florence2.py                                # data beside this script
    python train_florence2.py --model florence-community/Florence-2-large --batch 4

Afterwards it scores the validation split, each task on its own.
"""
import argparse
import json
import os
import random
import re

import torch
from PIL import Image, ImageOps

import vlm_run
from vlm_scoring import Scores, polygon_mask


def parse_args():
    here = os.path.dirname(os.path.abspath(__file__))
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--data", default=here, help="folder with train.jsonl, val.jsonl and images/")
    p.add_argument("--model", default="florence-community/Florence-2-base")
    p.add_argument("--output", default=os.path.join(here, "florence2-tuned"))
    p.add_argument("--epochs", type=float, default=5)
    p.add_argument("--steps", type=int, default=-1, help="stop after this many steps: for a quick try")
    p.add_argument("--lr", type=float, default=1e-5)
    p.add_argument("--batch", type=int, default=8)
    p.add_argument("--grad-accum", type=int, default=1)
    p.add_argument("--freeze-vision", action="store_true", help="train only the language side")
    p.add_argument("--eval-only", action="store_true", help="skip training; evaluate --output")
    p.add_argument("--eval-samples", type=int, default=200)
    p.add_argument("--eval-split", choices=["val", "test", "train"], default="val",
                   help="train finds mistakes in the labels themselves")
    vlm_run.add_arguments(p)
    return p.parse_args()


def read_jsonl(path):
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8") as f:
        return [json.loads(line) for line in f if line.strip()]


def load_image(data_dir, ref):
    path = ref if os.path.isabs(ref) else os.path.join(data_dir, ref)
    # Phones store photos lying on their side, with a mark to turn them. The labels are for the upright photo.
    return ImageOps.exif_transpose(Image.open(path)).convert("RGB")


# ---- reading answers -------------------------------------------------------------

def places(text):
    """The <loc_...> tokens in a text as numbers from 0 to 1: the middle of their bin."""
    return [(int(v) + 0.5) / 1000.0 for v in re.findall(r"<loc_(\d+)>", text)]


def boxes_of(text, corners=2):
    """[(label, (ymin, xmin, ymax, xmax))]: a name, then all of its boxes."""
    found = []
    for label, run in re.findall(r"([^<]+)((?:<loc_\d+>)+)", text):
        values, size = places(run), 2 * corners
        for i in range(0, len(values) - size + 1, size):
            xs, ys = values[i:i + size:2], values[i + 1:i + size:2]
            found.append((label.strip(), (min(ys), min(xs), max(ys), max(xs))))
    return found


def masks_of(text):
    """One mask per object; the parts of an object are apart by <sep>."""
    objects = re.findall(r"<poly>(.*?)</poly>", text, re.S) or ([text] if "<loc_" in text else [])
    masks = []
    for written in objects:
        outlines = []
        for part in written.split("<sep>"):
            values = places(part)
            outlines.append([(values[i + 1], values[i]) for i in range(0, len(values) - 1, 2)])
        masks.append(("", polygon_mask(outlines)))
    return masks


# ---- evaluation -----------------------------------------------------------------

def evaluate(model, processor, data_dir, samples, device, answers):
    model.eval()
    scores = Scores()
    shown = {}
    for s in samples:
        inputs = processor(text=s["prefix"], images=load_image(data_dir, s["image"]), return_tensors="pt").to(device)
        inputs["pixel_values"] = inputs["pixel_values"].to(model.dtype)
        want, task = s["suffix"], s.get("task", "")
        # Room for the whole expected answer and half as much again.
        expected = len(processor.tokenizer(want)["input_ids"])
        with torch.inference_mode():
            out = model.generate(**inputs, max_new_tokens=min(1000, int(1.5 * expected) + 32), do_sample=False,
                                 num_beams=1)
        text = processor.tokenizer.decode(out[0], skip_special_tokens=False)
        text = re.sub(r"</?s>|<pad>", "", text).strip()

        found = None
        if task in ("segment", "refer_segment"):
            right = scores.add_masks(task, masks_of(text), masks_of(want), bool(places(text)) or not text)
        elif task.startswith(("detect", "refer", "region_text")):
            corners = 4 if task == "region_text" else 2
            found = boxes_of(text, corners)
            right = scores.add_boxes(task, found, boxes_of(want, corners), bool(places(text)) or not text)
        else:   # a described region is written again after its description
            plain = lambda t: re.sub(r"(<loc_\d+>)+$", "", t)
            right = scores.add_text(task, plain(text), plain(want))
        answers.add(s, s["prefix"], want, text, right, found, len(samples))
        shown[task] = shown.get(task, 0) + 1
        if shown[task] <= 2:
            print(f"  [{s['prefix'][:80]}]\n    want: {want[:120]}\n    got:  {text[:120]}")
    print(scores.report())
    return scores


# ---- training -------------------------------------------------------------------

def main():
    args = parse_args()
    from transformers import AutoProcessor, Florence2ForConditionalGeneration, Trainer, TrainingArguments

    card = vlm_run.Card()
    source = args.output if args.eval_only else args.model
    processor = AutoProcessor.from_pretrained(source)
    # The weights are trained themselves, so they stay in full precision; only the
    # arithmetic is done in half precision.
    model = Florence2ForConditionalGeneration.from_pretrained(source, dtype=torch.float32).to(card.device)

    train = read_jsonl(os.path.join(args.data, "train.jsonl"))
    held_out = read_jsonl(os.path.join(args.data, args.eval_split + ".jsonl"))
    # Florence-2 has no positions beyond this. Cutting an answer off would teach it to
    # stop in the middle, so longer ones are left out.
    longest = processor.tokenizer.model_max_length
    fits = lambda s: len(processor.tokenizer(s["suffix"], truncation=False, verbose=False)["input_ids"]) <= longest
    kept = [s for s in train if fits(s)]
    if len(kept) < len(train):
        print(f"{len(train) - len(kept)} samples left out: their answers are longer than {longest} tokens")
    train, held_out = kept, [s for s in held_out if fits(s)]
    print(f"{len(train)} training and {len(held_out)} {args.eval_split} samples")
    run = vlm_run.Run(args, card)
    run.begin(args.model, len(train), len(held_out))

    if not args.eval_only:
        if args.freeze_vision:
            model.model.vision_tower.requires_grad_(False)

        def collate(batch):
            enc = processor(text=[s["prefix"] for s in batch],
                            images=[load_image(args.data, s["image"]) for s in batch],
                            return_tensors="pt", padding=True)
            labels = processor.tokenizer([s["suffix"] for s in batch], return_tensors="pt", padding=True)
            enc["labels"] = labels["input_ids"].masked_fill(labels["attention_mask"] == 0, -100)
            return enc

        saving, looked_at = run.watching(held_out)
        trainer = Trainer(
            model=model, train_dataset=train, eval_dataset=looked_at, data_collator=collate,
            args=TrainingArguments(
                output_dir=args.output, num_train_epochs=args.epochs, max_steps=args.steps,
                per_device_train_batch_size=args.batch, gradient_accumulation_steps=args.grad_accum,
                learning_rate=args.lr, warmup_steps=0.03, lr_scheduler_type="cosine", weight_decay=0.0,
                **card.precision(), logging_steps=min(10, max(1, args.steps // 5)) if args.steps > 0 else 10, **saving,
                remove_unused_columns=False, dataloader_pin_memory=False, report_to="none"),
            callbacks=[run.callback()])
        trainer.train(resume_from_checkpoint=run.checkpoint())
        model.save_pretrained(args.output)
        processor.save_pretrained(args.output)
        print(f"Model saved to {args.output}")
        if not run.after_training():
            return

    if held_out:
        # A fixed random choice: the file is in image order, so its first
        # samples would all come from a few images.
        random.Random(0).shuffle(held_out)
        held_out = held_out[:args.eval_samples]
        print(f"Scoring {len(held_out)} {args.eval_split} samples ...")
        with run.answers(args.eval_split) as answers:
            scores = evaluate(model, processor, args.data, held_out, card.device, answers)
        run.end(scores)
    else:
        print(f"Nothing to score: the export has no {args.eval_split}.jsonl.")
        run.end()


if __name__ == "__main__":
    main()
