#!/usr/bin/env python3
"""Trains a detector on a dataset that PicAnnotate wrote, with RF-DETR (Apache-2.0).

    python train_detector.py                         trains with the usual settings
    python train_detector.py --model small --epochs 40
    python train_detector.py --resume                goes on after a stop
    python train_detector.py --eval-only             scores the trained model again

What it is trained for stands in task.json beside this file: boxes, outlines, turned boxes
or keypoints. The result is in the output folder: model.onnx and model.json, which
PicAnnotate takes in with "Use in PicAnnotate".
"""
import argparse
import json
import os
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
# Only the models under the Apache licence; the XL ones have another.
MODELS = {
    "boxes": {"nano": "RFDETRNano", "small": "RFDETRSmall", "medium": "RFDETRMedium", "large": "RFDETRLarge"},
    "outlines": {"nano": "RFDETRSegNano", "small": "RFDETRSegSmall", "medium": "RFDETRSegMedium", "large": "RFDETRSegLarge"},
    "keypoints": {"preview": "RFDETRKeypointPreview"},
}
# Turned boxes are learnt as outlines with four corners; PicAnnotate then takes the
# smallest turned box around what is found.
MODELS["turned"] = MODELS["outlines"]
METRICS = {"boxes": "mAP_50_95", "outlines": "segm_mAP_50_95", "turned": "segm_mAP_50_95", "keypoints": "keypoint_map_50_95"}
STOP_CHECKPOINT = "stopped.ckpt"


def say(event, **values):
    """A line for PicAnnotate's training window."""
    if ARGS.progress:
        print("@@" + json.dumps({"event": event, **values}), flush=True)


def arguments():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--data", type=Path, default=HERE, help="the folder with train/ and valid/")
    parser.add_argument("--output", type=Path, default=HERE / "trained")
    parser.add_argument("--model", default=None, help="nano, small, medium or large")
    parser.add_argument("--epochs", type=float, default=30)
    parser.add_argument("--batch", type=int, default=0, help="images at once; 0 finds what fits the card")
    parser.add_argument("--grad-accum", type=int, default=0, help="0: so that 16 images count as one step")
    parser.add_argument("--lr", type=float, default=1e-4)
    parser.add_argument("--resolution", type=int, default=0, help="0: the model's own")
    parser.add_argument("--steps", type=int, default=0, help="ends after so many steps: a quick try")
    parser.add_argument("--patience", type=int, default=0, help="ends when so many epochs brought nothing; 0: never")
    parser.add_argument("--start-from", type=Path, default=None, help="checkpoint of an earlier round to begin with")
    parser.add_argument("--workers", type=int, default=2 if os.name == "nt" else 4)
    parser.add_argument("--device", default=None, help="cpu, cuda, mps")
    parser.add_argument("--resume", action="store_true")
    parser.add_argument("--eval-only", action="store_true")
    parser.add_argument("--no-onnx", action="store_true")
    parser.add_argument("--progress", action="store_true", help=argparse.SUPPRESS)
    return parser.parse_args()


def graphics():
    """The card's name and memory in GB, or nothing."""
    import torch

    if torch.cuda.is_available():
        card = torch.cuda.get_device_properties(0)
        return card.name, round(card.total_memory / 2**30, 1)
    if getattr(torch.backends, "mps", None) and torch.backends.mps.is_available():
        return "Apple graphics", round(torch.mps.recommended_max_memory() / 2**30, 1)
    return "", 0.0


def keep_below_the_brim():
    """On Windows, PyTorch is told to take no more than what is free on the card.

    A driver there does not always say "out of memory" when the card is full, but "device not
    ready", or it goes on in the computer's memory, very slowly. With a limit PyTorch says it itself.
    """
    import torch

    if os.name != "nt" or ARGS.device == "cpu" or not torch.cuda.is_available():
        return
    free, total = torch.cuda.mem_get_info()
    free += torch.cuda.memory_reserved()   # the model is there already
    torch.cuda.set_per_process_memory_fraction(min(1.0, 0.95 * free / total))


