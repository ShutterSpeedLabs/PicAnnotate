#!/usr/bin/env python3
"""Fine-tune PaliGemma / PaliGemma 2 on a dataset exported by PicAnnotate.

LoRA on the language model in bf16 (4-bit QLoRA with --qlora), with Hugging Face
Transformers + PEFT. Fits PaliGemma 2 3B/10B at 448 px on a 32 GB GPU such as an
RTX 5090. Afterwards it scores the validation split, each task on its own: boxes
and masks by overlap, keypoints by distance, text by exact match.

    python train_paligemma.py                          # data beside this script
    python train_paligemma.py --model google/paligemma2-10b-pt-448 --epochs 5

See README.md for setup. You must accept the PaliGemma licence on Hugging Face
and log in (huggingface-cli login) before the model can download.
"""
import argparse
import json
import os
import random
import re

import torch
import torch.nn.functional as F
from PIL import Image, ImageOps

import vlm_run
from vlm_scoring import Scores, patch_mask


def parse_args():
    here = os.path.dirname(os.path.abspath(__file__))
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--data", default=here, help="folder with train.jsonl, val.jsonl and images/")
    p.add_argument("--model", default="google/paligemma2-3b-pt-448")
    p.add_argument("--output", default=os.path.join(here, "paligemma-lora"))
    p.add_argument("--epochs", type=float, default=3)
    p.add_argument("--steps", type=int, default=-1, help="stop after this many steps: for a quick try")
    p.add_argument("--lr", type=float, default=1e-4)
    p.add_argument("--batch", type=int, default=4)
    p.add_argument("--grad-accum", type=int, default=4)
    p.add_argument("--lora-r", type=int, default=16)
    p.add_argument("--qlora", action="store_true", help="load the base model in 4-bit (bitsandbytes)")
    p.add_argument("--eval-only", action="store_true", help="skip training; evaluate --output")
    p.add_argument("--eval-samples", type=int, default=200)
    p.add_argument("--eval-split", choices=["val", "test", "train"], default="val",
                   help="train finds mistakes in the labels themselves")
    p.add_argument("--keep-box-order", action="store_true",
                   help="train on boxes from top to bottom instead of in a new order each time")
    p.add_argument("--mask-decoder", default=os.path.join(here, "vae-oid.npz"),
                   help="PaliGemma's mask checkpoint, to score segmentation masks as well as "
                        "their boxes (see README.md)")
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


# ---- PaliGemma's answers ---------------------------------------------------------

BOX = r"<loc(\d{4})><loc(\d{4})><loc(\d{4})><loc(\d{4})>"
OBJECT_RE = re.compile(BOX + r"((?:<seg\d{3}>)*)\s*([^;<]*)")
POINT_RE = re.compile(r"<loc(\d{4})><loc(\d{4})>\s*([^;<]*)")


def parse_objects(text):
    """[(label, (ymin, xmin, ymax, xmax), [16 mask codes or none])]"""
    objects = []
    for m in OBJECT_RE.finditer(text):
        box = tuple(int(v) / 1023.0 for v in m.groups()[:4])
        codes = [int(v) for v in re.findall(r"<seg(\d{3})>", m.group(5))]
        objects.append((m.group(6).strip(), box, codes))
    return objects


def parse_points(text):
    """[(label, box or None, {point name: (y, x)})] from "keypoints" answers."""
    objects = []
    for part in text.split(" ; "):
        m = re.match(BOX + r"\s*([^<]*)", part.strip())
        box = tuple(int(v) / 1023.0 for v in m.groups()[:4]) if m else None
        rest = part.strip()[m.end():] if m else part.strip()
        label = m.group(5).strip() if m else rest.split("<", 1)[0].strip()
        points = {}
        for y, x, name in POINT_RE.findall(rest):
            points[re.sub(r" occluded$", "", name.strip())] = (int(y) / 1023.0, int(x) / 1023.0)
        if points:
            objects.append((label, box, points))
    return objects


