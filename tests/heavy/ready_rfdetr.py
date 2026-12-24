"""How the ready RF-DETR of onnx-community wants its picture: less ImageNet's mean, or plain.

Its settings say plain, the program that it comes from does the other. Ten photographs of COCO
are given to that program and, both ways, to the ONNX file; the right way gives the same.

    python tests/heavy/ready_rfdetr.py rfdetr-nano.onnx
"""
import io
import sys
import urllib.request

import numpy as np
import onnxruntime
import rfdetr
import torchvision.transforms.functional as F
from PIL import Image

PHOTOS = (39769, 139, 285, 632, 724, 776, 785, 802, 872, 885)
WAYS = {"less ImageNet's mean": ([0.485, 0.456, 0.406], [0.229, 0.224, 0.225]), "plain": ([0, 0, 0], [1, 1, 1])}


def iou(a, b):
    left, top, right, bottom = max(a[0], b[0]), max(a[1], b[1]), min(a[2], b[2]), min(a[3], b[3])
    both = max(0, right - left) * max(0, bottom - top)
    return both / ((a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - both)


original = rfdetr.RFDETRNano()
session = onnxruntime.InferenceSession(sys.argv[1], providers=["CPUExecutionProvider"])
entry = session.get_inputs()[0]
print("input", entry.name, entry.shape, "outputs", {o.name: o.shape for o in session.get_outputs()})
apart = {way: [] for way in WAYS}
covers = {way: [] for way in WAYS}
objects = 0
for photo in PHOTOS:
    with urllib.request.urlopen(f"http://images.cocodataset.org/val2017/{photo:012d}.jpg", timeout=60) as file:
        image = Image.open(io.BytesIO(file.read())).convert("RGB")
    wanted = original.predict(image, threshold=0.5)
    objects += len(wanted.confidence)
    # Made smaller as the original does it, and PicAnnotate too: without smoothing.
    pixels = F.resize(F.to_tensor(image), [384, 384], antialias=False).numpy().transpose(1, 2, 0)
    for way, (mean, deviation) in WAYS.items():
        ready = ((pixels - mean) / deviation).astype(np.float32).transpose(2, 0, 1)[None]
        logits, boxes = session.run(["logits", "pred_boxes"], {entry.name: ready})
        scores = 1 / (1 + np.exp(-logits[0]))
        cx, cy, w, h = (boxes[0] * [image.width, image.height, image.width, image.height]).T
        corners = np.stack([cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2], 1)
        for box, score, number in zip(wanted.xyxy, wanted.confidence, wanted.class_id):
            shared = np.array([iou(box, one) for one in corners])
            best = int((shared * (scores[:, number] > 0.05)).argmax())
            covers[way].append(shared[best])
            apart[way].append(abs(scores[best, number] - score))
print(f"{objects} objects that the original is sure of")
for way in WAYS:
    print(f"  {way:22} scores differ by {np.mean(apart[way]):.3f}, boxes cover {np.mean(covers[way]):.3f}")
assert np.mean(apart["less ImageNet's mean"]) < np.mean(apart["plain"]), "the reader prepares the picture the wrong way"
assert np.mean(apart["less ImageNet's mean"]) < 0.05 and np.mean(covers["less ImageNet's mean"]) > 0.9
