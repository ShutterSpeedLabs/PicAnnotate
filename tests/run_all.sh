#!/usr/bin/env bash
# Builds and runs all tests of PicAnnotate, on Linux and on Windows (Git Bash).
#
#   tests/run_all.sh                 everything
#   tests/run_all.sh core window     only these
#   tests/run_all.sh --no-build ...  run what was built before
#
# They run on the processor. A graphics card is tested by name only, as old drivers
# freeze the screen; PICANNOTATE_GPU_DIR is the folder with webgpu/ and cuda/ in it:
#
#   tests/run_all.sh inference-webgpu finders-webgpu drafts-webgpu       any card
#   tests/run_all.sh inference-cuda finders-cuda drafts-cuda             NVIDIA
#
# Where things are, if not in the usual places:
#   QT_DIR           Qt for this compiler, e.g. ~/Qt/6.11.0/gcc_64
#   ONNXRUNTIME_DIR  the unpacked ONNX Runtime
#   PICANNOTATE_MODELS  folders with models that are not built in, separated as in PATH: D-FINE, SAM 2.1, ...
#   PICANNOTATE_CATS    COCO's photograph 000000039769.jpg, for the tests of SAM 3
#   PICANNOTATE_FLIR the FLIR ADAS v2 dataset, for the checks on real images
#   PYTHON           a Python with numpy, pillow, torch and jinja2, for the training scripts
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT="$(dirname "$HERE")"
BUILD="${PICANNOTATE_TEST_BUILD:-$PROJECT/build/tests}"
LOGS="$BUILD/logs"
OUT="$BUILD/out"
ALL="core quality roundtrip export questions models datasets canvas window readahead drafts training inference finders remote scripts coco"

build=1
if [ "${1:-}" = "--no-build" ]; then build=0; shift; fi
wanted="${*:-$ALL}"
mkdir -p "$LOGS" "$OUT"

case "$(uname -s)" in
    MINGW*|MSYS*)
        windows=1
        QT_DIR="${QT_DIR:-/c/Qt/6.11.0/mingw_64}"
        export PATH="/c/Qt/Tools/mingw1310_64/bin:$QT_DIR/bin:/c/OpenCV/mingw64/x64/mingw/bin:$PATH"
        ONNXRUNTIME_DIR="${ONNXRUNTIME_DIR:-$(dirname "$PROJECT")/PicAnnotate-deps/onnxruntime}"
        MAKE=mingw32-make
        SUB=release/
        EXE=.exe
        native() { cygpath -m "$1"; }
        export QT_QPA_FONTDIR="${QT_QPA_FONTDIR:-C:/Windows/Fonts}"
        ;;
    *)
        windows=0
        [ -n "${QT_DIR:-}" ] && export PATH="$QT_DIR/bin:$PATH"
        ONNXRUNTIME_DIR="${ONNXRUNTIME_DIR:-/opt/onnxruntime}"
        MAKE=make
        SUB=
        EXE=
        native() { printf '%s' "$1"; }
        export LD_LIBRARY_PATH="$ONNXRUNTIME_DIR/lib:${LD_LIBRARY_PATH:-}"
        # A Mac calls it so.
        export DYLD_LIBRARY_PATH="$ONNXRUNTIME_DIR/lib:${OPENCV_DIR:+$OPENCV_DIR/lib:}${DYLD_LIBRARY_PATH:-}"
        ;;
esac
export QT_QPA_PLATFORM=offscreen
# The training tests start scripts with it.
[ -n "${PYTHON:-}" ] || for p in "$(dirname "$PROJECT")/PicAnnotate-models/venv/Scripts/python.exe" python3 python; do
    "$p" -c 'import json' 2> /dev/null && { PYTHON="$(command -v "$p")"; break; }
done
[ -n "${PYTHON:-}" ] && export PYTHON="$(native "$PYTHON")"
# qmake6 where a distribution calls it so.
QMAKE="$(command -v qmake6 || command -v qmake || true)"
jobs="${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)}"

if [ "$build" = 1 ]; then
    [ -n "$QMAKE" ] || { echo "qmake was not found: set QT_DIR to your Qt folder."; exit 2; }
    echo "Building the tests with $jobs jobs ..."
    cd "$BUILD" || exit 2
    if ! "$QMAKE" "$(native "$HERE/tests.pro")" CONFIG+=release \
            "ONNXRUNTIME_DIR=$(native "$ONNXRUNTIME_DIR")" > "$LOGS/build.log" 2>&1 \
       || ! "$MAKE" -j"$jobs" >> "$LOGS/build.log" 2>&1; then
        grep -E 'error|undefined|Error' "$LOGS/build.log" | head -30
        echo "The build failed; all of it is in $LOGS/build.log"
        exit 2
    fi
    echo "Built, with $(grep -c 'warning:' "$LOGS/build.log") warnings."
fi

