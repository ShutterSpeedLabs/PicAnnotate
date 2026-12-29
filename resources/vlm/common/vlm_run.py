"""What every training script shares about a run: the graphics card, progress, stopping,
going on later, and keeping the model's answers so that PicAnnotate can compare them.

With --progress a script also prints lines that start with @@ and hold JSON; the
Train window in PicAnnotate reads them. A file named STOP in the output folder ends
the training after the step it is at, with everything saved; --resume goes on from
there.
"""
import json
import os
import random
import time

STOP_FILE = "STOP"


def add_arguments(p):
    p.add_argument("--resume", action="store_true", help="go on from the last checkpoint in --output")
    p.add_argument("--save-steps", type=int, default=0,
                   help="keep a checkpoint every so many steps (default: after each epoch)")
    p.add_argument("--keep-last", action="store_true",
                   help="keep the last version, and do not look for the best one on held-out samples")
    p.add_argument("--progress", action="store_true", help="also print progress for PicAnnotate's Train window")


class Card:
    """What to train on: an NVIDIA card (CUDA), an AMD one (ROCm, which PyTorch calls cuda
    too), an Intel one (xpu), an Apple chip (mps), or else the processor."""

    def __init__(self, four_bit=False):
        import torch
        self.torch = torch
        xpu, mps = getattr(torch, "xpu", None), getattr(torch.backends, "mps", None)
        if torch.cuda.is_available():
            self.kind = "cuda"
        elif xpu is not None and xpu.is_available():
            self.kind = "xpu"
        elif mps is not None and mps.is_available():
            self.kind = "mps"
        else:
            self.kind = "cpu"
            print("Warning: no graphics card that PyTorch can use was found; this will be very slow.")
        if four_bit and self.kind == "mps":
            raise SystemExit("4-bit training is not possible on Apple graphics. Leave out --qlora.")

        module = {"cuda": torch.cuda, "xpu": xpu}.get(self.kind)
        # Cards from before about 2020 know only the older kind of half precision.
        self.bf16 = self.kind == "mps" or (module is not None and module.is_bf16_supported())
        self.dtype = torch.bfloat16 if self.bf16 else torch.float16 if module else torch.float32
        self.device = self.kind
        self.device_map = {"cuda": {"": 0}, "xpu": {"": "xpu:0"}, "mps": {"": "mps"}}.get(self.kind)
        self.name, self.memory = "", 0.0
        if module is not None:
            card = module.get_device_properties(0)
            self.name, self.memory = card.name, round(card.total_memory / 2 ** 30, 1)
        elif self.kind == "mps":
            # The chip shares the computer's memory; this is what PyTorch may take of it.
            self.name = "Apple graphics"
            self.memory = round(torch.mps.recommended_max_memory() / 2 ** 30, 1)

    def precision(self):
        """Arguments for TrainingArguments: half precision, where the Trainer can do it."""
        if self.kind in ("cuda", "xpu"):
            return {"bf16": True} if self.bf16 else {"fp16": True}
        return {}

    def used(self):
        """The most memory taken so far, in GB."""
        if self.kind == "mps":
            return self.torch.mps.driver_allocated_memory() / 2 ** 30
        module = {"cuda": self.torch.cuda, "xpu": getattr(self.torch, "xpu", None)}.get(self.kind)
        return module.max_memory_allocated() / 2 ** 30 if module else 0.0


