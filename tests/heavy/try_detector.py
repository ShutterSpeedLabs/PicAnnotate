#!/usr/bin/env python3
"""Trains a detector on a small made-up dataset, with the scripts that PicAnnotate writes.

    python try_detector.py boxes WORKFOLDER        or outlines, turned, keypoints, classes

The dataset has the form that io/detectordataset.cpp gives it. Then the ONNX file is read the
way ai/rfdetrdetector.cpp reads it, and what is found is compared with the labels.
"""
import json
import math
import random
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
SCRIPTS = HERE.parent.parent / "resources" / "detector"
WIDTH, HEIGHT = 480, 360
CLASSES = ["disc", "block"]


def picture(rng, kind):
    """Discs and turned blocks on a noisy ground, and what is where."""
    noise = np.random.default_rng(rng.randrange(1 << 30)).integers(60, 110, (HEIGHT // 8, WIDTH // 8, 3), dtype=np.uint8)
    image = Image.fromarray(noise).resize((WIDTH, HEIGHT), Image.BILINEAR)
    pen = ImageDraw.Draw(image)
    things, taken = [], []
    for _ in range(rng.randint(1, 4)):
        size = rng.randint(50, 110)
        x, y = rng.randint(size, WIDTH - size), rng.randint(size, HEIGHT - size)
        if any(math.hypot(x - a, y - b) < size + c for a, b, c in taken):
            continue
        taken.append((x, y, size))
        which = 0 if kind == "keypoints" else rng.randrange(2)
        shade = rng.randint(150, 230)
        if which == 0:
            radius = size / 2
            ring = [(x + radius * math.cos(a / 24 * 2 * math.pi), y + radius * math.sin(a / 24 * 2 * math.pi)) for a in range(24)]
            pen.polygon(ring, fill=(shade, 60, 50))
        else:
            angle, wide, high = rng.uniform(0, math.pi), size / 2, size / 4
            ring = [(x + a * wide * math.cos(angle) - b * high * math.sin(angle), y + a * wide * math.sin(angle) + b * high * math.cos(angle))
                    for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
            pen.polygon(ring, fill=(50, 80, shade))
        points = []
        if kind == "keypoints":
            for dx, dy, colour in ((-0.3, 0, "white"), (0.3, 0, "yellow"), (0, 0.3, "black")):
                px, py = x + dx * size, y + dy * size
                pen.ellipse((px - 5, py - 5, px + 5, py + 5), fill=colour)
                points += [round(px, 2), round(py, 2), 2]
        xs, ys = [p[0] for p in ring], [p[1] for p in ring]
        things.append({"class": which, "box": [min(xs), min(ys), max(xs) - min(xs), max(ys) - min(ys)], "ring": [round(v, 2) for p in ring for v in p], "points": points})
    return image, things


def make(folder, kind, counts):
    rng = random.Random(7)
    folder.mkdir(parents=True, exist_ok=True)
    classes = CLASSES[:1] if kind == "keypoints" else CLASSES
    lines, number, objects = [], 0, 0
    for part, count in counts.items():
        (folder / part).mkdir(exist_ok=True)
        images, notes = [], []
        for i in range(count):
            image, things = single(rng, i % 2) if kind == "classes" else picture(rng, kind)
            name = f"{part}{i:03d}.jpg"
            image.save(folder / part / name, quality=92)
            images.append({"id": i + 1, "file_name": name, "width": WIDTH, "height": HEIGHT})
            lines.append(json.dumps({"image": f"{part}/{name}", "classes": sorted({classes[t["class"]] for t in things}), "part": part}))
            for t in things:
                number += 1
                note = {"id": number, "image_id": i + 1, "category_id": t["class"], "iscrowd": 0, "bbox": [round(v, 2) for v in t["box"]], "area": round(t["box"][2] * t["box"][3], 2),
                        "segmentation": [t["ring"]] if kind in ("outlines", "turned") else []}
                if kind == "keypoints":
                    note.update(keypoints=t["points"], num_keypoints=3)
                notes.append(note)
        objects += len(notes)
        if kind != "classes":
            categories = [{"id": i, "name": name, "supercategory": "none"} for i, name in enumerate(classes)]
            if kind == "keypoints":
                categories[0].update(keypoints=["left", "right", "chin"], skeleton=[[1, 3], [2, 3]])
            (folder / part / "_annotations.coco.json").write_text(json.dumps({"info": {}, "licenses": [], "images": images, "annotations": notes, "categories": categories}), encoding="utf-8")
    task = {"task": kind, "name": f"try {kind}", "classes": classes, "images": {"test": 0, **counts}, "objects": objects}
    if kind == "classes":
        (folder / "images.jsonl").write_text("\n".join(lines) + "\n", encoding="utf-8")
        task["only_one"] = True
    if kind == "keypoints":
        task.update(keypoints=[{"class": classes[0], "points": ["left", "right", "chin"], "edges": [[0, 2], [1, 2]]}], flip_pairs=[0, 1])
    (folder / "task.json").write_text(json.dumps(task), encoding="utf-8")


def single(rng, which):
    while True:
        image, things = picture(rng, "classes")
        if things and all(t["class"] == which for t in things):
            return image, things


def train(folder, kind, *more):
    script = SCRIPTS / ("train_classes.py" if kind == "classes" else "train_detector.py")
    command = [sys.executable, str(script), "--data", str(folder), "--output", str(folder / "trained"), "--device", "cpu", "--workers", "0", "--progress", *more]
    print("$", *command[1:], flush=True)
    started = time.time()
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace", check=False)
    events = [json.loads(line[2:]) for line in done.stdout.splitlines() if line.startswith("@@")]
    print(f"  {time.time() - started:.0f} s, ended with {done.returncode}, {len(events)} events: {sorted({e['event'] for e in events})}")
    for event in events:
        if event["event"] in ("begin", "measured", "model", "done", "stopped"):
            print("   ", json.dumps(event))
    print("    loss", *(f"{event['loss']:.2f}" for event in events if event["event"] == "step"))
    if done.returncode:
        print(done.stdout[-6000:])
        raise SystemExit(f"{kind}: the training failed")
    print("\n".join("   | " + line for line in done.stdout.splitlines() if not line.startswith("@@"))[-1500:])
    return events


def iou(a, b):
    left, top, right, bottom = max(a[0], b[0]), max(a[1], b[1]), min(a[0] + a[2], b[0] + b[2]), min(a[1] + a[3], b[1] + b[3])
    both = max(0, right - left) * max(0, bottom - top)
    return both / (a[2] * a[3] + b[2] * b[3] - both)


def look(folder, kind):
    """As the program reads it: which outputs there are, and what is found."""
    import onnxruntime

    about = json.loads((folder / "trained" / "model.json").read_text(encoding="utf-8"))
    session = onnxruntime.InferenceSession(str(folder / "trained" / "model.onnx"), providers=["CPUExecutionProvider"])
    entry = session.get_inputs()[0]
    outputs = {o.name: o.shape for o in session.get_outputs()}
    print("  input", entry.name, entry.shape, "outputs", outputs)
    print("  about", json.dumps(about))
    wanted = {"dets", "labels"} | ({"masks"} if kind in ("outlines", "turned") else set()) | ({"keypoints"} if kind == "keypoints" else set())
    assert wanted <= set(outputs), f"the outputs are called otherwise: {outputs}"
    assert about["onnx_off_by"] is not None and about["onnx_off_by"] < 0.01, "ONNX and the model differ"
    truth = json.loads((folder / "valid" / "_annotations.coco.json").read_text(encoding="utf-8"))
    height, width = entry.shape[2:4]
    there = 0
    offs, covers, tops, seen = [], [], [], []
    for image in truth["images"]:
        pixels = Image.open(folder / "valid" / image["file_name"]).convert("RGB").resize((width, height), Image.BILINEAR)
        values = (np.asarray(pixels, dtype=np.float32) / 255 - [0.485, 0.456, 0.406]) / [0.229, 0.224, 0.225]
        answer = dict(zip(outputs, session.run(None, {entry.name: values.astype(np.float32).transpose(2, 0, 1)[None]})))
        scores = 1 / (1 + np.exp(-answer["labels"][0]))
        assert scores.shape[1] >= len(about["classes"]), scores.shape
        labels = [a for a in truth["annotations"] if a["image_id"] == image["id"]]
        there += len(labels)
        tops.append(float(scores[:, : len(about["classes"])].max()))
        for query in np.argsort(-scores[:, : len(about["classes"])].max(1))[:20]:
            name = int(scores[query, : len(about["classes"])].argmax())
            if scores[query, name] < 0.05:
                continue
            cx, cy, w, h = answer["dets"][0][query] * [WIDTH, HEIGHT, WIDTH, HEIGHT]
            best = max(labels, key=lambda a: iou(a["bbox"], [cx - w / 2, cy - h / 2, w, h]), default=None)
            if best is None or best["category_id"] != name or iou(best["bbox"], [cx - w / 2, cy - h / 2, w, h]) < 0.5:
                seen.append((float(scores[query, name]), None))
                continue
            seen.append((float(scores[query, name]), (image["id"], best["id"])))
            if "masks" in answer:
                mask = np.asarray(Image.fromarray(answer["masks"][0][query]).resize((WIDTH, HEIGHT), Image.BILINEAR)) > 0
                ring = Image.new("1", (WIDTH, HEIGHT))
                ImageDraw.Draw(ring).polygon(best["segmentation"][0], fill=1)
                ring = np.asarray(ring)
                covers.append((mask & ring).sum() / max(1, (mask | ring).sum()))
            if kind == "keypoints":
                points = answer["keypoints"][0][query][:3]
                offs += [math.hypot(points[i][0] * WIDTH - best["keypoints"][3 * i], points[i][1] * HEIGHT - best["keypoints"][3 * i + 1]) for i in range(3)]
    # After so few steps a model is right long before it is sure: the best limit is looked for.
    best_f1, right, found, limit = 0.0, 0, 0, 0.0
    for at in np.arange(0.05, 0.95, 0.05):
        over = [which for score, which in seen if score >= at]
        hits = len({which for which in over if which})
        f1 = 2 * hits / max(1, len(over) + there)
        if f1 > best_f1:
            best_f1, right, found, limit = f1, hits, len(over), at
    print(f"  {right} right of {found} found from a score of {limit:.2f}, {there} are there; surest {max(tops):.2f}")
    if covers:
        print(f"  outlines cover {np.mean(covers):.2f} of the true ones")
    if offs:
        print(f"  keypoints are {np.mean(offs):.1f} pixels off")
    return right, there


def main():
    kind, work = sys.argv[1], Path(sys.argv[2])
    steps = sys.argv[3] if len(sys.argv) > 3 else "60"
    folder = work / kind
    make(folder, kind, {"train": 60, "valid": 12})
    if kind == "classes":
        # The larger one needs more rounds with so few images: 12 of nano, the usual 30 of small.
        for size, epochs, least in (("nano", "12", 0.9), ("small", "30", 0.8)):
            train(folder, kind, "--epochs", epochs, "--model", size)
            about = json.loads((folder / "trained" / "model.json").read_text(encoding="utf-8"))
            print("  about", json.dumps(about))
            assert about["scores"]["accuracy"] >= least, "it did not learn to tell a disc from a block"
            assert about["onnx_off_by"] < 0.01, "ONNX and the model differ"
        return
    size = "preview" if kind == "keypoints" else "nano"
    common = ["--model", size, "--batch", "2", "--grad-accum", "1", "--epochs", "3"]
    train(folder, kind, *common, "--steps", steps)
    kept = json.loads((folder / "trained" / "model.json").read_text(encoding="utf-8"))["scores"]
    assert abs(kept["ap"] - kept["best_validation_ap"]) < 0.02, f"the last score is not that of the curve: {kept}"
    right, there = look(folder, kind)
    assert right >= there * 0.6, "it did not learn to find them"
    if kind == "boxes":
        # Scored again, a second round from the first one's result, and a stop with going on.
        train(folder, kind, "--model", size, "--batch", "2", "--eval-only", "--no-onnx")
        second = work / "second"
        make(second, kind, {"train": 20, "valid": 6})
        (second / "trained").mkdir(exist_ok=True)
        (second / "trained" / "STOP").write_text("")
        events = train(second, kind, *common, "--start-from", str(folder / "trained" / "checkpoint_best_total.pth"))
        assert any(e["event"] == "stopped" for e in events), "it did not stop"
        (second / "trained" / "STOP").unlink()
        train(second, kind, "--model", size, "--batch", "2", "--grad-accum", "1", "--epochs", "1", "--resume")
        look(second, kind)


main()
