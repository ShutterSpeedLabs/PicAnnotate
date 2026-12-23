"""What every training script shares about a run: progress, stopping, going on
later, and keeping the model's answers so that PicAnnotate can compare them.

With --progress a script also prints lines that start with @@ and hold JSON; the
Train window in PicAnnotate reads them. A file named STOP in the output folder ends
the training after the step it is at, with everything saved; --resume goes on from
there.
"""
import json
import os
import time

STOP_FILE = "STOP"


def add_arguments(p):
    p.add_argument("--resume", action="store_true", help="go on from the last checkpoint in --output")
    p.add_argument("--save-steps", type=int, default=0,
                   help="keep a checkpoint every so many steps (default: after each epoch)")
    p.add_argument("--progress", action="store_true", help="also print progress for PicAnnotate's Train window")


class Run:
    def __init__(self, args):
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
        gpu, size = "", 0.0
        if torch.cuda.is_available():
            gpu = torch.cuda.get_device_name(0)
            size = round(torch.cuda.get_device_properties(0).total_memory / 2 ** 30, 1)
        self.say("begin", model=model, training=training, held_out=held_out, gpu=gpu, gpu_gb=size,
                 torch=torch.__version__)

    def saving(self):
        """Arguments for TrainingArguments: when checkpoints are kept."""
        if self.args.save_steps > 0:
            return dict(save_strategy="steps", save_steps=self.args.save_steps, save_total_limit=2)
        if self.args.steps < 0:
            return dict(save_strategy="epoch", save_total_limit=2)
        return dict(save_strategy="no")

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
                import torch
                used = torch.cuda.max_memory_allocated() / 2 ** 30 if torch.cuda.is_available() else 0.0
                run.say("step", step=state.global_step, steps=state.max_steps, loss=round(float(logs["loss"]), 5),
                        lr=logs.get("learning_rate"), epoch=round(state.epoch or 0.0, 3), gpu_gb=round(used, 2),
                        seconds=round(time.time() - run.started, 1))

            def on_save(self, args, state, control, **kwargs):
                run.say("saved", step=state.global_step)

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
