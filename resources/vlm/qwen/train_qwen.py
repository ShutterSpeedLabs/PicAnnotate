#!/usr/bin/env python3
"""Fine-tune a Qwen vision model on a dataset exported by PicAnnotate.

For Qwen3-VL and the later Qwen models that see images (Qwen3.5, 3.6, 3.8). Not for
Qwen2.5-VL, whose boxes are in pixels of the resized image.

LoRA (r 16, alpha 32) on the language model with the vision encoder left frozen, loss
on the answer only, thinking off. bf16 by default; --qlora loads the base model in
4-bit for the larger sizes.

On a 32 GB GPU (RTX 5090): up to 9B comfortably, 27B only with --qlora and --batch 1.
Qwen3.5 and later need the package flash-linear-attention to be fast, see README.md.

    python train_qwen.py                                     # data beside this script
    python train_qwen.py --model Qwen/Qwen3-VL-8B-Instruct --image-tokens 2048

Afterwards it scores the validation split, each task on its own.
"""
import os

from vlm_chat_training import Answer, Family, json_items, main, numbers


class Qwen(Family):
    model = "Qwen/Qwen3-VL-4B-Instruct"
    folder = "qwen-lora"
    lr = 1e-4
    template = {"enable_thinking": False}
    # Qwen3.5 and later mix two kinds of attention; the second has layers of its own.
    layers = (r".*language_model.*\.(q_proj|k_proj|v_proj|o_proj|gate_proj|up_proj|down_proj"
              r"|in_proj_qkv|in_proj_z|in_proj_a|in_proj_b|out_proj)")

    def add_arguments(self, parser):
        parser.add_argument("--image-tokens", type=int, default=1024,
                            help="about how many tokens an image becomes, at 32 x 32 pixels each. Images are enlarged "
                                 "or made smaller to fit; more shows small objects better and needs more memory")

    def prepare(self, processor, args):
        # Without a lower limit a small image stays small, and so do the objects on it.
        pixels = args.image_tokens * 32 * 32
        processor.image_processor.size = {"shortest_edge": pixels, "longest_edge": pixels}
        return {}

    def parse(self, text):
        items = json_items(text)
        if items is None:
            return None
        # Qwen writes x before y; the scores want y first.
        turned = lambda box: (box[1], box[0], box[3], box[2]) if box else None
        boxes, points = [], []
        for i in items:
            label, box = str(i.get("label", i.get("text_content", ""))), turned(numbers(i.get("bbox_2d"), 4))
            if box:
                boxes.append((label, box))
            named = {}
            for p in i.get("keypoints") or []:
                at = numbers(p.get("point_2d"), 2) if isinstance(p, dict) else None
                if at:
                    named[str(p.get("label", ""))] = (at[1], at[0])
            if named:
                points.append((label, box, named))
        return Answer(boxes=boxes, points=points)


if __name__ == "__main__":
    main(Qwen(), __doc__, os.path.dirname(os.path.abspath(__file__)))
