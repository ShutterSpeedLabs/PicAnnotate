"""Makes the tiny networks beside this file. They answer the same whatever they see, except
classes.onnx, which says how red, green and blue an image is. For tests only.

    python make.py      (needs onnx and numpy)
"""
import math
from pathlib import Path

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper

HERE = Path(__file__).resolve().parent


def constant_model(name, size, outputs, metadata=None, takes="input"):
    """`outputs`: name -> array. The input counts for nothing, but it is used."""
    nodes = [helper.make_node("ReduceMean", [takes], ["mean"], axes=[1, 2, 3], keepdims=0),
             helper.make_node("Constant", [], ["nothing"], value=numpy_helper.from_array(np.zeros(1, np.float32))),
             helper.make_node("Mul", ["mean", "nothing"], ["zero"])]
    infos = []
    for key, value in outputs.items():
        value = value.astype(np.float32)
        nodes += [helper.make_node("Constant", [], [key + "_c"], value=numpy_helper.from_array(value)),
                  helper.make_node("Add", [key + "_c", "zero"], [key])]
        infos.append(helper.make_tensor_value_info(key, TensorProto.FLOAT, value.shape))
    graph = helper.make_graph(nodes, name, [helper.make_tensor_value_info(takes, TensorProto.FLOAT, [1, 3, *size])], infos)
    save(graph, name, metadata)


def save(graph, name, metadata):
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 13)], producer_name="PicAnnotate tests")
    model.ir_version = 8
    for key, value in (metadata or {}).items():
        entry = model.metadata_props.add()
        entry.key, entry.value = key, value
    onnx.checker.check_model(model)
    onnx.save(model, HERE / f"{name}.onnx")


def logit(p):
    return math.log(p / (1 - p))


# RF-DETR with outlines: 4 queries, 2 classes and one place for "nothing". The first sees a
# rectangle turned by 30 degrees, the second the same once more, the third another class.
boxes = np.array([[[0.5, 0.5, 0.45, 0.6], [0.5, 0.5, 0.45, 0.59], [0.15, 0.2, 0.2, 0.2], [0.8, 0.8, 0.1, 0.1]]])
logits = np.array([[[logit(0.9), logit(0.05), 5.0], [logit(0.6), -5, 5.0], [-5, logit(0.7), 5.0], [-5, -5, 5.0]]])
masks = np.full((1, 4, 48, 64), -4.0)
ys, xs = np.mgrid[0:48, 0:64]
u, v = (xs + 0.5) / 64 * 96 - 48, (ys + 0.5) / 48 * 72 - 36
angle = math.radians(30)
along, across = u * math.cos(angle) + v * math.sin(angle), -u * math.sin(angle) + v * math.cos(angle)
masks[0, 0][(np.abs(along) < 20) & (np.abs(across) < 10)] = 4.0
masks[0, 1] = masks[0, 0]
masks[0, 2, 5:14, 4:16] = 4.0
constant_model("rfdetr_outlines", (72, 96), {"dets": boxes, "labels": logits, "masks": masks})

# RF-DETR with keypoints: class 0 has 3 points, class 1 has 2.
points = np.zeros((1, 2, 6, 8))
points[0, 0, :3, :3] = [[0.4, 0.3, 3.0], [0.5, 0.3, 3.0], [0.45, 0.6, -3.0]]
points[0, 1, 3:5, :3] = [[0.1, 0.1, 3.0], [0.2, 0.2, 3.0]]
constant_model("rfdetr_keypoints", (64, 64), {"dets": np.array([[[0.45, 0.45, 0.2, 0.4], [0.15, 0.15, 0.2, 0.2]]]),
                                               "labels": np.array([[[logit(0.9), -5, 0], [-5, logit(0.8), 0]]]), "keypoints": points})

# YOLO as Ultralytics exports it: numbers first, then places (84 for 64 x 64 pixels).
places = 84
pose = np.zeros((1, 4 + 1 + 2 * 3, places))
pose[0, :, 10] = [32, 32, 20, 30, 0.9, 30, 25, 0.9, 34, 40, 0.1]
constant_model("yolo_pose", (64, 64), {"output0": pose}, {"task": "pose", "names": "{0: 'person'}", "kpt_shape": "[2, 3]", "imgsz": "[64, 64]"})
obb = np.zeros((1, 4 + 2 + 1, places))
obb[0, :, 10] = [32, 32, 30, 10, 0.05, 0.9, math.radians(30)]
obb[0, :, 11] = [32, 33, 30, 10, 0.05, 0.7, math.radians(31)]   # the same once more
obb[0, :, 12] = [32, 47, 30, 10, 0.05, 0.6, math.radians(30)]   # beside it: their straight boxes overlap
constant_model("yolo_obb", (64, 64), {"output0": obb}, {"task": "obb", "names": "{0: 'plane', 1: 'ship'}", "imgsz": "[64, 64]"})

# D-FINE as other programs export it, and one that no reader here knows: both give a row for
# each of 300 queries, which could pass for YOLO's.
seen = np.full((1, 300, 6), -5.0)
seen[0, 7, 2] = logit(0.9)
places = np.tile(np.array([0.5, 0.5, 0.2, 0.4]), (1, 300, 1))
constant_model("detr", (None, None), {"logits": seen, "pred_boxes": places}, takes="pixel_values")
constant_model("unknown", (640, 640), {"found": np.full((1, 300, 10), 0.5)})

# Classes: how red, green and blue the image is.
graph = helper.make_graph(
    [helper.make_node("ReduceMean", ["input"], ["mean"], axes=[2, 3], keepdims=0),
     helper.make_node("Constant", [], ["much"], value=numpy_helper.from_array(np.array(4.0, np.float32))),
     helper.make_node("Mul", ["mean", "much"], ["more"]), helper.make_node("Softmax", ["more"], ["scores"], axis=1)],
    "classes", [helper.make_tensor_value_info("input", TensorProto.FLOAT, [1, 3, 32, 32])],
    [helper.make_tensor_value_info("scores", TensorProto.FLOAT, [1, 3])])
save(graph, "classes", None)
