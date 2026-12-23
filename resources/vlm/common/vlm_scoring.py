"""Scores a vision-language model's answers against the labels.

Used by the training scripts PicAnnotate writes beside an export. Everything is
in coordinates from 0 to 1 of the image's height and width. These models give no
confidence with a box, so the scores are precision, recall and F1 at a fixed
overlap rather than an average precision.
"""
from collections import OrderedDict

import numpy as np
from PIL import Image, ImageDraw

YES, NO = ("yes", "हाँ", "हां"), ("no", "नहीं")
CANVAS = 512   # masks are compared on a grid this size; overlap does not depend on aspect


def iou(a, b):
    """Overlap of two (ymin, xmin, ymax, xmax) boxes, 0 to 1."""
    ih = max(0.0, min(a[2], b[2]) - max(a[0], b[0]))
    iw = max(0.0, min(a[3], b[3]) - max(a[1], b[1]))
    inter = ih * iw
    union = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter
    return inter / union if union > 0 else 0.0


def polygon_mask(outlines):
    """A CANVAS x CANVAS mask of polygons given as [(y, x), ...]."""
    image = Image.new("L", (CANVAS, CANVAS), 0)
    draw = ImageDraw.Draw(image)
    for outline in outlines:
        if len(outline) >= 3:
            draw.polygon([(x * CANVAS, y * CANVAS) for y, x in outline], fill=255)
    return np.asarray(image) > 127


def patch_mask(patch, box):
    """A CANVAS x CANVAS mask from a mask of the box's contents (2D, 0 to 1)."""
    y0, x0, y1, x1 = (int(round(v * CANVAS)) for v in box)
    out = np.zeros((CANVAS, CANVAS), dtype=bool)
    if y1 <= y0 or x1 <= x0:
        return out
    image = Image.fromarray((np.clip(patch, 0, 1) * 255).astype(np.uint8))
    out[y0:y1, x0:x1] = np.asarray(image.resize((x1 - x0, y1 - y0), Image.BILINEAR)) > 127
    return out


def mask_iou(a, b):
    union = np.logical_or(a, b).sum()
    return float(np.logical_and(a, b).sum() / union) if union else 0.0


def pair_up(pred, truth, similarity, threshold):
    """Pairs predictions with labels of the same name, best match first.

    `pred` and `truth` are lists of (label, value). Returns [(i, j, similarity)].
    """
    candidates = []
    for i, (label, value) in enumerate(pred):
        for j, (tlabel, tvalue) in enumerate(truth):
            if label == tlabel:
                s = similarity(value, tvalue)
                if s >= threshold:
                    candidates.append((s, i, j))
    pairs, used_i, used_j = [], set(), set()
    for s, i, j in sorted(candidates, key=lambda c: -c[0]):
        if i not in used_i and j not in used_j:
            used_i.add(i)
            used_j.add(j)
            pairs.append((i, j, s))
    return pairs


