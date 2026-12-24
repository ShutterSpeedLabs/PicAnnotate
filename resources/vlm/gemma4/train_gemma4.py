#!/usr/bin/env python3
"""Fine-tune Gemma 4 on a dataset exported by PicAnnotate.

Follows Google's "Vision fine-tuning with Gemma 4" guide: LoRA (r 16, alpha 32) on
the language model with the vision and audio towers left frozen, loss on the
assistant's answer only. bf16 by default; --qlora loads the base model in 4-bit for
the larger sizes.

On a 32 GB GPU (RTX 5090): E2B and E4B comfortably, 12B with LoRA, 26B A4B and
31B only with --qlora and small batches.

    python train_gemma4.py                                   # data beside this script
    python train_gemma4.py --model google/gemma-4-12B-it --image-tokens 560

Afterwards it scores the validation split, each task on its own: boxes and
outlines by overlap, keypoints by distance, text by exact match.
You must accept the Gemma terms on Hugging Face and log in first.
"""
import os

from vlm_chat_training import Answer, Family, json_items, main, numbers
from vlm_scoring import polygon_mask


def boxes_of(items):
    found = [(str(i.get("label", i.get("text", ""))), numbers(i.get("box_2d"), 4)) for i in items]
    return [(label, box) for label, box in found if box]


def masks_of(items):
    masks = []
    for i in items:
        outline = i.get("outline")
        points = [numbers(p, 2) for p in outline] if isinstance(outline, list) else []
        points = [p for p in points if p]
        if len(points) >= 3:
            masks.append((str(i.get("label", "")), polygon_mask([points])))
    return masks


def points_of(items):
    objects = []
    for i in items:
        points = {}
        for p in i.get("points") or []:
            at = numbers(p.get("point"), 2) if isinstance(p, dict) else None
            if at:
                points[str(p.get("name", ""))] = at
        if points:
            objects.append((str(i.get("label", "")), numbers(i.get("box_2d"), 4), points))
    return objects


class Gemma4(Family):
    model = "google/gemma-4-E4B-it"
    folder = "gemma4-lora"
    lr = 2e-4

    def add_arguments(self, parser):
        parser.add_argument("--image-tokens", type=int, default=560, choices=[70, 140, 280, 560, 1120],
                            help="visual token budget per image; detection needs 560 or more")

    def prepare(self, processor, args):
        processor.image_processor.max_soft_tokens = args.image_tokens
        return {}

    def parse(self, text):
        items = json_items(text)
        return None if items is None else Answer(boxes_of(items), masks_of(items), points_of(items))


if __name__ == "__main__":
    main(Gemma4(), __doc__, os.path.dirname(os.path.abspath(__file__)))
