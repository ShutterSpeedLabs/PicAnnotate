"""Makes the Python environment that trainings need, on the computer that trains.

    python make_environment.py --kind detectors --target ~/picannotate/detector-env

With --into it makes none: what is lacking goes into the environment of the Python that runs it,
PyTorch stays as it is, and a list of what was there is kept beside it. --plan only says what that
would change.

PicAnnotate starts it, after it has asked. It says how far it is in the way the training
scripts do. What it downloads comes from pypi.org and pytorch.org.
"""
import argparse
import importlib.metadata
import importlib.util
import json
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

LANGUAGE = ["transformers>=5.10.1,<6", "peft>=0.19", "accelerate>=1.0", "pillow", "numpy", "jinja2", "bitsandbytes", "sentencepiece"]
DETECTORS = ["rfdetr[train,onnx]>=1.14,<2", "onnxruntime", "pillow"]
NEEDED = {"detectors": ["torch", "torchvision", "rfdetr", "pytorch_lightning", "onnx"], "language": ["torch", "transformers", "peft", "accelerate"]}


def say(event, **values):
    print("@@" + json.dumps({"event": event, **values}), flush=True)


def driver():
    """The first number of NVIDIA's driver, such as 580, or 0 when it does not say."""
    try:
        told = subprocess.run(["nvidia-smi", "--query-gpu=driver_version", "--format=csv,noheader"], capture_output=True, text=True, timeout=60, check=False)
        return int(told.stdout.strip().split(".")[0])
    except (OSError, ValueError, subprocess.SubprocessError):
        return 0


def card():
    """Which of PyTorch's builds fits: its name, or nothing for the usual one. Ends here when none
    does, before gigabytes are fetched that cannot use the card."""
    if sys.platform == "darwin":
        return ""
    if shutil.which("nvidia-smi"):
        version = driver()
        if 0 < version < 525:
            sys.exit(f"NVIDIA's driver {version} is too old for PyTorch. Install 580 or later on that computer, restart it, and try again.")
        # CUDA 13 needs 580; every driver from 525 runs the builds for CUDA 12.
        return "cu128" if 0 < version < 580 else "cu132"
    if sys.platform == "linux":
        if shutil.which("rocminfo") or Path("/dev/kfd").exists():
            return "rocm10.2"
        return "cpu"
    return ""


def installed():
    """name -> version of everything in this Python."""
    return {d.metadata["Name"].lower().replace("_", "-"): d.version for d in importlib.metadata.distributions() if d.metadata["Name"]}


def pip(*what, **more):
    return subprocess.run([sys.executable, "-m", "pip", "--disable-pip-version-check", *what], check=False, env={**os.environ, "PYTHONUTF8": "1"}, **more)


