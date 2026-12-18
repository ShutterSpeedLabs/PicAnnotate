#!/usr/bin/env python3
"""Fine-tune Gemma 4 on a dataset exported by PicAnnotate.

Follows Google's "Vision fine-tuning with Gemma 4" guide: Transformers + PEFT +
TRL's SFTTrainer, LoRA (r 16, alpha 32) on the language model with the vision
and audio towers left frozen, loss on the assistant's answer only. bf16 by
default; --qlora loads the base model in 4-bit for the larger sizes.

On a 32 GB GPU (RTX 5090): E2B and E4B comfortably, 12B with LoRA, 26B A4B and
31B only with --qlora and small batches.

    python train_gemma4.py                                   # data beside this script
    python train_gemma4.py --model google/gemma-4-12B-it --image-tokens 560

Afterwards it scores the validation split: box precision/recall at IoU 0.5 for
detection samples (JSON box_2d on a 0-1000 grid), exact match for text answers.
You must accept the Gemma terms on Hugging Face and log in first.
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
    p.add_argument("--model", default="google/gemma-4-E4B-it")
    p.add_argument("--output", default=os.path.join(here, "gemma4-lora"))
    p.add_argument("--epochs", type=float, default=3)
    p.add_argument("--lr", type=float, default=2e-4)
    p.add_argument("--batch", type=int, default=2)
    p.add_argument("--grad-accum", type=int, default=4)
    p.add_argument("--lora-r", type=int, default=16)
    p.add_argument("--image-tokens", type=int, default=560, choices=[70, 140, 280, 560, 1120],
                   help="visual token budget per image; detection needs 560 or more")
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


def split_sample(data_dir, sample):
    """Chat messages with image placeholders, the images, and the answer text."""
    images = []
    messages = []
    for message in sample["messages"]:
        content = []
        for part in message["content"]:
            if part["type"] == "image":
                images.append(load_image(data_dir, part["image"]))
                content.append({"type": "image"})
            else:
                content.append(part)
        messages.append({"role": message["role"], "content": content})
    return messages, images


# ---- evaluation -----------------------------------------------------------------

def parse_json_boxes(text):
    m = re.search(r"```json\s*(.*?)```", text, re.S) or re.search(r"(\[.*\])", text, re.S)
    if not m:
        return []
    try:
        items = json.loads(m.group(1))
    except json.JSONDecodeError:
        return []
    boxes = []
    for item in items if isinstance(items, list) else []:
        box = item.get("box_2d") if isinstance(item, dict) else None
        if isinstance(box, list) and len(box) == 4:
            label = item.get("label", item.get("text", ""))
            boxes.append((str(label), tuple(v / 1000.0 for v in box)))
    return boxes


def iou(a, b):
    ih = max(0.0, min(a[2], b[2]) - max(a[0], b[0]))
    iw = max(0.0, min(a[3], b[3]) - max(a[1], b[1]))
    inter = ih * iw
    union = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter
    return inter / union if union > 0 else 0.0


def match(pred, truth, threshold=0.5):
    used, tp = set(), 0
    for label, box in pred:
        best, best_j = 0.0, -1
        for j, (tlabel, tbox) in enumerate(truth):
            if j not in used and tlabel == label and iou(box, tbox) > best:
                best, best_j = iou(box, tbox), j
        if best >= threshold:
            used.add(best_j)
            tp += 1
    return tp


def evaluate(model, processor, data_dir, samples, device):
    model.eval()
    tp = n_pred = n_true = exact = n_text = 0
    for i, s in enumerate(samples):
        messages, images = split_sample(data_dir, s)
        want = messages[-1]["content"][0]["text"]
        prompt = processor.apply_chat_template(messages[:-1], tokenize=False, add_generation_prompt=True)
        inputs = processor(text=prompt, images=images or None, return_tensors="pt").to(device)
        with torch.inference_mode():
            out = model.generate(**inputs, max_new_tokens=512, do_sample=False)
        text = processor.decode(out[0][inputs["input_ids"].shape[-1]:], skip_special_tokens=True).strip()
        if s.get("task", "").startswith(("detect", "refer", "region_text", "segment", "keypoints")):
            pred, truth = parse_json_boxes(text), parse_json_boxes(want)
            tp += match(pred, truth)
            n_pred += len(pred)
            n_true += len(truth)
        else:
            n_text += 1
            exact += int(text == want.strip())
        if i < 5:
            print(f"  [{s.get('task')}]\n    want: {want[:120]}\n    got:  {text[:120]}")
    if n_true or n_pred:
        precision = tp / n_pred if n_pred else 0.0
        recall = tp / n_true if n_true else 0.0
        print(f"Boxes @IoU0.5: precision {precision:.3f}, recall {recall:.3f} ({tp} matched)")
    if n_text:
        print(f"Text answers: {exact}/{n_text} exact matches")


# ---- training -------------------------------------------------------------------

def main():
    args = parse_args()
    from peft import LoraConfig, PeftModel
    from transformers import AutoModelForImageTextToText, AutoProcessor
    from trl import SFTConfig, SFTTrainer

    device = "cuda" if torch.cuda.is_available() else "cpu"
    if device == "cpu":
        print("Warning: no CUDA GPU found; this will be very slow.")
    processor = AutoProcessor.from_pretrained(args.model)
    processor.image_processor.max_soft_tokens = args.image_tokens
    processor.tokenizer.padding_side = "right"

    quant = None
    if args.qlora:
        from transformers import BitsAndBytesConfig
        quant = BitsAndBytesConfig(load_in_4bit=True, bnb_4bit_quant_type="nf4",
                                   bnb_4bit_compute_dtype=torch.bfloat16)
    model = AutoModelForImageTextToText.from_pretrained(
        args.model, torch_dtype=torch.bfloat16, quantization_config=quant,
        device_map={"": 0} if device == "cuda" else None)

    train = read_jsonl(os.path.join(args.data, "train.jsonl"))
    val = read_jsonl(os.path.join(args.data, "val.jsonl"))
    print(f"{len(train)} training and {len(val)} validation samples")

    if not args.eval_only:
        def collate(batch):
            texts, image_lists, prompts = [], [], []
            for s in batch:
                messages, images = split_sample(args.data, s)
                texts.append(processor.apply_chat_template(messages, tokenize=False))
                prompt = processor.apply_chat_template(messages[:-1], tokenize=False,
                                                       add_generation_prompt=True)
                prompts.append(prompt)
                image_lists.append(images)
            enc = processor(text=texts, images=image_lists, return_tensors="pt", padding=True)
            labels = enc["input_ids"].clone()
            labels[enc["attention_mask"] == 0] = -100
            # Train on the answer only: everything up to the assistant turn
            # (system, image, prompt) is masked, as in Google's guide.
            for row, (prompt, images) in enumerate(zip(prompts, image_lists)):
                prompt_ids = processor(text=prompt, images=images, return_tensors="pt")["input_ids"]
                labels[row, :prompt_ids.shape[-1]] = -100
            enc["labels"] = labels
            return enc

        lora = LoraConfig(r=args.lora_r, lora_alpha=2 * args.lora_r, lora_dropout=0.0,
                          target_modules=["q_proj", "k_proj", "v_proj", "o_proj",
                                          "gate_proj", "up_proj", "down_proj"],
                          exclude_modules=r"model\.(vision_tower|audio_tower)\..*",
                          task_type="CAUSAL_LM")
        config = SFTConfig(
            output_dir=args.output, num_train_epochs=args.epochs,
            per_device_train_batch_size=args.batch, gradient_accumulation_steps=args.grad_accum,
            learning_rate=args.lr, warmup_ratio=0.03, lr_scheduler_type="cosine", bf16=True,
            logging_steps=10, save_strategy="epoch", save_total_limit=2,
            gradient_checkpointing=True, gradient_checkpointing_kwargs={"use_reentrant": False},
            dataset_text_field="", dataset_kwargs={"skip_prepare_dataset": True},
            remove_unused_columns=False, report_to="none")
        from datasets import Dataset
        trainer = SFTTrainer(model=model, args=config, train_dataset=Dataset.from_list(train),
                             data_collator=collate, peft_config=lora,
                             processing_class=processor)
        trainer.train()
        trainer.save_model(args.output)
        processor.save_pretrained(args.output)
        model = trainer.model
        print(f"LoRA adapter saved to {args.output}")
    else:
        model = PeftModel.from_pretrained(model, args.output)

    if val:
        print("Evaluating on the validation split ...")
        evaluate(model, processor, args.data, val[:args.eval_samples], device)


if __name__ == "__main__":
    main()
