#!/usr/bin/env python3
"""Fine-tune InternVL on a dataset exported by PicAnnotate.

For InternVL 3 and 3.5 in their Hugging Face form, whose names end in "-HF" or "-hf".

LoRA (r 16, alpha 32) on the language model with the vision encoder left frozen, loss
on the answer only. bf16 by default; --qlora loads the base model in 4-bit for the
larger sizes.

On a 32 GB GPU (RTX 5090): up to 8B comfortably, 14B with small batches, 38B only with
--qlora and --batch 1.

    python train_internvl.py                                 # data beside this script
    python train_internvl.py --model OpenGVLab/InternVL3_5-8B-HF --batch 1

Afterwards it scores the validation split, each task on its own.
"""
import json
import os
import re

from vlm_chat_training import Answer, Family, main, numbers


class InternVL(Family):
    model = "OpenGVLab/InternVL3_5-4B-HF"
    folder = "internvl-lora"
    lr = 1e-4

    def add_arguments(self, parser):
        parser.add_argument("--image-tiles", type=int, default=12,
                            help="an image is cut into up to this many tiles of 448 x 448 pixels, 256 tokens each, "
                                 "and seen once more as a whole. More shows small objects better and needs more memory")

    def prepare(self, processor, args):
        self.side = processor.image_processor.size["height"]
        return {"crop_to_patches": args.image_tiles > 1, "min_patches": 1, "max_patches": args.image_tiles}

    def prepare_clips(self, processor):
        # A frame is one tile. The processor's own setting is a size this model has no
        # room for.
        processor.video_processor.size = {"height": self.side, "width": self.side}

    def parse(self, text):
        if text.strip().rstrip(".") == "None":
            return Answer()
        found = re.findall(r"<ref>(.*?)</ref>\s*<box>(.*?)</box>", text, re.S)
        if not found:
            return None
        boxes = []
        for label, written in found:
            try:
                several = json.loads(written)
            except json.JSONDecodeError:
                continue
            for one in several if isinstance(several, list) else []:
                box = numbers(one, 4)
                if box:   # x before y; the scores want y first
                    boxes.append((label.strip(), (box[1], box[0], box[3], box[2])))
        return Answer(boxes=boxes)


if __name__ == "__main__":
    main(InternVL(), __doc__, os.path.dirname(os.path.abspath(__file__)))