def make_follower(pl, metric):
    """Tells how the training goes, and stops it when PicAnnotate asks for it."""

    class Follower(pl.Callback):
        def __init__(self):
            self.begun = 0.0
            self.told = 0.0
            self.stopped = False
            self.scoring = False
            self.curve = []

        def on_train_start(self, trainer, module):
            self.begun = time.time()
            self.steps = ARGS.steps or int(trainer.estimated_stepping_batches)
            say("training", steps=self.steps, step=int(trainer.global_step))

        def on_train_batch_end(self, trainer, module, outputs, batch, batch_idx):
            step = int(trainer.global_step)
            if (ARGS.output / "STOP").exists() and not self.stopped:
                self.stopped = True
                trainer.save_checkpoint(str(ARGS.output / STOP_CHECKPOINT))
                say("saved", step=step)
                trainer.should_stop = True
            elif ARGS.steps and step >= ARGS.steps:
                trainer.should_stop = True
            now = time.time()
            if now - self.told < 1.0 and step != self.steps:
                return
            loss = outputs.get("loss") if isinstance(outputs, dict) else outputs
            if loss is None:
                loss = trainer.callback_metrics.get("train/loss")
            if loss is None:
                return
            self.told = now
            values = {}
            import torch

            if torch.cuda.is_available():
                values["gpu_gb"] = round(torch.cuda.max_memory_reserved() / 2**30, 1)
            say("step", step=step, steps=self.steps, loss=float(loss), seconds=now - self.begun, **values)

        def on_validation_end(self, trainer, module):
            # The last scoring goes through here too, and is no point of the curve.
            if trainer.sanity_checking or self.scoring:
                return
            found = {}
            for key, value in trainer.callback_metrics.items():
                found[str(key)] = float(value)
            for key in (f"val/ema_{metric}", f"val/{metric}"):
                if key in found:
                    self.curve.append(found[key])
                    say("measured", epoch=int(trainer.current_epoch) + 1, step=int(trainer.global_step), value=found[key], what="AP")
                    break

    return Follower()


def newest_checkpoint():
    there = [p for p in (ARGS.output / STOP_CHECKPOINT, ARGS.output / "last.ckpt") if p.exists()]
    return max(there, key=lambda p: p.stat().st_mtime) if there else None


def scores_of(metrics, metric):
    """What evaluate() says, in the few numbers that people compare."""
    found = {}
    for name, keys in {
        "ap": (metric,),
        "ap50": (metric.replace("50_95", "50"), "mAP_50"),
        "precision": ("precision",),
        "recall": ("recall",),
        "f1": ("F1", "f1"),
    }.items():
        for key, value in metrics.items():
            if any(str(key).split("/", 1)[-1].lower() == wanted.lower() for wanted in keys):
                found[name] = round(float(value), 4)
                break
    return found


def compare_onnx(model, path, images, resolution):
    """Whether the ONNX file finds the same as the trained model. How far off the worst box is, in parts of the image."""
    try:
        import numpy as np
        import onnxruntime
        import torch
        import torchvision.transforms.functional as F
        from PIL import Image, ImageOps
    except ImportError as why:
        print(f"The ONNX file was not compared: {why}")
        return None
    session = onnxruntime.InferenceSession(str(path), providers=["CPUExecutionProvider"])
    height, width = session.get_inputs()[0].shape[2:4]
    network = model.model.model.eval().to("cpu")
    worst = 0.0
    for image in images:
        pixels = F.to_tensor(ImageOps.exif_transpose(Image.open(image)).convert("RGB"))
        pixels = F.resize(pixels, [height, width], antialias=False)
        pixels = F.normalize(pixels, [0.485, 0.456, 0.406], [0.229, 0.224, 0.225]).unsqueeze(0)
        names = [out.name for out in session.get_outputs()]
        answers = dict(zip(names, session.run(None, {session.get_inputs()[0].name: pixels.numpy()})))
        with torch.no_grad():
            ours = network(pixels)
        ours = ours if isinstance(ours, dict) else {"pred_boxes": ours[0], "pred_logits": ours[1]}
        sure = torch.sigmoid(ours["pred_logits"][0]).max(-1).values.topk(5).indices.numpy()
        worst = max(worst, float(np.abs(answers["dets"][0][sure] - ours["pred_boxes"][0].numpy()[sure]).max()))
    return worst


def write_onnx(model, task, scores):
    """model.onnx, and model.json that says what is in it."""
    folder = ARGS.output / "export"
    made = model.export(output_dir=str(folder), format="onnx", verbose=False)
    path = Path(made) if made and Path(str(made)).suffix == ".onnx" else max(folder.glob("*.onnx"), key=lambda p: p.stat().st_mtime)
    target = ARGS.output / "model.onnx"
    os.replace(path, target)
    resolution = model.model_config.resolution
    height, width = resolution if isinstance(resolution, (tuple, list)) else (resolution, resolution)
    split = ARGS.data / "valid"
    images = sorted(p for p in split.iterdir() if p.suffix.lower() in (".jpg", ".jpeg", ".png", ".bmp", ".webp"))[:3]
    off = compare_onnx(model, target, images, resolution)
    if off is not None:
        print(f"The ONNX file gives the same boxes as the trained model within {100 * off:.3f} % of the image.")
        if off > 0.01:
            print("That is more than rounding. Use the checkpoint rather than the ONNX file.")
    about = {
        "family": "rfdetr",
        "task": task["task"],
        "name": task.get("name", "My detector"),
        "base": ARGS.model,
        "classes": task["classes"],
        "keypoints": task.get("keypoints", []),
        "width": int(width),
        "height": int(height),
        "onnx_off_by": off,
        "scores": scores,
        "trained": time.strftime("%Y-%m-%dT%H:%M:%S"),
        "license": "Apache-2.0",
    }
    with open(ARGS.output / "model.json", "w", encoding="utf-8") as file:
        json.dump(about, file, indent=2, ensure_ascii=False)
    say("model", path=str(ARGS.output / "model.json"), off=off)