# Runs one program and keeps what it says.
start() {
    local name="$1"; shift
    local program="$BUILD/$name/${SUB}test_$name$EXE"
    if [ ! -x "$program" ]; then echo "not built: $program" > "$LOGS/$name.log"; return; fi
    if [ "$windows" = 1 ] && { [ "$name" = datasets ] || [ "$name" = inference ] || [ "$name" = training ] || [ "$name" = drafts ] || [ "$name" = window ] || [ "$name" = finders ] || [ "$name" = remote ]; }; then
        # System32 has an onnxruntime.dll of its own, which would be found first. Not
        # cp -u: one of another version may be there, and newer by its date.
        cp "$ONNXRUNTIME_DIR"/lib/*.dll "$(dirname "$program")/"
    fi
    # What it wrote the last time would be found and counted.
    [ -d "$OUT/$name" ] && rm -rf "${OUT:?}/$name"
    (cd "$OUT" && "$program" "$@") > "$LOGS/$name.log" 2>&1
    echo "exit $?" >> "$LOGS/$name.log"
}

scripts() {
    local python=
    for p in "${PYTHON:-python3}" "$(dirname "$PROJECT")/PicAnnotate-models/venv/Scripts/python.exe" python3 python; do
        "$p" -c 'import numpy, PIL, torch, jinja2' 2>/dev/null && { python="$p"; break; }
    done
    if [ -z "$python" ]; then
        echo "left out: no Python with numpy, pillow, torch and jinja2 (set PYTHON)" > "$LOGS/scripts.log"
        return
    fi
    PYTHONUTF8=1 "$python" "$(native "$HERE/scripts/test_training_scripts.py")" "$(native "$OUT")" > "$LOGS/scripts.log" 2>&1
    echo "exit $?" >> "$LOGS/scripts.log"
}

# The scores of detectors, against the program that everybody compares with.
coco() {
    local python= quality="$BUILD/quality/${SUB}test_quality$EXE"
    for p in "${PYTHON:-python3}" python3 python; do
        "$p" -c 'import pycocotools' 2>/dev/null && { python="$p"; break; }
    done
    if [ -z "$python" ]; then echo "left out: no Python with pycocotools (set PYTHON)" > "$LOGS/coco.log"; return; fi
    rm -rf "${OUT:?}/coco" && mkdir -p "$OUT/coco"
    { "$quality" scores "$(native "$OUT/coco")" && "$python" "$(native "$HERE/scripts/check_scores.py")" "$(native "$OUT/coco")"; } > "$LOGS/coco.log" 2>&1
    echo "exit $?" >> "$LOGS/coco.log"
}

# The quick ones side by side; those that use every core or need others' files after.
for name in $wanted; do
    case "$name" in
        export|questions|models) start "$name" "$(native "$OUT/$name")" & ;;
        core|quality|roundtrip|datasets|canvas|readahead) start "$name" & ;;
    esac
done
wait
for name in $wanted; do
    case "$name" in
        window|drafts|training|inference|finders|remote) start "$name" ;;
        inference-webgpu|inference-cuda)
            card="${name#inference-}"
            start inference "yolo-$card" "sam-$card"; mv "$LOGS/inference.log" "$LOGS/$name.log" ;;
        finders-webgpu|finders-cuda)
            card="${name#finders-}"
            start finders "sam2-$card" "dfine-$card" "text-$card" "follow-$card" "sam3-$card"; mv "$LOGS/finders.log" "$LOGS/$name.log" ;;
        drafts-webgpu|drafts-cuda)
            start drafts "reader-${name#drafts-}"; mv "$LOGS/drafts.log" "$LOGS/$name.log" ;;
        scripts) scripts ;;
        coco) coco ;;
    esac
done

echo
total=0
bad=0
for name in $wanted; do
    log="$LOGS/$name.log"
    line="$(grep -E '[0-9]+ checks, [0-9]+ failures' "$log" 2>/dev/null | tail -1)"
    code="$(grep -E '^exit ' "$log" 2>/dev/null | tail -1)"
    # Windows goes on after some crashes of a thread that ends, and all checks may still pass.
    grep -q '^CRASH' "$log" 2>/dev/null && code="a thread crashed"
    if [ -n "$line" ] && [ "$code" = "exit 0" ]; then
        total=$((total + $(echo "$line" | grep -oE '[0-9]+' | head -1)))
        printf '  %-15s %s\n' "$name" "$line"
    elif grep -q '^left out' "$log" 2>/dev/null; then
        printf '  %-15s %s\n' "$name" "$(head -1 "$log")"
    else
        bad=$((bad + 1))
        printf '  %-15s FAILED  %s %s\n' "$name" "${line:-no result}" "$code"
        grep -E '^FAIL|^CRASH|not built|terminate|Assert|Traceback|Error' "$log" 2>/dev/null | head -8 | sed 's/^/      /'
    fi
done
echo
if [ "$bad" = 0 ]; then echo "$total checks, all right. Logs: $LOGS"; else echo "$bad of the tests failed. Logs: $LOGS"; fi
exit "$((bad > 0))"
