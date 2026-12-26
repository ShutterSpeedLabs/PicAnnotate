"""Gathers the models compiled into PicAnnotate.exe.

Fills a git-ignored folder (bundled-models/ by default) with every model the
build embeds, then writes bundled_models.qrc beside them. PicAnnotate.pro
compiles that resource file into the executable when it exists; without it the
app builds as before and looks for models on disk.

    python tools/bundle_models.py                 # everything
    python tools/bundle_models.py --only clip     # one group: clip, reader, detector, language, yolo, sam, local

Groups:
  clip   CLIP ViT-B/32 int8 image and text encoders and the tokenizer files,
         downloaded from Hugging Face and checked against the hashes in
         resources/ai/models.json.
  reader PP-OCRv5 mobile text finder and the Hindi and English reader with its
         letters, downloaded from Hugging Face and checked in the same way.
  detector  D-FINE S, a detector under the Apache licence, downloaded from Hugging Face
         and checked in the same way.
  language  Qwen3 0.6B, a small language model that reads the readme of a dataset, downloaded
         and checked in the same way. Too large for the executable: it goes into the folder
         beside/ and from there into models/ next to the program (tools/package/package.sh).
  yolo   Ultralytics YOLOv8 n/s/m, YOLOv8 n/s-seg and YOLO11 n/n-seg, exported
         to ONNX (opset 12, 640x640, simplified), which is what cv::dnn reads.
         Needs `pip install ultralytics`.
  sam    MobileSAM encoder (normalised 1x3x1024x1024 in, 1x256x64x64 out) and
         single-mask prompt decoder, exported with the MobileSAM package's own
         copy of SAM's ONNX wrapper. Needs torch, timm and
         `pip install git+https://github.com/ChaoningZhang/MobileSAM.git`.
  local  NanoTrack (from models/) and the PaliGemma mask encoder (.pgvq, made
         by tools/paligemma_mask_encoder.py), when --pgvq points at it.

    python tools/bundle_models.py --fetch sam2.1-tiny-encoder dfine-s --out FOLDER

downloads models of the catalogue as the program does, into a folder that it and its tests
look into when PICANNOTATE_MODELS names it.

The yolo and sam groups run PyTorch; use a separate virtual environment.
Model weights never go into git: only this script and the catalogue do.
"""
import argparse
import hashlib
import json
import shutil
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CATALOGUE = ROOT / "resources" / "ai" / "models.json"

YOLO_MODELS = ["yolov8n", "yolov8s", "yolov8m", "yolo11n",
               "yolov8n-seg", "yolov8s-seg", "yolo11n-seg"]
CLIP_MODELS = ["clip-vit-b32-image-int8", "clip-vit-b32-text-int8"]
DETECTOR_MODELS = ["dfine-s"]
LANGUAGE_MODELS = ["qwen3-0.6b"]
READER_MODELS = ["ppocrv5-text-finder", "ppocrv5-text-reader-devanagari"]

MOBILE_SAM_URL = "https://github.com/ChaoningZhang/MobileSAM/raw/master/weights/mobile_sam.pt"
MOBILE_SAM_SHA256 = "6dbb90523a35330fedd7f1d3dfc66f995213d81b29a5ca8108dbcdd4e37d6c2f"


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def git_blob_sha1_of(path):
    data = Path(path).read_bytes()
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def download(url, dest, sha256=None, blob_sha1=None, offset=None, size=None):
    """With `offset`, only the `size` bytes from there on: a small part of a large file."""
    dest = Path(dest)
    if dest.exists() and ((sha256 and sha256_of(dest) == sha256)
                          or (blob_sha1 and git_blob_sha1_of(dest) == blob_sha1)):
        print(f"  have {dest.name}")
        return
    print(f"  downloading {dest.name}")
    tmp = dest.with_suffix(dest.suffix + ".part")
    request = urllib.request.Request(url, headers={"User-Agent": "picannotate-bundle"})
    if offset is not None:
        request.add_header("Range", f"bytes={offset}-{offset + size - 1}")
    with urllib.request.urlopen(request) as response, open(tmp, "wb") as out:
        if offset is not None and response.status != 206:
            sys.exit(f"{dest.name}: the server does not send parts of files")
        shutil.copyfileobj(response, out, 1 << 20)
    if offset is not None and not sha256:
        print(f"  no hash is known for {dest.name}; it is {sha256_of(tmp)}")
    if sha256 and sha256_of(tmp) != sha256:
        tmp.unlink()
        sys.exit(f"{dest.name}: SHA-256 does not match the catalogue")
    if blob_sha1 and git_blob_sha1_of(tmp) != blob_sha1:
        tmp.unlink()
        sys.exit(f"{dest.name}: hash does not match the catalogue")
    tmp.replace(dest)


