"""What the training scripts for chat models share: Gemma 4, Qwen, InternVL.

LoRA on the language model with the vision side left frozen, loss on the answer
only, then a score per task on the held-out images. Each script brings a Family,
which says what is different about its model.
"""
import argparse
import json
import os
import random
import re
from collections import namedtuple

import torch
from PIL import Image, ImageOps

import vlm_run
from vlm_scoring import Scores

# What an answer made of objects says. Boxes are (ymin, xmin, ymax, xmax) and points
# (y, x), from 0 to 1 of the image.
Answer = namedtuple("Answer", "boxes masks points", defaults=((), (), ()))

# With thinking off, some chat templates end a prompt with an empty thought.
EMPTY_THOUGHTS = ("<|channel>thought\n<channel|>", "<think>\n\n</think>\n\n")


class Family:
    """One family of models. The scripts fill this in."""

    model = ""          # on Hugging Face, or a folder
    folder = ""         # where the result goes, beside the script
    lr = 1e-4
    batch = 2
    template = {}       # more arguments for the chat template
    # The layers LoRA adapts, as a pattern of their full names: the language model's,
    # not those of the vision tower, which often have the same names at the end.
    layers = (r".*language_model.*\."
              r"(q_proj|k_proj|v_proj|o_proj|gate_proj|up_proj|down_proj)")

    def add_arguments(self, parser):
        """Options of this family, such as the image size."""

    def prepare(self, processor, args):
        """Sets the image size. Returns options for every call of the processor."""
        return {}

    def prepare_clips(self, processor):
        """Whatever the processor needs set for the frames of videos."""

    def parse(self, text):
        """The Answer in a text made of objects; None when it cannot be read."""
        raise NotImplementedError