class Run:
    def __init__(self, args, card):
        self.card = card
        self.args = args
        self.output = args.output
        self.stopped = False
        self.started = time.time()
        os.makedirs(self.output, exist_ok=True)
        stop = self.stop_file()
        if os.path.exists(stop):
            os.remove(stop)

    def stop_file(self):
        return os.path.join(self.output, STOP_FILE)

    def say(self, event, **values):
        if self.args.progress:
            print("@@" + json.dumps(dict(event=event, **values), ensure_ascii=False), flush=True)

    def begin(self, model, training, held_out):
        import torch
        self.say("begin", model=model, training=training, held_out=held_out, gpu=self.card.name,
                 gpu_gb=self.card.memory, torch=torch.__version__)

    def saving(self):
        """Arguments for TrainingArguments: when checkpoints are kept."""
        if self.args.save_steps > 0:
            return dict(save_strategy="steps", save_steps=self.args.save_steps, save_total_limit=2)
        if self.args.steps < 0:
            return dict(save_strategy="epoch", save_total_limit=2)
        return dict(save_strategy="no")

    def watching(self, held_out, most=64):
        """Looks at samples that are not trained on whenever a checkpoint is kept, and ends with the
        best of them: after some epochs a model gets better at what it has seen and worse at the rest.

        Gives the arguments for TrainingArguments, and the samples for the Trainer (None: no looking)."""
        saving = self.saving()
        if saving["save_strategy"] == "no" or not held_out or getattr(self.args, "keep_last", False):
            return saving, None
        # A fixed random choice, so that the numbers can be compared with each other.
        looked_at = random.Random(1).sample(held_out, min(most, len(held_out)))
        steps = dict(eval_steps=saving["save_steps"]) if "save_steps" in saving else {}
        return dict(saving, eval_strategy=saving["save_strategy"], **steps, per_device_eval_batch_size=1,
                    prediction_loss_only=True, load_best_model_at_end=True, metric_for_best_model="eval_loss",
                    greater_is_better=False), looked_at

    def checkpoint(self):
        """Where to go on from, for Trainer.train(); None to begin afresh."""
        if not self.args.resume:
            return None
        from transformers.trainer_utils import get_last_checkpoint
        found = get_last_checkpoint(self.output)
        print(f"Going on from {found}" if found else "There is no checkpoint to go on from, so this begins afresh.")
        return found

    def callback(self):
        from transformers import TrainerCallback
        run = self

        class Reports(TrainerCallback):
            def on_train_begin(self, args, state, control, **kwargs):
                run.say("training", step=state.global_step, steps=state.max_steps)

            def on_step_end(self, args, state, control, **kwargs):
                if os.path.exists(run.stop_file()):
                    run.stopped = True
                    control.should_save = True
                    control.should_training_stop = True
                return control

            def on_log(self, args, state, control, logs=None, **kwargs):
                if not logs or "loss" not in logs:
                    return
                used = run.card.used()
                run.say("step", step=state.global_step, steps=state.max_steps, loss=round(float(logs["loss"]), 5),
                        lr=logs.get("learning_rate"), epoch=round(state.epoch or 0.0, 3), gpu_gb=round(used, 2),
                        seconds=round(time.time() - run.started, 1))

            def on_evaluate(self, args, state, control, metrics=None, **kwargs):
                loss = (metrics or {}).get("eval_loss")
                if loss is not None:
                    run.say("measured", epoch=round(state.epoch or 0.0, 2), step=state.global_step, value=round(float(loss), 5), what="loss")

            def on_save(self, args, state, control, **kwargs):
                run.say("saved", step=state.global_step)

            def on_train_end(self, args, state, control, **kwargs):
                best = state.best_model_checkpoint
                if best and args.load_best_model_at_end and not run.stopped:
                    step = int(str(best).rsplit("-", 1)[-1])
                    print(f"The best version is that of step {step}, with a loss of {state.best_metric:.4f} on samples that it was not trained on. It is the one that is kept.")
                    run.say("best", step=step, value=round(float(state.best_metric), 5))

        return Reports()

    def after_training(self):
        """Whether to go on to the scores: not when the user stopped the training."""
        if self.stopped:
            os.remove(self.stop_file())
            print("Stopped, as asked. Run the same command with --resume to go on.")
            self.say("stopped")
        return not self.stopped

    # ---- the model's answers -------------------------------------------------------

    def answers(self, split):
        return Answers(self, os.path.join(self.output, f"answers_{split}.jsonl"))

    def end(self, scores=None):
        self.say("done", scores=scores.table() if scores else [])


class Answers:
    """Writes what the model said to each sample, one JSON object a line."""

    def __init__(self, run, path):
        self.run, self.path, self.count = run, path, 0

    def __enter__(self):
        # Into another file first: an evaluation that is cut short leaves the last one.
        self.file = open(self.path + ".part", "w", encoding="utf-8")
        return self

    def add(self, sample, prompt, want, got, right, boxes=None, total=0):
        """`boxes`: [(label, (ymin, xmin, ymax, xmax))] from 0 to 1, for answers made of them."""
        row = {"task": sample.get("task", ""), "about": sample.get("about", {}),
               "prompt": prompt, "want": want, "got": got, "right": bool(right)}
        if boxes is not None:
            row["boxes"] = [{"label": label, "box": [round(float(v), 5) for v in box]} for label, box in boxes]
        self.file.write(json.dumps(row, ensure_ascii=False) + "\n")
        self.count += 1
        if self.count == total or self.count % 5 == 0:
            self.run.say("scoring", done=self.count, total=total)

    def __exit__(self, kind, value, traceback):
        self.file.close()
        if kind is None:
            os.replace(self.path + ".part", self.path)
            print(f"The model's answers are in {self.path}")
            self.run.say("answers", path=os.path.abspath(self.path))
        else:
            os.remove(self.path + ".part")