class Scores:
    """Collects results per task and prints one line for each."""

    def __init__(self):
        self.tasks = OrderedDict()

    def _task(self, name):
        return self.tasks.setdefault(name, {"samples": 0, "matched": 0, "pred": 0, "truth": 0,
                                            "iou": 0.0, "unread": 0, "near": 0, "points": 0,
                                            "exact": 0, "text": 0,
                                            "yes_no": 0, "yes_said": 0, "yes_right": 0})

    def _objects(self, name, pred, truth, similarity, readable):
        t = self._task(name)
        pairs = pair_up(pred, truth, similarity, 0.5)
        t["samples"] += 1
        t["unread"] += 0 if readable else 1
        t["matched"] += len(pairs)
        t["pred"] += len(pred)
        t["truth"] += len(truth)
        t["iou"] += sum(s for _, _, s in pairs)
        return pairs

    def add_boxes(self, name, pred, truth, readable=True):
        """`pred`, `truth`: [(label, box)]. `readable`: the answer could be parsed.

        This and the next three return whether the answer is right as a whole.
        """
        pairs = self._objects(name, pred, truth, iou, readable)
        return len(pairs) == len(pred) == len(truth)

    def add_masks(self, name, pred, truth, readable=True):
        """`pred`, `truth`: [(label, boolean mask)]."""
        pairs = self._objects(name, pred, truth, mask_iou, readable)
        return len(pairs) == len(pred) == len(truth)

    def add_points(self, name, pred, truth, image_size, readable=True, tolerance=0.1):
        """`pred`, `truth`: [(label, box or None, {point name: (y, x)})].

        A point counts when it lies within `tolerance` of the object's longer
        side (of the image's longer side / 4 for a point without an object).
        """
        width, height = image_size
        t = self._task(name)
        t["samples"] += 1
        t["unread"] += 0 if readable else 1
        t["points"] += sum(len(points) for _, _, points in truth)

        def closeness(a, b):
            if a[0] is not None and b[0] is not None:
                return iou(a[0], b[0])
            shared = [k for k in b[1] if k in a[1]]
            if not shared:
                return 0.0
            d = np.mean([np.hypot((a[1][k][0] - b[1][k][0]) * height,
                                  (a[1][k][1] - b[1][k][1]) * width) for k in shared])
            return max(0.0, 1.0 - d / max(width, height))

        before = t["near"]
        items = lambda rows: [(label, (box, points)) for label, box, points in rows]
        for i, j, _ in pair_up(items(pred), items(truth), closeness, 0.3):
            _, box, points = truth[j]
            side = (max((box[2] - box[0]) * height, (box[3] - box[1]) * width) if box
                    else max(width, height) / 4.0)
            for key, (y, x) in points.items():
                if key in pred[i][2]:
                    py, px = pred[i][2][key]
                    near = np.hypot((py - y) * height, (px - x) * width) <= tolerance * side
                    t["near"] += int(near)
        return len(pred) == len(truth) and t["near"] - before == sum(len(points) for _, _, points in truth)

    def add_text(self, name, pred, truth):
        t = self._task(name)
        t["samples"] += 1
        t["text"] += 1
        t["exact"] += int(pred.strip() == truth.strip())
        if truth.strip().lower() in YES + NO:
            # A model that has only learnt to say yes shows here, and not in
            # the share of right answers alone.
            t["yes_no"] += 1
            t["yes_said"] += int(pred.strip().lower().rstrip(".") in YES)
            t["yes_right"] += int(truth.strip().lower() in YES)
        return pred.strip() == truth.strip()

    def table(self):
        """The same as report(), as a list of dictionaries."""
        rows = []
        for name, t in self.tasks.items():
            row = {"task": name, "samples": t["samples"], "unread": t["unread"]}
            if t["text"]:
                row["exact"] = round(t["exact"] / t["text"], 4)
            elif t["points"]:
                row["near"] = round(t["near"] / t["points"], 4)
            else:
                row["precision"] = round(t["matched"] / t["pred"] if t["pred"] else float(t["truth"] == 0), 4)
                row["recall"] = round(t["matched"] / t["truth"] if t["truth"] else 1.0, 4)
                row["overlap"] = round(t["iou"] / t["matched"] if t["matched"] else 0.0, 4)
            rows.append(row)
        return rows

    def report(self):
        lines = []
        for name, t in self.tasks.items():
            line = "%-14s %4d samples  " % (name, t["samples"])
            if t["text"]:
                line += "exact answers %.3f" % (t["exact"] / t["text"])
                if t["yes_no"]:
                    line += "  (said yes %d times, right would be %d of %d)" % (
                        t["yes_said"], t["yes_right"], t["yes_no"])
            elif t["points"]:
                line += "points within 10%% of the object's size: %.3f of %d" % (
                    t["near"] / t["points"], t["points"])
            else:
                precision = t["matched"] / t["pred"] if t["pred"] else float(t["truth"] == 0)
                recall = t["matched"] / t["truth"] if t["truth"] else 1.0
                f1 = 2 * precision * recall / (precision + recall) if precision + recall else 0.0
                line += "precision %.3f  recall %.3f  F1 %.3f  mean overlap %.3f" % (
                    precision, recall, f1, t["iou"] / t["matched"] if t["matched"] else 0.0)
            if t["unread"]:
                line += "  (%d answers could not be read)" % t["unread"]
            lines.append(line)
        return "\n".join(lines)
