#!/usr/bin/env python3
"""PaliGemma mask encoder for PicAnnotate.

PaliGemma writes a segmentation mask as 16 <segNNN> tokens, produced by a small
VQ-VAE (Google big_vision, checkpoint "vae-oid.npz"). PicAnnotate runs that
encoder itself when exporting PaliGemma "segment" samples; this script turns the
checkpoint into the compact weights file it loads.

Usage (needs only numpy):

    python paligemma_mask_encoder.py convert vae-oid.npz paligemma-mask-encoder.pgvq

Get vae-oid.npz from Google's big_vision bucket:
    https://storage.googleapis.com/big_vision/paligemma/vae-oid.npz
It is part of the PaliGemma release, under the Gemma terms of use. PicAnnotate
does not ship it; download it yourself, then in PicAnnotate open AI > Model
Manager, select "PaliGemma mask encoder" and use "Locate file" on the .pgvq.

The file format ("PGVQ" v1, little-endian):
    b"PGVQ", uint32 version=1, uint32 tensor count, then per tensor:
    uint16 name length, name (UTF-8), uint8 ndim, uint32 dims[ndim],
    float32 data (C order).

The encoder, as in big_vision's pp/proj/paligemma/segmentation.py:
    input [64, 64] mask in [0, 1] -> x = 2 * (mask - 0.5)
    encoder.0, .2, .4, .6: conv stride 2, TF "SAME" padding, ReLU
    encoder.8, .9: residual blocks (conv, ReLU, conv, ReLU, conv) + identity
    encoder.10: conv stride 1, SAME, no activation -> [4, 4, D]
    nearest codebook row (squared distance) per position, row-major -> 16 codes
"""

import struct
import sys

import numpy as np

ENCODER_KEYS = (
    [f"encoder.{i}.{p}" for i in (0, 2, 4, 6) for p in ("weight", "bias")]
    + [f"encoder.{b}.net.{i}.{p}" for b in (8, 9) for i in (0, 2, 4) for p in ("weight", "bias")]
    + ["encoder.10.weight", "encoder.10.bias", "_vq_vae._embedding"]
)


def write_pgvq(tensors, path):
    with open(path, "wb") as f:
        f.write(b"PGVQ")
        f.write(struct.pack("<II", 1, len(tensors)))
        for name, array in tensors.items():
            data = np.ascontiguousarray(array, dtype="<f4")
            encoded = name.encode("utf-8")
            f.write(struct.pack("<H", len(encoded)))
            f.write(encoded)
            f.write(struct.pack("<B", data.ndim))
            f.write(struct.pack("<%dI" % data.ndim, *data.shape))
            f.write(data.tobytes())


def convert(npz_path, out_path):
    checkpoint = np.load(npz_path)
    missing = [k for k in ENCODER_KEYS if k not in checkpoint.files]
    if missing:
        sys.exit("Not a PaliGemma mask VQ-VAE checkpoint; missing: " + ", ".join(missing))
    tensors = {k: checkpoint[k] for k in ENCODER_KEYS}
    write_pgvq(tensors, out_path)
    print("Wrote %s: %d tensors, codebook %s" % (out_path, len(tensors),
                                                  tensors["_vq_vae._embedding"].shape))


# ---- reference encoder (numpy), used to check PicAnnotate's C++ port --------

def _same_pads(size, k, s):
    out = -(-size // s)
    total = max((out - 1) * s + k - size, 0)
    return out, total // 2, total - total // 2


def conv_same(x, weight, bias, stride):
    """x: [C, H, W]; weight: PyTorch OIHW; TF 'SAME' padding; cross-correlation."""
    o, i, kh, kw = weight.shape
    _, h, w = x.shape
    oh, top, bottom = _same_pads(h, kh, stride)
    ow, left, right = _same_pads(w, kw, stride)
    xp = np.pad(x, ((0, 0), (top, bottom), (left, right)))
    out = np.zeros((o, oh, ow), dtype=np.float64)
    for y in range(oh):
        for xx in range(ow):
            patch = xp[:, y * stride:y * stride + kh, xx * stride:xx * stride + kw]
            out[:, y, xx] = np.tensordot(weight, patch, axes=([1, 2, 3], [0, 1, 2]))
    return out + bias[:, None, None]


def encode(checkpoint, mask01):
    """mask01: [64, 64] floats in [0, 1]. Returns the 16 codes."""
    relu = lambda v: np.maximum(v, 0.0)
    x = (2.0 * (np.asarray(mask01, dtype=np.float64) - 0.5))[None]
    for n in (0, 2, 4, 6):
        x = relu(conv_same(x, checkpoint[f"encoder.{n}.weight"], checkpoint[f"encoder.{n}.bias"], 2))
    for b in (8, 9):
        skip = x
        p = f"encoder.{b}.net"
        x = relu(conv_same(x, checkpoint[p + ".0.weight"], checkpoint[p + ".0.bias"], 1))
        x = relu(conv_same(x, checkpoint[p + ".2.weight"], checkpoint[p + ".2.bias"], 1))
        x = conv_same(x, checkpoint[p + ".4.weight"], checkpoint[p + ".4.bias"], 1) + skip
    x = conv_same(x, checkpoint["encoder.10.weight"], checkpoint["encoder.10.bias"], 1)
    d = x.shape[0]
    flat = x.reshape(d, -1).T                      # [16, D], row-major over the 4x4 grid
    codebook = np.asarray(checkpoint["_vq_vae._embedding"], dtype=np.float64)
    dist = (flat ** 2).sum(1, keepdims=True) + (codebook ** 2).sum(1) - 2.0 * flat @ codebook.T
    return dist.argmin(axis=1).tolist()


def main(argv):
    if len(argv) == 4 and argv[1] == "convert":
        convert(argv[2], argv[3])
        return
    sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv)