class MaskDecoder:
    """Turns PaliGemma's 16 <seg> codes back into a 64x64 mask.

    The decoder half of the small VQ-VAE that PaliGemma's masks are written
    with (big_vision, pp/proj/paligemma/segmentation.py), from its checkpoint
    vae-oid.npz.
    """

    def __init__(self, npz_path):
        import numpy as np
        with np.load(npz_path) as z:
            self.w = {k: torch.from_numpy(z[k]).float() for k in z.files
                      if k.startswith("decoder.") or k == "_vq_vae._embedding"}

    def conv(self, x, name, padding=0):
        return F.conv2d(x, self.w[name + ".weight"], self.w[name + ".bias"], padding=padding)

    @torch.inference_mode()
    def __call__(self, codes):
        x = self.w["_vq_vae._embedding"][torch.tensor(codes)]
        x = x.reshape(1, 4, 4, -1).permute(0, 3, 1, 2)
        x = F.relu(self.conv(x, "decoder.0"))
        for block in ("decoder.2.net", "decoder.3.net"):
            y = F.relu(self.conv(x, block + ".0", padding=1))
            y = F.relu(self.conv(y, block + ".2", padding=1))
            x = x + self.conv(y, block + ".4")
        for name in ("decoder.4", "decoder.6", "decoder.8", "decoder.10"):
            x = F.relu(F.conv_transpose2d(x, self.w[name + ".weight"], self.w[name + ".bias"],
                                          stride=2, padding=1))
        return (self.conv(x, "decoder.12")[0, 0] * 0.5 + 0.5).clamp(0, 1).numpy()


def shuffled(suffix):
    """The same objects in another order.

    An image has no first object, so a fixed order would be one more thing to
    learn, and once the model leaves one out it could not come back to it.
    Google's PaliGemma detection recipe shuffles too.
    """
    parts = suffix.split(" ; ")
    random.shuffle(parts)
    return " ; ".join(parts)


# ---- evaluation -----------------------------------------------------------------

def task_of(prefix):
    for name in ("read text", "detect", "segment", "keypoints", "caption", "answer", "ocr"):
        if prefix == name or prefix.startswith(name + " "):
            return name
    return "other"


def evaluate(model, processor, data_dir, samples, device, mask_decoder, answers):
    model.eval()
    scores = Scores()
    shown = {}
    for s in samples:
        image = load_image(data_dir, s["image"])
        inputs = processor(text="<image>" + s["prefix"], images=image, return_tensors="pt").to(device)
        inputs["pixel_values"] = inputs["pixel_values"].to(model.dtype)
        # Room for the whole expected answer and half as much again: a fixed
        # limit would cut the lists of crowded images short.
        expected = len(processor.tokenizer(s["suffix"])["input_ids"])
        with torch.inference_mode():
            out = model.generate(**inputs, max_new_tokens=int(1.5 * expected) + 32, do_sample=False)
        text = processor.decode(out[0][inputs["input_ids"].shape[-1]:], skip_special_tokens=False)
        text = text.split("<eos>")[0].strip()

        want, task = s["suffix"], task_of(s["prefix"])
        name = s.get("task", task)   # finer: which kind of question, for instance
        found = None
        if task in ("detect", "read text", "segment"):
            pred, truth = parse_objects(text), parse_objects(want)
            readable = bool(pred) or not text
            boxes = lambda objects: [(label, box) for label, box, _ in objects]
            found = boxes(pred)
            right = scores.add_boxes(name + " boxes" if task == "segment" else name, boxes(pred),
                             boxes(truth), readable)
            if task == "segment" and mask_decoder:
                masks = lambda objects: [(label, patch_mask(mask_decoder(codes), box))
                                         for label, box, codes in objects if len(codes) == 16]
                scores.add_masks(name + " masks", masks(pred), masks(truth), readable)
        elif task == "keypoints":
            pred = parse_points(text)
            right = scores.add_points(name, pred, parse_points(want), image.size, bool(pred) or not text)
        else:
            right = scores.add_text(name, text, want)
        answers.add(s, s["prefix"], want, text, right, found, len(samples))
        shown[name] = shown.get(name, 0) + 1
        if shown[name] <= 2:
            print(f"  [{s['prefix'][:80]}]\n    want: {want[:120]}\n    got:  {text[:120]}")
    print(scores.report())
    return scores


# ---- training -------------------------------------------------------------------