def main():
    with open(ARGS.data / "task.json", encoding="utf-8") as file:
        task = json.load(file)
    kind = task["task"]
    sizes = MODELS[kind]
    ARGS.model = ARGS.model if ARGS.model in sizes else next(iter(sizes))
    counts = task.get("images", {})
    metric = METRICS[kind]

    import torch

    name, memory = graphics() if ARGS.device != "cpu" else ("", 0.0)
    say("begin", model=f"RF-DETR {ARGS.model}", training=counts.get("train", 0), held_out=counts.get("valid", 0), gpu=name, gpu_gb=memory)

    import pytorch_lightning as pl
    import rfdetr
    import rfdetr.training as training

    follower = make_follower(pl, metric)
    build = training.build_trainer

    def build_and_follow(*args, **kwargs):
        kwargs["extra_callbacks"] = list(kwargs.get("extra_callbacks") or []) + [follower]
        return build(*args, **kwargs)

    training.build_trainer = build_and_follow

    settings = {}
    if kind == "keypoints":
        from rfdetr.datasets._keypoint_schema import infer_coco_keypoint_schema

        schema = infer_coco_keypoint_schema(ARGS.data / "train" / "_annotations.coco.json")
        settings = {"num_classes": len(schema.class_names), "num_keypoints_per_class": schema.num_keypoints_per_class}
    best = ARGS.output / "checkpoint_best_total.pth"
    begin_with = best if ARGS.eval_only else ARGS.start_from
    if begin_with:
        if not begin_with.exists():
            sys.exit(f"There is no trained model at {begin_with}.")
        model = rfdetr.RFDETR.from_checkpoint(str(begin_with)) if hasattr(rfdetr, "RFDETR") else getattr(rfdetr, sizes[ARGS.model]).from_checkpoint(str(begin_with))
    else:
        model = getattr(rfdetr, sizes[ARGS.model])(**settings)

    keep_below_the_brim()
    if not ARGS.eval_only:
        batch = ARGS.batch or ("auto" if torch.cuda.is_available() and ARGS.device != "cpu" else 2)
        options = {
            "dataset_dir": str(ARGS.data),
            "output_dir": str(ARGS.output),
            "epochs": max(1, round(ARGS.epochs)),
            "batch_size": batch,
            "lr": ARGS.lr,
            "num_workers": ARGS.workers,
            "class_names": task["classes"],
            "tensorboard": False,
            "wandb": False,
            "progress_bar": None,
            "checkpoint_interval": max(1, round(ARGS.epochs)),
            "run_test": False,
        }
        if batch != "auto":
            options["grad_accum_steps"] = ARGS.grad_accum or max(1, round(16 / batch))
        elif ARGS.grad_accum:
            options["grad_accum_steps"] = ARGS.grad_accum
        if ARGS.resolution:
            options["resolution"] = ARGS.resolution
        if ARGS.device:
            options["device"] = ARGS.device
        if ARGS.patience:
            options.update(early_stopping=True, early_stopping_patience=ARGS.patience)
        if kind == "keypoints":
            options.update(dataset_file="roboflow", keypoint_oks_sigmas=schema.keypoint_oks_sigmas, use_ema=False)
            if task.get("flip_pairs"):
                options["keypoint_flip_pairs"] = task["flip_pairs"]
        if ARGS.resume:
            checkpoint = newest_checkpoint()
            if checkpoint is None:
                sys.exit("There is nothing to go on from.")
            options["resume"] = str(checkpoint)
        model.train(**options)
        if follower.stopped:
            say("stopped", step=int(getattr(follower, "steps", 0)))
            print("Stopped. --resume goes on from here.")
            return
        if (ARGS.output / STOP_CHECKPOINT).exists():
            (ARGS.output / STOP_CHECKPOINT).unlink()

    split = "test" if counts.get("test", 0) > 0 else "val"
    say("scoring", done=0, total=counts.get("test" if split == "test" else "valid", 0))
    scores = {}
    follower.scoring = True
    more = {"device": ARGS.device} if ARGS.device else {}
    if kind == "keypoints":
        # How far off a point may be: the same as in training, or the two scores mean different things.
        more.update(dataset_file="roboflow", keypoint_oks_sigmas=schema.keypoint_oks_sigmas)
    try:
        metrics = model.evaluate(dataset_dir=str(ARGS.data), split=split, output_dir=str(ARGS.output),
                                 batch_size=ARGS.batch or 2, num_workers=ARGS.workers, **more)
        scores = scores_of(metrics or {}, metric)
        scores["split"] = "test" if split == "test" else "validation"
    except Exception as why:   # the model is there all the same
        print(f"It could not be scored: {why}")
    if follower.curve:
        scores["best_validation_ap"] = round(max(follower.curve), 4)
    print("Scores:", json.dumps(scores))
    if not ARGS.no_onnx:
        write_onnx(model, task, scores)
    say("done", scores=[], detector=scores)


if __name__ == "__main__":
    ARGS = arguments()
    ARGS.output.mkdir(parents=True, exist_ok=True)
    main()
