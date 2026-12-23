"""Compiles every source file for Linux on a Windows computer, without making anything.

Finds missing #includes and code that only Windows knows, before the program is built on
Ubuntu. It links and runs nothing, and takes the headers of Qt and OpenCV from the Windows
kits, so it says nothing about those two.

    pip install --target ../PicAnnotate-models/ziglang ziglang      (once, 100 MB)
    python tools/check_linux.py [file ...]

The window tests need ui_picannotate.h, so build the tests or the app first.
"""
import concurrent.futures
import glob
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))).replace("\\", "/")
SIDE = os.path.dirname(ROOT)
ZIG = os.environ.get("ZIG", SIDE + "/PicAnnotate-models/ziglang/ziglang/zig.exe")
QT = os.environ.get("QT_DIR", "C:/Qt/6.11.0/mingw_64") + "/include"
OPENCV = os.environ.get("OPENCV_MINGW_DIR", "C:/OpenCV/mingw64") + "/include"
ORT = os.environ.get("ONNXRUNTIME_DIR", SIDE + "/PicAnnotate-deps/onnxruntime-directml-1.24.4") + "/include"


def flags():
    # There may be several builds, and old ones lack what is new in the window.
    form = sorted(glob.glob(ROOT + "/build/**/ui_picannotate.h", recursive=True), key=os.path.getmtime, reverse=True)
    yield from ("c++", "-target", "x86_64-linux-gnu.2.39", "-std=c++17", "-fsyntax-only", "-w", "-fPIC")
    for name in ("QT_CORE_LIB", "QT_GUI_LIB", "QT_WIDGETS_LIB", "QT_NO_DEBUG", "HAVE_ONNXRUNTIME", "HAVE_ORT_CUDA",
                 'APP_VERSION="0"', 'TEST_PROJECT_DIR="/x"'):
        yield "-D" + name
    for folder in [ROOT, ROOT + "/tests"] + [os.path.dirname(f) for f in form[:1]]:
        yield "-I" + folder
    for folder in [QT] + [f"{QT}/{m}" for m in ("QtCore", "QtGui", "QtWidgets", "QtSvg", "QtNetwork", "QtTest")] + [OPENCV, ORT]:
        yield from ("-isystem", folder)


def check(path, options):
    done = subprocess.run([ZIG, *options, path if os.path.isabs(path) else ROOT + "/" + path], capture_output=True,
                          text=True, encoding="utf-8", errors="replace")
    # Zig complains that a mere check leaves no file behind.
    errors = [line for line in done.stderr.splitlines() if "error" in line and "failed to rename" not in line]
    if done.returncode and not errors and "failed to rename" not in done.stderr:
        errors = [done.stderr[-300:] or "the compiler ended without a word"]
    return path, errors


def main():
    with open(ROOT + "/app.pri", encoding="utf-8") as f:
        files = re.findall(r"\$\$PWD/([\w/.-]+\.cpp)", f.read()) + ["main.cpp"]
    files += [os.path.relpath(f, ROOT).replace("\\", "/") for f in glob.glob(ROOT + "/tests/*/*_main.cpp")]
    files = sys.argv[1:] or files
    bad = 0
    options = list(flags())   # once: it looks through all the builds
    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 4) // 2)) as pool:
        for path, errors in pool.map(lambda file: check(file, options), files):
            if errors:
                bad += 1
                print(f"== {path}", *errors[:6], sep="\n", flush=True)
    print(f"{len(files)} files, {bad} with errors")
    return bad > 0


if __name__ == "__main__":
    sys.exit(main())