def catalogue():
    return {m["id"]: m for m in json.loads(CATALOGUE.read_text(encoding="utf-8"))["models"]}


def gather_downloads(out, title, model_ids):
    print(title)
    models = catalogue()
    for model_id in model_ids:
        spec = models[model_id]
        target = out / spec["fileName"]
        target.parent.mkdir(parents=True, exist_ok=True)
        download(spec["url"], target, sha256=spec["sha256"])
        for extra in spec.get("extraFiles", []):
            download(extra["url"], target.parent / extra["fileName"], sha256=extra.get("sha256"),
                     blob_sha1=extra.get("gitBlobSha1"), offset=extra.get("offset"), size=extra.get("bytes"))


def gather_yolo(out, work):
    print("YOLO")
    from ultralytics import YOLO   # imported here: only this group needs it
    work.mkdir(parents=True, exist_ok=True)
    for name in YOLO_MODELS:
        target = out / f"{name}.onnx"
        if target.exists():
            print(f"  have {target.name}")
            continue
        print(f"  exporting {name}")
        model = YOLO(str(work / f"{name}.pt"))
        exported = Path(model.export(format="onnx", opset=12, imgsz=640, simplify=True))
        shutil.copyfile(exported, target)


def gather_sam(out, work):
    print("MobileSAM")
    work.mkdir(parents=True, exist_ok=True)
    checkpoint = work / "mobile_sam.pt"
    download(MOBILE_SAM_URL, checkpoint, sha256=MOBILE_SAM_SHA256)

    import torch   # imported here: only this group needs them
    from mobile_sam import sam_model_registry
    from mobile_sam.utils.onnx import SamOnnxModel

    sam = sam_model_registry["vit_t"](checkpoint=str(checkpoint))
    sam.eval()

    encoder_path = out / "mobile-sam-encoder.onnx"
    if encoder_path.exists():
        print(f"  have {encoder_path.name}")
    else:
        # The app letterboxes to 1024, normalises with SAM's mean and std and
        # feeds NCHW, so the graph is the image encoder alone.
        print(f"  exporting {encoder_path.name}")

        class Encoder(torch.nn.Module):
            def __init__(self, image_encoder):
                super().__init__()
                self.image_encoder = image_encoder

            def forward(self, input_image):
                return self.image_encoder(input_image)

        with torch.no_grad():
            torch.onnx.export(Encoder(sam.image_encoder), (torch.randn(1, 3, 1024, 1024),),
                              str(encoder_path), input_names=["input_image"],
                              output_names=["image_embeddings"], opset_version=17,
                              do_constant_folding=True, dynamo=False)

    decoder_path = out / "mobile-sam-decoder.onnx"
    if decoder_path.exists():
        print(f"  have {decoder_path.name}")
    else:
        # SAM's standard prompt-decoder layout, returning the best single mask.
        print(f"  exporting {decoder_path.name}")
        model = SamOnnxModel(sam, return_single_mask=True)
        embed_size = sam.prompt_encoder.image_embedding_size
        inputs = {
            "image_embeddings": torch.randn(1, sam.prompt_encoder.embed_dim, *embed_size),
            "point_coords": torch.randint(0, 1024, (1, 5, 2), dtype=torch.float),
            "point_labels": torch.randint(0, 4, (1, 5), dtype=torch.float),
            "mask_input": torch.randn(1, 1, 4 * embed_size[0], 4 * embed_size[1]),
            "has_mask_input": torch.tensor([1], dtype=torch.float),
            "orig_im_size": torch.tensor([1500, 2250], dtype=torch.float),
        }
        with torch.no_grad():
            torch.onnx.export(model, tuple(inputs.values()), str(decoder_path),
                              input_names=list(inputs), opset_version=17,
                              output_names=["masks", "iou_predictions", "low_res_masks"],
                              dynamic_axes={"point_coords": {1: "num_points"},
                                            "point_labels": {1: "num_points"}},
                              do_constant_folding=True, dynamo=False)


