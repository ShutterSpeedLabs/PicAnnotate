#!/usr/bin/env python3
"""Trains a model that says what class a whole image is, on images that PicAnnotate listed.

    python train_classes.py
    python train_classes.py --model large --epochs 20
    python train_classes.py --resume

It starts from a network that was trained on ImageNet (torchvision, BSD-3-Clause). An
image can have one class or several, as task.json beside this file says.
"""
import argparse
import json
import os
import random
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
MODELS = {"nano": "mobilenet_v3_large", "small": "efficientnet_b0", "medium": "convnext_tiny", "large": "convnext_small"}


def say(event, **values):
    if ARGS.progress:
        print("@@" + json.dumps({"event": event, **values}), flush=True)


def arguments():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--data", type=Path, default=HERE)
    parser.add_argument("--output", type=Path, default=HERE / "trained")
    parser.add_argument("--model", default="small", choices=list(MODELS))
    parser.add_argument("--epochs", type=float, default=15)
    parser.add_argument("--batch", type=int, default=0)
    parser.add_argument("--lr", type=float, default=3e-4)
    parser.add_argument("--resolution", type=int, default=0)
    parser.add_argument("--steps", type=int, default=0)
    parser.add_argument("--workers", type=int, default=-1, help="processes that read images; -1: what suits their number")
    parser.add_argument("--device", default=None)
    parser.add_argument("--start-from", type=Path, default=None)
    parser.add_argument("--no-pretrained", action="store_true", help="starts from nothing; for tests")
    parser.add_argument("--resume", action="store_true")
    parser.add_argument("--eval-only", action="store_true")
    parser.add_argument("--no-onnx", action="store_true")
    parser.add_argument("--progress", action="store_true", help=argparse.SUPPRESS)
    # The same names as train_detector.py has, so that one window serves both.
    parser.add_argument("--grad-accum", type=int, default=0, help=argparse.SUPPRESS)
    parser.add_argument("--patience", type=int, default=0)
    return parser.parse_args()


def short_numbers(torch, kind):
    """The 16-bit numbers that this card counts with in training, or None, and whether the gradients
    have to be made larger for them: float16 has none for small ones, which would become zero."""
    if kind != "cuda":
        return None, False
    try:
        able = torch.cuda.is_bf16_supported(including_emulation=False)
    except TypeError:   # older versions of PyTorch
        able = torch.cuda.is_bf16_supported()
    return (torch.bfloat16, False) if able else (torch.float16, True)


class Images:
    """The images of one part. Here and not in main(), so that other processes can have it."""

    def __init__(self, rows, change, names, folder):
        self.rows, self.change, self.names, self.folder = rows, change, names, folder

    def __len__(self):
        return len(self.rows)

    def __getitem__(self, i):
        import torch
        from PIL import Image, ImageOps

        row = self.rows[i]
        path = Path(row["image"])
        image = ImageOps.exif_transpose(Image.open(path if path.is_absolute() else self.folder / path)).convert("RGB")
        wanted = torch.zeros(len(self.names))
        for one in row["classes"]:
            wanted[self.names.index(one)] = 1.0
        return self.change(image), wanted