def into(kind, plan):
    """Puts what a training of this kind lacks into this very environment."""
    have = installed()
    if pip("--version", capture_output=True).returncode:
        sys.exit("This Python has no pip. In a conda environment this helps: conda install pip")
    packages = DETECTORS if kind == "detectors" else LANGUAGE
    if sys.platform == "darwin":
        packages = [one for one in packages if one != "bitsandbytes"]
    # One for graphics cards does the same, and the two do not go together.
    if any(name.startswith("onnxruntime-") for name in have):
        packages = [one for one in packages if one != "onnxruntime"]
    lacks_torch = "torch" not in have or "torchvision" not in have
    with tempfile.TemporaryDirectory() as folder:
        # PyTorch fits the graphics card as it is: whatever else is installed must do with it.
        fixed = Path(folder) / "constraints.txt"
        fixed.write_text("".join(f"{name}=={have[name]}\n" for name in ("torch", "torchvision", "torchaudio") if name in have), encoding="utf-8")
        if plan:
            if lacks_torch:
                print("@@" + json.dumps({"torch": True, "new": ["torch", "torchvision", *packages], "changed": []}), flush=True)
                return
            done = pip("install", "--dry-run", "--quiet", "--report", str(Path(folder) / "report.json"), "-c", str(fixed), *packages)
            if done.returncode:
                sys.exit(1)     # pip has said why
            new, changed = [], []
            for one in json.loads((Path(folder) / "report.json").read_text(encoding="utf-8"))["install"]:
                name, version = one["metadata"]["name"], one["metadata"]["version"]
                before = have.get(name.lower().replace("_", "-"))
                (changed.append({"name": name, "from": before, "to": version}) if before else new.append(f"{name} {version}"))
            print("@@" + json.dumps({"torch": False, "new": new, "changed": changed}), flush=True)
            return
        before = Path(sys.prefix) / f"packages-before-picannotate-{time.strftime('%Y%m%d-%H%M%S')}.txt"
        listed = pip("list", "--format=freeze", stdout=subprocess.PIPE).stdout
        before.write_bytes(listed)
        say("kept", before=str(before))
        if lacks_torch:
            index = card()
            print("Installing PyTorch", flush=True)
            if pip("install", "--progress-bar", "off", "torch", "torchvision", *(["--index-url", f"https://download.pytorch.org/whl/{index}"] if index else [])).returncode:
                sys.exit(1)
        if pip("install", "--progress-bar", "off", "-c", str(fixed), *packages).returncode:
            sys.exit(1)
    importlib.invalidate_caches()
    missing = [name for name in NEEDED[kind] if importlib.util.find_spec(name) is None]
    if missing:
        sys.exit("Still missing: " + ", ".join(missing))
    print("Ready", flush=True)
    say("done", scores=[])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--kind", choices=list(NEEDED), required=True)
    parser.add_argument("--target", type=Path)
    parser.add_argument("--into", action="store_true", help="into the environment of the Python that runs this")
    parser.add_argument("--plan", action="store_true", help="with --into: only says what would be installed")
    parser.add_argument("--again", action="store_true", help="fetches PyTorch anew: the one that is there does not know the graphics card")
    parser.add_argument("--dry-run", action="store_true", help="makes the environment and installs nothing; for tests")
    # What PicAnnotate gives to every script that it starts.
    parser.add_argument("--data")
    parser.add_argument("--output")
    parser.add_argument("--progress", action="store_true")
    args = parser.parse_args()
    if not args.into and args.target is None:
        parser.error("--target or --into is needed")
    target = args.target.expanduser() if args.target else None
    if sys.version_info < (3, 11) and args.kind == "detectors":
        sys.exit(f"RF-DETR needs Python 3.11 or newer; this is {platform.python_version()}. Install a newer one from python.org.")

    if args.into:
        into(args.kind, args.plan)
        return

    index = card()
    say("begin", model=f"Python {platform.python_version()}", training=0, held_out=0, gpu=index)
    steps = 4
    say("training", steps=steps, step=0)
    python = target / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
    if not python.exists():
        print(f"Making {target}", flush=True)
        done = subprocess.run([sys.executable, "-m", "venv", str(target)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False)
        if done.returncode or not python.exists():
            print(done.stdout)
            sys.exit("Python could not make an environment. On Ubuntu this helps: sudo apt install python3-venv")
        # So that only this one is deleted when PicAnnotate is taken away again.
        (target / "made-by-helper.txt").write_text("PicAnnotate made this for a window on another computer.\n", encoding="utf-8")
    say("step", step=1, steps=steps, loss=0.0, seconds=0)

    def install(*what):
        print("pip install", *what, flush=True)
        if args.dry_run:
            return
        # Its lines go to the error output, where PicAnnotate shows the last one.
        subprocess.run([str(python), "-m", "pip", "install", "--disable-pip-version-check", "--progress-bar", "off", *what], stdout=sys.stderr, check=True)

    install("--upgrade", "pip")
    install(*(["--force-reinstall"] if args.again else []), "torch", "torchvision", *(["--index-url", f"https://download.pytorch.org/whl/{index}"] if index else []))
    say("step", step=2, steps=steps, loss=0.0, seconds=0)
    packages = DETECTORS if args.kind == "detectors" else LANGUAGE
    if sys.platform == "darwin":
        packages = [one for one in packages if one != "bitsandbytes"]
    install(*packages)
    if args.kind == "language" and index.startswith("cu") and not args.dry_run:
        # Makes some models quick; training works without it.
        subprocess.run([str(python), "-m", "pip", "install", "flash-linear-attention"], stdout=sys.stderr, check=False)
    say("step", step=3, steps=steps, loss=0.0, seconds=0)
    if not args.dry_run:
        check = "import importlib.util as u, sys; sys.exit(', '.join(m for m in sys.argv[1:] if u.find_spec(m) is None))"
        subprocess.run([str(python), "-c", check, *NEEDED[args.kind]], check=True)
    say("step", step=4, steps=steps, loss=0.0, seconds=0)
    print(f"Ready: {python}", flush=True)
    say("done", scores=[])


if __name__ == "__main__":
    main()
