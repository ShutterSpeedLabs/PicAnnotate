"""Runs the training scripts for real, on miniature models, without a graphics card.

    python try_training.py DATA MODELS [name ...]

DATA is a folder that "test_training data DATA" filled. MODELS holds miniature models
from huggingface.co (tiny-Qwen3VLForConditionalGeneration and so on). For each script:
a few steps with samples of every kind, the scores, and the saved answers. For Qwen
also: stopping, going on later, and scoring again. They show that every step works,
not that anything is learnt.
"""
import json
import os
import subprocess
import sys
import time

DATA, MODELS = sys.argv[1], sys.argv[2]
TINY = {"qwen": "tiny-Qwen3VLForConditionalGeneration", "internvl": "tiny-InternVLForConditionalGeneration",
        "gemma4": "tiny-Gemma4ForConditionalGeneration", "paligemma": "tiny-paligemma", "florence2": "Florence-2-base"}
# Small images: every step of the code is the same, and it does not take hours.
SMALL = {"qwen": ["--image-tokens", "128", "--clip-side", "128"], "internvl": ["--image-tiles", "2"], "gemma4": ["--image-tokens", "70"]}
wanted = [name for name in sys.argv[3:] if not name.startswith("-")] or list(TINY)
only_stopping = "--only-stopping" in sys.argv
fails = checks = 0


def check(ok, what):
    global fails, checks
    checks += 1
    if not ok:
        fails += 1
        print("FAIL ", what, flush=True)


def run(name, *more, stop_after=0):
    folder = os.path.join(DATA, name)
    out = os.path.join(folder, "trained")
    command = [sys.executable, "-u", os.path.join(folder, f"train_{name}.py"), "--model", os.path.join(MODELS, TINY[name]),
               "--output", out, "--progress", "--batch", "2", "--grad-accum", "1", *SMALL.get(name, []), *more]
    env = dict(os.environ, HF_HUB_OFFLINE="1", PYTHONUTF8="1", TOKENIZERS_PARALLELISM="false", CUDA_VISIBLE_DEVICES="")
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8", env=env)
    import threading
    errors = []
    reader = threading.Thread(target=lambda: errors.append(process.stderr.read()))
    reader.start()
    events, text = [], []
    for line in process.stdout:
        if line.startswith("@@"):
            events.append(json.loads(line[2:]))
            if stop_after and events[-1]["event"] == "step" and events[-1]["step"] >= stop_after:
                open(os.path.join(out, "STOP"), "w").close()
                stop_after = 0
        else:
            text.append(line)
    code = process.wait()
    reader.join()
    if code:
        print("\n".join((errors[0] or "").splitlines()[-14:]), flush=True)
    return code, events, "".join(text), out


for name in [] if only_stopping else wanted:
    started = time.time()
    code, events, text, out = run(name, "--steps", "6", "--eval-samples", "12")
    kinds = [e["event"] for e in events]
    check(code == 0, f"{name}: ends well")
    check(kinds[:2] == ["begin", "training"] and kinds[-1] == "done", f"{name}: tells what it does, {sorted(set(kinds))}")
    losses = [e["loss"] for e in events if e["event"] == "step"]
    check(len(losses) >= 5 and all(0 < v < 100 for v in losses), f"{name}: losses {losses}")
    answers = os.path.join(out, "answers_val.jsonl")
    rows = [json.loads(line) for line in open(answers, encoding="utf-8")] if os.path.exists(answers) else []
    check(len(rows) >= 4 and all(r["about"]["name"] and "got" in r and "right" in r for r in rows), f"{name}: {len(rows)} answers")
    check(any("boxes" in r for r in rows if r["task"].startswith("detect")) or not any(r["task"].startswith("detect") for r in rows),
          f"{name}: boxes in the answers")
    scores = events[-1].get("scores") if events else None
    check(bool(scores) and sum(s["samples"] for s in scores) == len(rows), f"{name}: scores {scores}")
    tasks = sorted({json.loads(line)["task"] for line in open(os.path.join(DATA, name, "train.jsonl"), encoding="utf-8")})
    print(f"{name}: {time.time() - started:.0f} s, loss {losses[:1]} to {losses[-1:]}, kinds of sample: {', '.join(tasks)}", flush=True)

if "qwen" in wanted:
    # All samples once, so that clips, several images and one image are all trained on.
    code, events, text, out = run("qwen", "--epochs", "1", "--batch", "4", "--eval-samples", "0")
    check(code == 0, "qwen: every sample once")
    code, events, text, out = run("qwen", "--epochs", "3", "--save-steps", "1000", "--eval-samples", "2", stop_after=10)
    steps = [e["step"] for e in events if e["event"] == "step"]
    check(code == 0 and events[-1]["event"] == "stopped", f"qwen: stops when asked, {events[-1:]}")
    saved = [d for d in os.listdir(out) if d.startswith("checkpoint-")]
    check(bool(saved), f"qwen: a checkpoint to go on from, {saved}")
    code, events, text, out = run("qwen", "--epochs", "0.3", "--resume", "--eval-samples", "4")
    begun = [e["step"] for e in events if e["event"] == "training"]
    check(code == 0 and "Going on from" in text and begun and begun[0] >= 10, f"qwen: goes on from there, {begun}")
    code, events, text, out = run("qwen", "--eval-only", "--eval-split", "train", "--eval-samples", "6")
    check(code == 0 and os.path.exists(os.path.join(out, "answers_train.jsonl")), "qwen: scores again, on training samples")

print(f"{checks} checks, {fails} failures")
sys.exit(1 if fails else 0)
