#!/usr/bin/env python3
"""Your own model as a server for PicAnnotate. Put it in place of find() below.

    python model_server.py            answers at http://localhost:9090
    python model_server.py 9000       at another port

Then in PicAnnotate: AI > Model Manager > Add a model server, and use it like any other
model: for predictions, tracks, scores and label mistakes.

It needs nothing but Python, and Pillow to read images. The protocol is that of Label
Studio's ML backends, so servers made with label-studio-ml work as well.
"""
import io
import json
import re
import sys
import urllib.request
from html import unescape
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from PIL import Image, ImageOps


def find(image, classes):
    """Say what is on `image` (a Pillow image, RGB). `classes` are the names that are wanted.

    Give a list of (class, score from 0 to 1, left, top, right, bottom) in pixels, or of
    (class, score, [(x, y), (x, y), ...]) for outlines.

    This example finds the brightest thing on the image. Your model comes here.
    """
    grey = image.convert("L")
    bar = grey.getextrema()[1] * 0.85
    box = grey.point(lambda value: 255 if value > bar else 0).getbbox()
    return [(classes[0], 0.5, *box)] if box and classes else []


def result(item, width, height):
    """As Label Studio writes it: places in percent of the image."""
    name, score, *place = item
    common = {"from_name": "label", "to_name": "image", "original_width": width, "original_height": height, "image_rotation": 0, "score": float(score)}
    if len(place) == 1:
        points = [[100 * x / width, 100 * y / height] for x, y in place[0]]
        return {**common, "type": "polygonlabels", "value": {"points": points, "polygonlabels": [name]}}
    left, top, right, bottom = place
    value = {"x": 100 * left / width, "y": 100 * top / height, "width": 100 * (right - left) / width, "height": 100 * (bottom - top) / height, "rotation": 0, "rectanglelabels": [name]}
    return {**common, "type": "rectanglelabels", "value": value}


class Handler(BaseHTTPRequestHandler):
    def answer(self, content, status=200):
        data = json.dumps(content).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        self.answer({"status": "UP", "model_class": "MyModel"})

    def do_POST(self):
        asked = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if self.path.rstrip("/").endswith("/setup"):
            self.answer({"model_version": "1"})
            return
        classes = [unescape(name) for name in re.findall(r'<Label value="([^"]*)"', asked.get("label_config") or "")]
        results = []
        try:
            for task in asked["tasks"]:
                with urllib.request.urlopen(task["data"]["image"], timeout=60) as reply:
                    # Phones store photos lying on their side, with a mark to turn them. Places are for the upright photo.
                    image = ImageOps.exif_transpose(Image.open(io.BytesIO(reply.read()))).convert("RGB")
                found = [result(item, *image.size) for item in find(image, classes)]
                results.append({"model_version": "1", "score": max((r["score"] for r in found), default=0.0), "result": found})
        except Exception as why:
            self.answer({"error": str(why)}, 500)
            return
        self.answer({"results": results})


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 9090
    print(f"The model answers at http://localhost:{port}. Ctrl+C ends it.")
    # For other computers of your network put "0.0.0.0" here. Anybody on it can ask then.
    ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()