def parse_args(family, description, here):
    p = argparse.ArgumentParser(description=description, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--data", default=here, help="folder with train.jsonl, val.jsonl and images/")
    p.add_argument("--model", default=family.model)
    p.add_argument("--output", default=os.path.join(here, family.folder))
    p.add_argument("--epochs", type=float, default=3)
    p.add_argument("--steps", type=int, default=-1, help="stop after this many steps: for a quick try")
    p.add_argument("--lr", type=float, default=family.lr)
    p.add_argument("--batch", type=int, default=family.batch)
    p.add_argument("--grad-accum", type=int, default=4)
    p.add_argument("--lora-r", type=int, default=16)
    p.add_argument("--qlora", action="store_true", help="load the base model in 4-bit (bitsandbytes)")
    p.add_argument("--eval-only", action="store_true", help="skip training; evaluate --output")
    p.add_argument("--eval-samples", type=int, default=200)
    p.add_argument("--eval-split", choices=["val", "test", "train"], default="val",
                   help="train finds mistakes in the labels themselves")
    p.add_argument("--clip-side", type=int, default=448,
                   help="frames of video clips are made at most this large, as a clip has many of them")
    vlm_run.add_arguments(p)
    family.add_arguments(p)
    return p.parse_args()


def read_jsonl(path):
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8") as f:
        return [json.loads(line) for line in f if line.strip()]


def load_image(data_dir, ref):
    path = ref if os.path.isabs(ref) else os.path.join(data_dir, ref)
    # Phones store photos lying on their side, with a mark to turn them. The labels are for the upright photo.
    return ImageOps.exif_transpose(Image.open(path)).convert("RGB")


Media = namedtuple("Media", "images clips rates")   # clips: lists of frames; rates: frames a second


def split_sample(data_dir, sample, clip_side=448):
    """Chat messages with placeholders, and the images and clips that belong in them."""
    media = Media([], [], [])
    messages = []
    for message in sample["messages"]:
        content = []
        for part in message["content"]:
            if part["type"] == "image":
                media.images.append(load_image(data_dir, part["image"]))
                content.append({"type": "image"})
            elif part["type"] == "video":
                frames = [load_image(data_dir, ref) for ref in part["frames"]]
                for frame in frames:
                    frame.thumbnail((clip_side, clip_side), Image.BICUBIC)
                media.clips.append(frames)
                media.rates.append(part["rate"])
                content.append({"type": "video"})
            else:
                content.append({"type": "text", "text": part["text"]})
        messages.append({"role": message["role"], "content": content})
    return messages, media


def turn_by_turn(samples):
    """A chat with several answers as one sample for each answer, with what was said before."""
    single = []
    for sample in samples:
        messages = sample["messages"]
        ends = [i + 1 for i, m in enumerate(messages) if m["role"] == "assistant"]
        for end in ends:
            single.append(sample if end == len(messages) else dict(sample, messages=messages[:end]))
    return single


def kind_of(sample):
    """What a batch can only hold one of: samples with an image, with several, with a clip."""
    parts = [part["type"] for message in sample["messages"] for part in message["content"]]
    return ("video" in parts, min(parts.count("image"), 2))


class SameKind(torch.utils.data.Sampler):
    """A new order every epoch in which each batch has samples of one kind."""

    def __init__(self, samples, batch):
        self.batch = batch
        self.kinds = {}
        for i, sample in enumerate(samples):
            self.kinds.setdefault(kind_of(sample), []).append(i)

    def __len__(self):
        return sum(-(-len(own) // self.batch) * self.batch for own in self.kinds.values())

    def __iter__(self):
        batches = []
        for own in self.kinds.values():
            order = [own[i] for i in torch.randperm(len(own)).tolist()]
            while len(order) % self.batch:   # the last one is filled up with others of its kind
                order.append(own[int(torch.randint(len(own), ()))])
            batches += [order[i:i + self.batch] for i in range(0, len(order), self.batch)]
        for i in torch.randperm(len(batches)).tolist():
            yield from batches[i]


def model_inputs(processor, texts, media, options, **more):
    """Calls the processor with the images and clips of `texts`."""
    options = dict(options)
    if any(m.images for m in media):
        options["images"] = [m.images for m in media]
    if any(m.clips for m in media):
        from transformers.video_utils import VideoMetadata
        options["videos"] = [clip for m in media for clip in m.clips]
        # The frames were chosen already; these numbers say when each was taken.
        options["video_metadata"] = [VideoMetadata(total_num_frames=len(clip), fps=rate, frames_indices=list(range(len(clip))))
                                     for m in media for clip, rate in zip(m.clips, m.rates)]
        options["do_sample_frames"] = False
        for name in ("crop_to_patches", "min_patches", "max_patches"):
            options.pop(name, None)
    return processor(text=texts, return_tensors="pt", **options, **more)


def training_texts(processor, messages, **template):
    """(prompt, prompt + answer), where the prompt is exactly what generate() gets.

    Some templates put an empty thought at the end of a prompt but leave it out of
    a finished conversation. Masking the prompt's length in that conversation would
    then hide the first words of every answer from training, and the model would be
    asked with a start it never saw.
    """
    prompt = processor.apply_chat_template(messages[:-1], tokenize=False, add_generation_prompt=True, **template)
    full = processor.apply_chat_template(messages, tokenize=False, **template)
    if full.startswith(prompt):
        return prompt, full
    for thought in EMPTY_THOUGHTS:
        plain = prompt[:-len(thought)]
        if prompt.endswith(thought) and full.startswith(plain):
            return prompt, prompt + full[len(plain):]
    raise ValueError("This model's chat template writes prompts in a way this script does not know:\n"
                     + prompt)


def make_batch(processor, samples, data_dir, template, options, clip_side=448):
    """Model inputs, with labels for the answers only."""
    texts, media, answers = [], [], []
    for sample in samples:
        messages, own = split_sample(data_dir, sample, clip_side)
        prompt, text = training_texts(processor, messages, **template)
        texts.append(text)
        media.append(own)
        answers.append(text[len(prompt):])
    batch = model_inputs(processor, texts, media, options, padding=True)
    labels = torch.full_like(batch["input_ids"], -100)
    for row, answer in enumerate(answers):
        ids = processor.tokenizer(answer, add_special_tokens=False, return_tensors="pt")["input_ids"][0]
        # Padding goes before or after the text, as the processor likes it.
        end = int(batch["attention_mask"][row].nonzero()[-1]) + 1
        if not torch.equal(batch["input_ids"][row, end - len(ids):end], ids):
            raise ValueError("The answer is not at the end of the tokens, so it cannot be told from the prompt:\n"
                             + answer[:200])
        labels[row, end - len(ids):end] = ids
    batch["labels"] = labels
    return batch


# ---- reading answers -------------------------------------------------------------

def json_items(text):
    """The JSON list in an answer, or None when it cannot be read."""
    m = re.search(r"```(?:json)?\s*(.*?)```", text, re.S) or re.search(r"(\[.*\])", text, re.S)
    if not m:
        return None
    try:
        items = json.loads(m.group(1))
    except json.JSONDecodeError:
        return None
    return [i for i in items if isinstance(i, dict)] if isinstance(items, list) else None


def numbers(values, n):
    """`n` numbers from 0 to 1000 as 0 to 1, or None."""
    ok = (isinstance(values, list) and len(values) == n
          and all(isinstance(v, (int, float)) for v in values))
    return tuple(v / 1000.0 for v in values) if ok else None


# ---- evaluation -----------------------------------------------------------------

def evaluate(family, model, processor, args, samples, options, device, answers):
    model.eval()
    scores = Scores()
    shown = {}
    for s in samples:
        messages, media = split_sample(args.data, s, args.clip_side)
        want = messages[-1]["content"][0]["text"]
        prompt, _ = training_texts(processor, messages, **family.template)
        inputs = model_inputs(processor, [prompt], [media], options).to(device)
        # Room for the whole expected answer and half as much again: a fixed
        # limit would cut the lists of crowded images short.
        expected = len(processor.tokenizer(want)["input_ids"])
        with torch.inference_mode():
            out = model.generate(**inputs, max_new_tokens=int(1.5 * expected) + 32, do_sample=False)
        # Special tokens stay in, as some models write boxes with them; what ends
        # the answer goes.
        text = processor.tokenizer.decode(out[0][inputs["input_ids"].shape[-1]:], skip_special_tokens=False)
        text = re.split(r"<\|im_end\|>|<turn\|>|<\|endoftext\|>|<eos>|<pad>", text)[0].strip()

        task = s.get("task", "")
        boxes = None
        if task.startswith(("detect", "refer", "region_text", "segment", "keypoints")):
            truth = family.parse(want) or Answer()
            answer = family.parse(text)
            readable, answer = answer is not None, answer or Answer()
            boxes = answer.boxes
            if task in ("segment", "refer_segment"):
                right = scores.add_masks(task, answer.masks, truth.masks, readable)
            elif task == "keypoints":
                right = scores.add_points(task, answer.points, truth.points, media.images[0].size, readable)
            else:
                right = scores.add_boxes(task, answer.boxes, truth.boxes, readable)
        else:
            right = scores.add_text(task, text, want)
        asked = [part["text"] for part in messages[-2]["content"] if part["type"] == "text"]
        answers.add(s, "\n".join(asked), want, text, right, boxes, len(samples))
        shown[task] = shown.get(task, 0) + 1
        if shown[task] <= 2:
            print(f"  [{task}]\n    want: {want[:120]}\n    got:  {text[:120]}")
    print(scores.report())
    return scores


# ---- training -------------------------------------------------------------------

def main(family, description, here):
    args = parse_args(family, description, here)
    from peft import LoraConfig, PeftModel, get_peft_model
    from transformers import AutoModelForImageTextToText, AutoProcessor, Trainer, TrainingArguments

    card = vlm_run.Card(four_bit=args.qlora)
    processor = AutoProcessor.from_pretrained(args.model)
    options = family.prepare(processor, args)
    if getattr(processor, "video_processor", None) is not None:
        family.prepare_clips(processor)
    # Only what this model's template knows, such as whether to think.
    family.template = {k: v for k, v in family.template.items() if k in (processor.chat_template or "")}

    quant = None
    if args.qlora:
        from transformers import BitsAndBytesConfig
        quant = BitsAndBytesConfig(load_in_4bit=True, bnb_4bit_quant_type="nf4",
                                   bnb_4bit_compute_dtype=card.dtype)
    model = AutoModelForImageTextToText.from_pretrained(
        args.model, dtype=card.dtype, quantization_config=quant, device_map=card.device_map)

    train = turn_by_turn(read_jsonl(os.path.join(args.data, "train.jsonl")))
    held_out = turn_by_turn(read_jsonl(os.path.join(args.data, args.eval_split + ".jsonl")))
    print(f"{len(train)} training and {len(held_out)} {args.eval_split} samples")
    run = vlm_run.Run(args, card)
    run.begin(args.model, len(train), len(held_out))

    if args.eval_only:
        model = PeftModel.from_pretrained(model, args.output)
    else:
        model.enable_input_require_grads()   # gradient checkpointing needs it with frozen embeddings
        model = get_peft_model(model, LoraConfig(
            r=args.lora_r, lora_alpha=2 * args.lora_r, lora_dropout=0.0,
            target_modules=family.layers, task_type="CAUSAL_LM"))
        model.print_trainable_parameters()
        mixed = len({kind_of(s) for s in train}) > 1

        class ByKind(Trainer):
            def _get_train_sampler(self, *rest):
                return SameKind(train, args.batch) if mixed else super()._get_train_sampler(*rest)

        saving, looked_at = run.watching(held_out)
        trainer = ByKind(
            model=model, train_dataset=train, eval_dataset=looked_at,
            data_collator=lambda batch: make_batch(processor, batch, args.data, family.template, options, args.clip_side),
            args=TrainingArguments(
                output_dir=args.output, num_train_epochs=args.epochs, max_steps=args.steps,
                per_device_train_batch_size=args.batch, gradient_accumulation_steps=args.grad_accum,
                learning_rate=args.lr, warmup_steps=0.03, lr_scheduler_type="cosine", weight_decay=0.0,
                **card.precision(), logging_steps=min(10, max(1, args.steps // 5)) if args.steps > 0 else 10, **saving,
                gradient_checkpointing=True, gradient_checkpointing_kwargs={"use_reentrant": False},
                remove_unused_columns=False, dataloader_pin_memory=False, report_to="none"),
            callbacks=[run.callback()])
        trainer.train(resume_from_checkpoint=run.checkpoint())
        model.save_pretrained(args.output)
        processor.save_pretrained(args.output)
        print(f"LoRA adapter saved to {args.output}")
        if not run.after_training():
            return None

    if held_out:
        # A fixed random choice: the file is in image order, so its first
        # samples would all come from a few images.
        random.Random(0).shuffle(held_out)
        held_out = held_out[:args.eval_samples]
        print(f"Scoring {len(held_out)} {args.eval_split} samples ...")
        with run.answers(args.eval_split) as answers:
            scores = evaluate(family, model, processor, args, held_out, options, card.device, answers)
        run.end(scores)
        return scores
    print(f"Nothing to score: the export has no {args.eval_split}.jsonl.")
    run.end()
    return None
