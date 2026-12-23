"""What the two exports of SAM 3 that the app offers answer on one photograph, straight from
ONNX Runtime: the numbers that the app's own code is compared with. Run by the workflow
"Heavy models"; it needs about 8 GB of memory.

    python sam3_look.py light|full FOLDER IMAGE "cat,remote control,elephant"
"""
import json, os, resource, sys, time

import numpy as np
import onnxruntime as ort
from PIL import Image

which, folder, image, phrases = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4].split(",")
vocab = json.load(open(os.path.join(folder, "vocab.json"), encoding="utf-8"))
SIDE = 1008


def tokens(phrase):
    ids = [49406] + [vocab[word + "</w>"] for word in phrase.lower().split()] + [49407]
    pad = 32 - len(ids)
    return np.array([ids + [49407] * pad], np.int64), np.array([[1] * len(ids) + [0] * pad], np.int64)


def session(name):
    began = time.time()
    options = ort.SessionOptions()
    options.enable_cpu_mem_arena = False
    made = ort.InferenceSession(os.path.join(folder, name), options, providers=["CPUExecutionProvider"])
    print(f"-- {name}: loaded in {time.time() - began:.1f} s")
    for value in made.get_inputs():
        print("   in ", value.name, value.shape, value.type)
    for value in made.get_outputs():
        print("   out", value.name, value.shape, value.type)
    return made


def peak():
    return resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1e6


picture = Image.open(image).convert("RGB")
width, height = picture.size
pixels = np.asarray(picture.resize((SIDE, SIDE), Image.BILINEAR), np.float32) / 255
pixels = ((pixels - 0.5) / 0.5).transpose(2, 0, 1)[None]
names = {
    "light": ("vision_encoder_int4.onnx", "text_encoder_int4.onnx", "decoder_int4.onnx"),
    "full": ("vision_fp16.onnx", "text_fp16.onnx", "detector.onnx"),
}[which]
vision = session(names[0])
began = time.time()
seen = dict(zip([v.name for v in vision.get_outputs()], vision.run(None, {"pixel_values": pixels})))
print(f"   vision {time.time() - began:.1f} s, peak {peak():.1f} GB",
      {k: (v.shape, round(float(np.abs(v).mean()), 4)) for k, v in seen.items()})
del vision
text, decoder = session(names[1]), session(names[2])
sigmoid = lambda x: 1 / (1 + np.exp(-x))
for phrase in phrases:
    ids, mask = tokens(phrase)
    began = time.time()
    features = text.run(None, {"input_ids": ids, "attention_mask": mask})[0]
    middle = time.time()
    if which == "light":
        given = {"fpn_hidden_state_0": seen["fpn_hidden_state_0"], "fpn_hidden_state_1": seen["fpn_hidden_state_1"],
                 "fpn_hidden_state_2": seen["fpn_hidden_state_2"], "fpn_position_encoding_2": seen["fpn_position_encoding_2"],
                 "text_features": features, "attention_mask": mask}
    else:
        given = {"features_288": seen["features_288"], "features_144": seen["features_144"], "features_72": seen["features_72"],
                 "text_features": features, "text_mask": mask}
        wanted = {v.name: v.type for v in decoder.get_inputs()}
        given = {k: (v.astype(bool) if "bool" in wanted.get(k, "") else v) for k, v in given.items() if k in wanted}
    out = dict(zip([v.name for v in decoder.get_outputs()], decoder.run(None, given)))
    scores = sigmoid(out["pred_logits"].reshape(-1))
    presence = float(sigmoid(out["presence_logits"].reshape(-1)[0])) if "presence_logits" in out else 1.0
    print(f"== {phrase}: ids {ids[0][:6]}, text {middle - began:.2f} s, decoder {time.time() - middle:.2f} s, presence {presence:.3f}, "
          f"text features {np.abs(features).mean():.4f}, peak {peak():.1f} GB")
    masks = out["pred_masks"].reshape(-1, *out["pred_masks"].shape[-2:])
    for i in np.argsort(-scores)[:5]:
        ys, xs = np.nonzero(masks[i] > 0)
        size = masks.shape[-1]
        around = [round(float(v)) for v in (xs.min() * width / size, ys.min() * height / size, (xs.max() + 1) * width / size,
                                            (ys.max() + 1) * height / size)] if len(xs) else None
        print(f"   {scores[i]:.3f} box {np.round(out['pred_boxes'][0, i], 3)} in pixels {np.round(out['pred_boxes'][0, i] * [width, height, width, height])} "
              f"mask around {around}, {len(xs) / size / size:.4f} of the image")