def gather_local(out, pgvq):
    print("Local models")
    for path in sorted((ROOT / "models").glob("*.onnx")):
        shutil.copyfile(path, out / path.name)
        print(f"  copied {path.name}")
    if pgvq:
        shutil.copyfile(pgvq, out / "paligemma-mask-encoder.pgvq")
        print("  copied paligemma-mask-encoder.pgvq")


def not_for_everyone():
    """Files that a program given to everyone must not hold: their licences ask for more
    than a notice. The AGPL would extend to the program, and Gemma's terms bind whoever
    gets it."""
    free = ("Apache-2.0", "MIT")
    return {m["fileName"] for m in catalogue().values() if m["license"] not in free}


def write_qrc(out, public=False):
    files = sorted(p for p in out.iterdir()
                   if p.is_file() and p.suffix in (".onnx", ".pgvq", ".json", ".txt", ".yml"))
    if public:
        kept_back = not_for_everyone()
        for p in files:
            if p.name in kept_back:
                print(f"  left out: {p.name}")
        files = [p for p in files if p.name not in kept_back]
    lines = ['<!DOCTYPE RCC>', '<!-- Generated by tools/bundle_models.py. Models are stored',
             '     uncompressed so the app can hand them to OpenCV and ONNX Runtime',
             '     straight from the executable, without a copy. -->',
             '<RCC>', '    <qresource prefix="/models">']
    for p in files:
        lines.append(f'        <file compression-algorithm="none">{p.name}</file>')
    lines += ['    </qresource>', '</RCC>', '']
    (out / "bundled_models.qrc").write_text("\n".join(lines), encoding="utf-8")
    total = sum(p.stat().st_size for p in files)
    print(f"bundled_models.qrc: {len(files)} files, {total / 1e6:.1f} MB")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--out", default=str(ROOT / "bundled-models"))
    parser.add_argument("--work", default=None,
                        help="scratch folder for checkpoints (default: <out>/../bundled-models-work)")
    parser.add_argument("--only", default="clip,reader,detector,language,yolo,sam,local")
    parser.add_argument("--pgvq", default=None, help="path to paligemma-mask-encoder.pgvq")
    parser.add_argument("--public", action="store_true",
                        help="leave out models whose licences a program for everyone cannot keep (YOLO, PaliGemma's masks)")
    parser.add_argument("--fetch", nargs="+", metavar="ID", help="only download these models of the catalogue")
    args = parser.parse_args()

    if args.fetch:
        gather_downloads(Path(args.out), "Models", args.fetch)
        return
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    work = Path(args.work) if args.work else out.parent / "bundled-models-work"
    groups = set(args.only.split(",")) - ({"yolo"} if args.public else set())
    if "clip" in groups:
        gather_downloads(out, "CLIP", CLIP_MODELS)
    if "reader" in groups:
        gather_downloads(out, "Text reader", READER_MODELS)
    if "detector" in groups:
        gather_downloads(out, "Detector", DETECTOR_MODELS)
    if "language" in groups:
        gather_downloads(out / "beside", "Language model", LANGUAGE_MODELS)
    if "yolo" in groups:
        gather_yolo(out, work)
    if "sam" in groups:
        gather_sam(out, work)
    if "local" in groups:
        gather_local(out, args.pgvq)
    write_qrc(out, args.public)


if __name__ == "__main__":
    main()