def readers_for(images):
    """How many processes read them. Each takes seconds to start and some memory: a few images are read sooner without."""
    return 0 if images < 1000 else max(0, min(8 if os.name != "nt" else 4, (os.cpu_count() or 2) // 2))


def main():
    import torch
    import torchvision
    from torch import nn
    from torchvision.transforms import v2

    with open(ARGS.data / "task.json", encoding="utf-8") as file:
        task = json.load(file)
    names, only_one = task["classes"], task.get("only_one", True)
    with open(ARGS.data / "images.jsonl", encoding="utf-8") as file:
        rows = [json.loads(line) for line in file if line.strip()]
    parts = {part: [row for row in rows if row["part"] == part] for part in ("train", "valid", "test")}
    if not parts["train"]:
        sys.exit("There are no images to train on.")
    parts["valid"] = parts["valid"] or parts["test"] or parts["train"]

    if ARGS.device:
        device = torch.device(ARGS.device)
    elif torch.cuda.is_available():
        device = torch.device("cuda")
    elif getattr(torch.backends, "mps", None) and torch.backends.mps.is_available():
        device = torch.device("mps")
    else:
        device = torch.device("cpu")
    gpu, memory = "", 0.0
    if device.type == "cuda":
        card = torch.cuda.get_device_properties(0)
        gpu, memory = card.name, round(card.total_memory / 2**30, 1)
    elif device.type == "mps":
        gpu = "Apple graphics"

    side = ARGS.resolution or 224
    batch = ARGS.batch or (64 if device.type == "cuda" else 16)
    say("begin", model=MODELS[ARGS.model], training=len(parts["train"]), held_out=len(parts["valid"]), gpu=gpu, gpu_gb=memory)

    torch.manual_seed(0)
    random.seed(0)
    network = getattr(torchvision.models, MODELS[ARGS.model])(weights=None if ARGS.no_pretrained or ARGS.eval_only or "PICANNOTATE_TEST_NO_WEIGHTS" in os.environ else "DEFAULT")
    head = network.classifier[-1]
    network.classifier[-1] = nn.Linear(head.in_features, len(names))
    network.to(device)
    averaging = [layer for layer in network.modules() if isinstance(layer, nn.BatchNorm2d)]

    mean, deviation = [0.485, 0.456, 0.406], [0.229, 0.224, 0.225]
    ready = [v2.ToImage(), v2.ToDtype(torch.float32, scale=True), v2.Normalize(mean, deviation)]
    # Stretched and not cut: what makes the class may lie at the edge.
    looked_at = v2.Compose([v2.Resize((side, side), antialias=True), *ready])
    varied = v2.Compose([v2.RandomResizedCrop((side, side), scale=(0.6, 1.0), ratio=(0.7, 1.4), antialias=True),
                         *([v2.RandomHorizontalFlip()] if task.get("flip", True) else []), v2.ColorJitter(0.2, 0.2, 0.1), *ready])

    workers = ARGS.workers if ARGS.workers >= 0 else readers_for(len(parts["train"]))
    readers = {}

    def loader(part, train):
        # The processes that read the images stay from epoch to epoch: starting them takes seconds.
        if (part, train) not in readers:
            readers[part, train] = torch.utils.data.DataLoader(
                Images(parts[part], varied if train else looked_at, names, ARGS.data), batch_size=batch, shuffle=train,
                num_workers=workers, persistent_workers=workers > 0, pin_memory=device.type == "cuda",
                drop_last=train and len(parts[part]) > batch)
        return readers[part, train]

    # Rare classes count more, or the model would leave them out.
    counts = torch.tensor([max(1, sum(name in row["classes"] for row in parts["train"])) for name in names], dtype=torch.float32)
    if only_one:
        weights = (counts.sum() / counts / len(names)).clamp(max=10).to(device)
        loss_of = nn.CrossEntropyLoss(weight=weights, label_smoothing=0.05)
    else:
        loss_of = nn.BCEWithLogitsLoss(pos_weight=((len(parts["train"]) - counts) / counts).clamp(1, 10).to(device))

    def measure(part):
        network.eval()
        right = torch.zeros(len(names))
        found = torch.zeros(len(names))
        wanted_all = torch.zeros(len(names))
        done = 0
        with torch.no_grad():
            for images, wanted in loader(part, False):
                scores = network(images.to(device)).float().cpu()
                said = nn.functional.one_hot(scores.argmax(1), len(names)).float() if only_one else (scores > 0).float()
                right += (said * wanted).sum(0)
                found += said.sum(0)
                wanted_all += wanted.sum(0)
                done += len(images)
                say("scoring", done=done, total=len(parts[part])) if ARGS.eval_only else None
        precision, recall = right / found.clamp(min=1), right / wanted_all.clamp(min=1)
        f1 = 2 * precision * recall / (precision + recall).clamp(min=1e-9)
        there = wanted_all > 0
        result = {"f1": round(float(f1[there].mean()), 4), "precision": round(float(precision[there].mean()), 4),
                  "recall": round(float(recall[there].mean()), 4)}
        if only_one:
            result["accuracy"] = round(float(right.sum() / wanted_all.sum().clamp(min=1)), 4)
        result["by_class"] = {name: round(float(value), 4) for name, value, seen in zip(names, f1, there) if seen}
        return result

    def settle():
        """Measures the averages inside the network anew. They are kept over hundreds of steps,
        which a small dataset does not have: the model would be right in training only."""
        if not averaging:
            return
        before = [layer.momentum for layer in averaging]
        network.eval()
        for layer in averaging:
            layer.reset_running_stats()
            layer.momentum = None   # the plain mean of what comes now
            layer.train()
        with torch.no_grad():
            for i, (images, _) in enumerate(loader("train", True)):
                if i == 24:
                    break
                network(images.to(device))
        for layer, momentum in zip(averaging, before):
            layer.momentum = momentum

    best_path, last_path = ARGS.output / "best.pt", ARGS.output / "last.pt"
    best = -1.0
    begin_epoch, step = 0, 0
    if ARGS.eval_only or ARGS.start_from:
        path = best_path if ARGS.eval_only else ARGS.start_from
        if not path.exists():
            sys.exit(f"There is no trained model at {path}.")
        kept = torch.load(path, map_location=device, weights_only=True)
        if kept["names"] == names:
            network.load_state_dict(kept["network"])
    if not ARGS.eval_only:
        # The last layer is new and knows nothing yet: it learns ten times as fast as the rest,
        # or a small dataset would be through before it had begun.
        fresh = {id(p) for p in network.classifier[-1].parameters()}
        optimizer = torch.optim.AdamW([{"params": [p for p in network.parameters() if id(p) not in fresh], "lr": ARGS.lr},
                                       {"params": list(network.classifier[-1].parameters()), "lr": ARGS.lr * 10}], weight_decay=0.02)
        each = max(1, len(loader("train", True)))
        steps = ARGS.steps or max(1, round(each * ARGS.epochs))
        warm = max(1, min(steps // 10, 200))
        schedule = torch.optim.lr_scheduler.LambdaLR(
            optimizer, lambda s: min(1.0, (s + 1) / warm) * (0.02 + 0.98 * 0.5 * (1 + __import__("math").cos(3.14159265 * min(1.0, s / steps)))))
        if ARGS.resume:
            if not last_path.exists():
                sys.exit("There is nothing to go on from.")
            kept = torch.load(last_path, map_location=device, weights_only=True)
            network.load_state_dict(kept["network"])
            optimizer.load_state_dict(kept["optimizer"])
            schedule.load_state_dict(kept["schedule"])
            step, best = kept["step"], kept["best"]
            begin_epoch = step // each
        numbers, enlarge = short_numbers(torch, device.type)
        scaler = torch.amp.GradScaler("cuda", enabled=enlarge)   # does nothing when it is not enabled
        say("training", steps=steps, step=step)
        begun = told = time.time()
        without_gain = 0
        epoch = begin_epoch

        def keep(path):
            torch.save({"network": network.state_dict(), "optimizer": optimizer.state_dict(), "schedule": schedule.state_dict(),
                        "step": step, "best": best, "names": names, "model": ARGS.model}, path)

        while step < steps:
            network.train()
            for images, wanted in loader("train", True):
                images, wanted = images.to(device), wanted.to(device)
                with torch.autocast(device.type, dtype=numbers, enabled=numbers is not None):
                    loss = loss_of(network(images), wanted.argmax(1) if only_one else wanted)
                optimizer.zero_grad(set_to_none=True)
                scaler.scale(loss).backward()
                scaler.unscale_(optimizer)
                nn.utils.clip_grad_norm_(network.parameters(), 1.0)
                scaler.step(optimizer)
                scaler.update()
                schedule.step()
                step += 1
                if time.time() - told > 1 or step == steps:
                    told = time.time()
                    say("step", step=step, steps=steps, loss=float(loss.detach()), seconds=told - begun,
                        **({"gpu_gb": round(torch.cuda.max_memory_reserved() / 2**30, 1)} if device.type == "cuda" else {}))
                if (ARGS.output / "STOP").exists():
                    keep(last_path)
                    say("saved", step=step)
                    say("stopped", step=step)
                    print("Stopped. --resume goes on from here.")
                    return
                if step >= steps:
                    break
            epoch += 1
            settle()
            result = measure("valid")
            value = result["accuracy"] if only_one else result["f1"]
            say("measured", epoch=epoch, step=step, value=value, what="accuracy" if only_one else "F1")
            print(f"epoch {epoch}: {json.dumps({k: v for k, v in result.items() if k != 'by_class'})}")
            without_gain = 0 if value > best else without_gain + 1
            if value > best:
                best = value
                keep(best_path)
            keep(last_path)
            say("saved", step=step)
            if ARGS.patience and without_gain >= ARGS.patience:
                break
        network.load_state_dict(torch.load(best_path, map_location=device, weights_only=True)["network"])

    part = "test" if parts["test"] else "valid"
    scores = measure(part)
    scores["split"] = "test" if part == "test" else "validation"
    print("Scores:", json.dumps(scores))
    if not ARGS.no_onnx:
        class WithScores(nn.Module):
            def __init__(self):
                super().__init__()
                self.network = network

            def forward(self, pixels):
                out = self.network(pixels)
                return out.softmax(1) if only_one else out.sigmoid()

        whole = WithScores().eval().to("cpu")
        # A real image: on noise the scores are far off, and all of them the same.
        sample = Images(parts["valid"], looked_at, names, ARGS.data)[0][0].unsqueeze(0)
        target = ARGS.output / "model.onnx"
        with torch.no_grad():
            try:
                torch.onnx.export(whole, sample, str(target), input_names=["input"], output_names=["scores"], opset_version=17, dynamo=False)
            except TypeError:   # before PyTorch 2.5
                torch.onnx.export(whole, sample, str(target), input_names=["input"], output_names=["scores"], opset_version=17)
        off = None
        try:
            import onnxruntime

            session = onnxruntime.InferenceSession(str(target), providers=["CPUExecutionProvider"])
            with torch.no_grad():
                off = float(abs(session.run(None, {"input": sample.numpy()})[0] - whole(sample).numpy()).max())
            print(f"The ONNX file gives the same scores as the trained model within {off:.5f}.")
        except ImportError as why:
            print(f"The ONNX file was not compared: {why}")
        with open(ARGS.output / "model.json", "w", encoding="utf-8") as file:
            json.dump({"family": "classes", "task": "classes", "name": task.get("name", "My classes"), "base": MODELS[ARGS.model], "classes": names,
                       "only_one": only_one, "width": side, "height": side, "onnx_off_by": off, "scores": scores,
                       "trained": time.strftime("%Y-%m-%dT%H:%M:%S"), "license": "BSD-3-Clause"}, file, indent=2, ensure_ascii=False)
        say("model", path=str(ARGS.output / "model.json"), off=off)
    say("done", scores=[], detector=scores)


if __name__ == "__main__":
    ARGS = arguments()
    ARGS.output.mkdir(parents=True, exist_ok=True)
    main()
