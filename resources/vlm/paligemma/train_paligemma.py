#!/usr/bin/env python3
"""Fine-tune PaliGemma / PaliGemma 2 on a dataset exported by PicAnnotate.

LoRA on the language model in bf16 (4-bit QLoRA with --qlora), with Hugging Face
Transformers + PEFT. Fits PaliGemma 2 3B/10B at 448 px on a 32 GB GPU such as an
RTX 5090. Afterwards it scores the validation split: box precision/recall at
IoU 0.5 for "detect" samples, exact match for the rest.

    python train_paligemma.py                          # data beside this script
    python train_paligemma.py --model google/paligemma2-10b-pt-448 --epochs 5

See README.md for setup. You must accept the PaliGemma licence on Hugging Face
and log in (huggingface-cli login) before the model can download.
"""
import argparse
import json
import os
import re

import torch
from PIL import Image


def parse_args():
    here = os.path.dirname(os.path.abspath(__file__))
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--data", default=here, help="folder with train.jsonl, val.jsonl and images/")
    p.add_argument("--model", default="google/paligemma2-3b-pt-448")
    p.add_argument("--output", default=os.path.join(here, "paligemma-lora"))
    p.add_argument("--epochs", type=float, default=3)
    p.add_argument("--lr", type=float, default=1e-4)
    p.add_argument("--batch", type=int, default=4)
    p.add_argument("--grad-accum", type=int, default=4)
    p.add_argument("--lora-r", type=int, default=16)
    p.add_argument("--qlora", action="store_true", help="load the base model in 4-bit (bitsandbytes)")
    p.add_argument("--eval-only", action="store_true", help="skip training; evaluate --output")
    p.add_argument("--eval-samples", type=int, default=200)
    return p.parse_args()


def read_jsonl(path):
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8") as f:
        return [json.loads(line) for line in f if line.strip()]


def load_image(data_dir, ref):
    path = ref if os.path.isabs(ref) else os.path.join(data_dir, ref)
    return Image.open(path).convert("RGB")


# ---- evaluation -----------------------------------------------------------------

LOC_RE = re.compile(r"<loc(\d{4})><loc(\d{4})><loc(\d{4})><loc(\d{4})>(?:<seg\d{3}>)*\s*([^;<]*)")


def parse_boxes(text):
    """[(label, (ymin, xmin, ymax, xmax))] from PaliGemma output, normalised."""
    boxes = []
    for m in LOC_RE.finditer(text):
        y0, x0, y1, x1 = (int(v) / 1023.0 for v in m.groups()[:4])
        boxes.append((m.group(5).strip(), (y0, x0, y1, x1)))
    return boxes


def iou(a, b):
    ih = max(0.0, min(a[2], b[2]) - max(a[0], b[0]))
    iw = max(0.0, min(a[3], b[3]) - max(a[1], b[1]))
    inter = ih * iw
    union = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter
    return inter / union if union > 0 else 0.0


def match(pred, truth, threshold=0.5):
    """True positives by greedy same-label IoU matching."""
    used = set()
    tp = 0
    for label, box in pred:
        best, best_j = 0.0, -1
        for j, (tlabel, tbox) in enumerate(truth):
            if j in used or tlabel != label:
                continue
            score = iou(box, tbox)
            if score > best:
                best, best_j = score, j
        if best >= threshold:
            used.add(best_j)
            tp += 1
    return tp


def evaluate(model, processor, data_dir, samples, device):
    model.eval()
    tp = n_pred = n_true = 0
    exact = n_text = 0
    for i, s in enumerate(samples):
        image = load_image(data_dir, s["image"])
        inputs = processor(text=s["prefix"], images=image, return_tensors="pt").to(device)
        inputs["pixel_values"] = inputs["pixel_values"].to(model.dtype)
        with torch.inference_mode():
            out = model.generate(**inputs, max_new_tokens=256, do_sample=False)
        text = processor.decode(out[0][inputs["input_ids"].shape[-1]:], skip_special_tokens=False)
        text = text.replace("<eos>", "").strip()
        if s["prefix"].startswith(("detect", "read text")):
            pred, truth = parse_boxes(text), parse_boxes(s["suffix"])
            tp += match(pred, truth)
            n_pred += len(pred)
            n_true += len(truth)
        else:
            n_text += 1
            exact += int(text.strip() == s["suffix"].strip())
        if i < 5:
            print(f"  [{s['prefix']}]\n    want: {s['suffix'][:120]}\n    got:  {text[:120]}")
    if n_true or n_pred:
        precision = tp / n_pred if n_pred else 0.0
        recall = tp / n_true if n_true else 0.0
        print(f"Boxes @IoU0.5: precision {precision:.3f}, recall {recall:.3f} ({tp} matched)")
    if n_text:
        print(f"Text answers: {exact}/{n_text} exact matches")


# ---- training -------------------------------------------------------------------

def main():
    args = parse_args()
    from peft import LoraConfig, PeftModel, get_peft_model
    from transformers import (PaliGemmaForConditionalGeneration, PaliGemmaProcessor, Trainer,
                              TrainingArguments)

    device = "cuda" if torch.cuda.is_available() else "cpu"
    if device == "cpu":
        print("Warning: no CUDA GPU found; this will be very slow.")
    processor = PaliGemmaProcessor.from_pretrained(args.model)

    quant = None
    if args.qlora:
        from transformers import BitsAndBytesConfig
        quant = BitsAndBytesConfig(load_in_4bit=True, bnb_4bit_quant_type="nf4",
                                   bnb_4bit_compute_dtype=torch.bfloat16)
    model = PaliGemmaForConditionalGeneration.from_pretrained(
        args.model, torch_dtype=torch.bfloat16, quantization_config=quant,
        device_map={"": 0} if device == "cuda" else None)

    train = read_jsonl(os.path.join(args.data, "train.jsonl"))
    val = read_jsonl(os.path.join(args.data, "val.jsonl"))
    print(f"{len(train)} training and {len(val)} validation samples")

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
            enc = processor(text=[s["prefix"] for s in batch], images=images,
                            suffix=[s["suffix"] for s in batch], return_tensors="pt",
                            padding="longest")
            enc["pixel_values"] = enc["pixel_values"].to(torch.bfloat16)
            return enc

        training_args = TrainingArguments(
            output_dir=args.output, num_train_epochs=args.epochs,
            per_device_train_batch_size=args.batch, gradient_accumulation_steps=args.grad_accum,
            learning_rate=args.lr, warmup_ratio=0.03, lr_scheduler_type="cosine",
            weight_decay=0.0, bf16=True, logging_steps=10, save_strategy="epoch",
            save_total_limit=2, gradient_checkpointing=True,
            gradient_checkpointing_kwargs={"use_reentrant": False},
            remove_unused_columns=False, dataloader_pin_memory=False, report_to="none")
        trainer = Trainer(model=model, args=training_args, train_dataset=train,
                          data_collator=collate)
        trainer.train()
        model.save_pretrained(args.output)
        processor.save_pretrained(args.output)
        print(f"LoRA adapter saved to {args.output}")
    else:
        model = PeftModel.from_pretrained(model, args.output)

    if val:
        print("Evaluating on the validation split ...")
        evaluate(model, processor, args.data, val[:args.eval_samples], device)


if __name__ == "__main__":
    main()
