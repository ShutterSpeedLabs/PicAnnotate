"""Compares PicAnnotate's average precision with that of pycocotools.

    test_quality scores FOLDER
    python check_scores.py FOLDER
"""
import json
import sys

from pycocotools.coco import COCO
from pycocotools.cocoeval import COCOeval

folder = sys.argv[1]
truth = COCO(folder + "/labels.json")
judge = COCOeval(truth, truth.loadRes(folder + "/results.json"), "bbox")
judge.evaluate()
judge.accumulate()
judge.summarize()
with open(folder + "/ours.json", encoding="utf-8") as file:
    ours = json.load(file)
wrong = 0
for name, theirs in zip(("ap", "ap50", "ap75", "small", "medium", "large"), judge.stats[:6]):
    print(f"{name:7} ours {ours[name]:.6f}  pycocotools {theirs:.6f}")
    if abs(ours[name] - theirs) > 1e-6:
        wrong += 1
print(f"6 checks, {wrong} failures")
sys.exit(1 if wrong else 0)