def main():
    args = parse_args()
    from peft import LoraConfig, PeftModel, get_peft_model
    from transformers import (PaliGemmaForConditionalGeneration, PaliGemmaProcessor, Trainer,
                              TrainingArguments)

    card = vlm_run.Card(four_bit=args.qlora)
    processor = PaliGemmaProcessor.from_pretrained(args.model)

    quant = None
    if args.qlora:
        from transformers import BitsAndBytesConfig
        quant = BitsAndBytesConfig(load_in_4bit=True, bnb_4bit_quant_type="nf4",
                                   bnb_4bit_compute_dtype=card.dtype)
    model = PaliGemmaForConditionalGeneration.from_pretrained(
        args.model, dtype=card.dtype, quantization_config=quant, device_map=card.device_map)

    train = read_jsonl(os.path.join(args.data, "train.jsonl"))
    held_out = read_jsonl(os.path.join(args.data, args.eval_split + ".jsonl"))
    print(f"{len(train)} training and {len(held_out)} {args.eval_split} samples")
    run = vlm_run.Run(args, card)
    run.begin(args.model, len(train), len(held_out))

    if not args.eval_only:
        # The image encoder and projector stay frozen; LoRA adapts the decoder.
        lora = LoraConfig(r=args.lora_r, lora_alpha=2 * args.lora_r, lora_dropout=0.05,
                          target_modules=["q_proj", "k_proj", "v_proj", "o_proj",
                                          "gate_proj", "up_proj", "down_proj"],
                          exclude_modules=r".*vision_tower.*|.*multi_modal_projector.*",
                          task_type="CAUSAL_LM")
        model = get_peft_model(model, lora)
        model.print_trainable_parameters()

        def collate(batch):
            images = [load_image(args.data, s["image"]) for s in batch]
            # The processor appends the "\n" PaliGemma expects after the prefix
            # and builds labels that cover only the suffix.
            # Words ("read text") keep their order, which is the reading order.
            suffixes = [shuffled(s["suffix"])
                        if task_of(s["prefix"]) in ("detect", "segment") and not args.keep_box_order
                        else s["suffix"] for s in batch]
            enc = processor(text=["<image>" + s["prefix"] for s in batch], images=images,
                            suffix=suffixes, return_tensors="pt", padding="longest")
            enc["pixel_values"] = enc["pixel_values"].to(card.dtype)
            return enc

        saving, looked_at = run.watching(held_out)
        training_args = TrainingArguments(
            output_dir=args.output, num_train_epochs=args.epochs, max_steps=args.steps,
            per_device_train_batch_size=args.batch, gradient_accumulation_steps=args.grad_accum,
            learning_rate=args.lr, warmup_steps=0.03, lr_scheduler_type="cosine",
            weight_decay=0.0, **card.precision(),
            logging_steps=min(10, max(1, args.steps // 5)) if args.steps > 0 else 10,
            **saving, gradient_checkpointing=True,
            gradient_checkpointing_kwargs={"use_reentrant": False},
            remove_unused_columns=False, dataloader_pin_memory=False, report_to="none")
        trainer = Trainer(model=model, args=training_args, train_dataset=train, eval_dataset=looked_at,
                          data_collator=collate, callbacks=[run.callback()])
        trainer.train(resume_from_checkpoint=run.checkpoint())
        model.save_pretrained(args.output)
        processor.save_pretrained(args.output)
        print(f"LoRA adapter saved to {args.output}")
        if not run.after_training():
            return
    else:
        model = PeftModel.from_pretrained(model, args.output)

    if held_out:
        # A fixed random choice: the file is in image order, so its first
        # samples would all come from a few images.
        random.Random(0).shuffle(held_out)
        held_out = held_out[:args.eval_samples]
        decoder = None
        if os.path.exists(args.mask_decoder):
            decoder = MaskDecoder(args.mask_decoder)
        elif any(task_of(s["prefix"]) == "segment" for s in held_out):
            print("Masks are not scored, only their boxes: vae-oid.npz is not here (see README.md).")
        print(f"Scoring {len(held_out)} {args.eval_split} samples ...")
        with run.answers(args.eval_split) as answers:
            scores = evaluate(model, processor, args.data, held_out, card.device, decoder, answers)
        run.end(scores)
    else:
        print(f"Nothing to score: the export has no {args.eval_split}.jsonl.")
        run.end()


if __name__ == "__main__":
    main()
