#!/usr/bin/env bash
# Sets up an Ubuntu computer for PicAnnotate: builds the program, puts everything it
# needs into one folder that is ready to run, makes the Python environment for training,
# and checks each part. Made for a workstation with an RTX 5090; AMD and Intel cards are
# recognised too, and without a card everything runs on the processor. Ubuntu 24.04 or
# later.
#
#   bash tools/ubuntu/setup.sh              everything, asking before each large part
#   bash tools/ubuntu/setup.sh --yes        without asking
#   bash tools/ubuntu/setup.sh --sam3 models  SAM 3 too, whose licence you agree to with that
#   bash tools/ubuntu/setup.sh build app    only these steps
#
# Steps, in this order. Each one can be run again; what is there already is kept.
#   look       the system, the card and its driver
#   packages   from Ubuntu: compilers, FFmpeg, what Qt needs (asks for your password)
#   qt         Qt 6.11.0, 1.5 GB
#   opencv     OpenCV 4.14, compiled here: about 5 minutes
#   onnx       ONNX Runtime 1.32 with its parts for graphics cards, 20 MB; for NVIDIA 260 MB
#   training   Python with PyTorch for your card, about 8 GB
#   detector   a second Python environment, for training detectors: about 8 GB
#   build      PicAnnotate, with its small AI models built in (200 MB, unless they are here)
#   app        the folder that is ready to run, with an entry in the applications menu
#   models     the strong models for your card, 1.9 GB; without one the small ones, 360 MB
#   tests      the program's own tests, on the processor and on the card
#   ollama     the AI server for drafts, and a model for it
#   try        each training script for a few steps; downloads the models it tries
#
# Everything goes into ~/picannotate (or $PICANNOTATE_HOME). Nothing is installed
# elsewhere, except Ubuntu's packages, Ollama and the menu entry. At the end there is
# a report in ~/picannotate/report.txt: send that file if something went wrong.
set -u
PROJECT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
HOME_DIR="${PICANNOTATE_HOME:-$HOME/picannotate}"
LOGS="$HOME_DIR/logs"
REPORT="$HOME_DIR/report.txt"
DOWNLOADS="$HOME_DIR/downloads"
QT="$HOME_DIR/Qt/6.11.0/gcc_64"
OPENCV="$HOME_DIR/opencv"
DEPS="$HOME_DIR/deps"
ORT="$DEPS/onnxruntime"
ENV_DIR="$HOME_DIR/training-env"
DETECTOR_DIR="$HOME_DIR/detector-env"
BUILD="$HOME_DIR/build"
APP="$HOME_DIR/app"
JOBS="$(nproc)"

QT_VERSION=6.11.0
OPENCV_VERSION=4.14.0
LEAST_DRIVER=580        # of NVIDIA, for CUDA 13
ALL_STEPS="look packages qt opencv onnx training detector build app models tests ollama try"

yes=0
sam3=0
steps=()
for argument in "$@"; do
    case "$argument" in
        --yes|-y) yes=1 ;;
        --sam3) sam3=1 ;;
        -h|--help) sed -n '2,34p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) case " $ALL_STEPS " in
               *" $argument "*) steps+=("$argument") ;;
               *) echo "There is no step called $argument. The steps: $ALL_STEPS"; exit 2 ;;
           esac ;;
    esac
done
[ "${#steps[@]}" -gt 0 ] || read -r -a steps <<< "$ALL_STEPS"

if [ "$(uname -s)" != Linux ]; then echo "This script is for Ubuntu."; exit 2; fi
if [ "$(id -u)" = 0 ]; then echo "Run it as yourself, not with sudo: it asks for your password where it needs it."; exit 2; fi
mkdir -p "$LOGS" "$DOWNLOADS"

# ---- helpers ------------------------------------------------------------------------
say()   { printf '\n\033[1m%s\033[0m\n' "$*"; }
note()  { printf '  %s\n' "$*"; echo "  $*" >> "$REPORT"; }
good()  { printf '  \033[32mok\033[0m    %s\n' "$*"; echo "  ok    $*" >> "$REPORT"; }
bad()   { printf '  \033[31mfailed\033[0m %s\n' "$*"; echo "  FAILED $*" >> "$REPORT"; failures=$((failures + 1)); }
failures=0
ask() {   # ask "question": true for yes
    [ "$yes" = 1 ] && return 0
    [ -t 0 ] || return 1
    local answer
    read -r -p "  $1 [Y/n] " answer
    case "$answer" in n|N|no|No|NO) return 1 ;; *) return 0 ;; esac
}
# log NAME COMMAND...: runs it with its output in a file, and shows the end of that when it fails
log() {
    local file="$LOGS/$1.log"; shift
    echo "\$ $*" >> "$file"
    if "$@" >> "$file" 2>&1; then return 0; fi
    echo "  The last lines of $file:"
    tail -n 25 "$file" | sed 's/^/    /' | tee -a "$REPORT"
    return 1
}
fetch() {   # fetch URL FILE [SHA256]
    if [ -s "$2" ] && { [ -z "${3:-}" ] || echo "$3  $2" | sha256sum -c --status; }; then return 0; fi
    echo "  downloading $(basename "$2") ..."
    # A busy server says "too many requests" and means it for a minute or two.
    curl -fL --retry 8 --retry-delay 20 --retry-connrefused --progress-bar -o "$2.part" "$1" || return 1
    if [ -n "${3:-}" ] && ! echo "$3  $2.part" | sha256sum -c --status; then
        echo "  $(basename "$2") is not the file that was expected (its checksum differs)."
        rm -f "$2.part"
        return 1
    fi
    mv "$2.part" "$2"
}
driver_major() { nvidia-smi --query-gpu=driver_version --format=csv,noheader 2>/dev/null | head -1 | cut -d. -f1; }
# Whose card the computer has: nvidia, amd, intel or none. The strongest counts.
# PICANNOTATE_PRETEND_CARD=nvidia goes through all of its steps on a computer without
# one, as GitHub does to test this script.
maker() {
    if [ -n "${PICANNOTATE_PRETEND_CARD:-}" ]; then echo "$PICANNOTATE_PRETEND_CARD"; return; fi
    if [ -n "$(driver_major)" ]; then echo nvidia; return; fi
    local vendors
    vendors="$(cat /sys/class/drm/card*/device/vendor 2> /dev/null)"
    case "$vendors" in
        *0x1002*) echo amd ;;
        *0x8086*) echo intel ;;
        *) echo none ;;
    esac
}
has_nvidia() { [ "$(maker)" = nvidia ]; }

# ---- the steps ------------------------------------------------------------------------
step_look() {
    . /etc/os-release
    note "$PRETTY_NAME, kernel $(uname -r), $(nproc) cores, $(free -g | awk '/^Mem:/{print $2}') GB of memory"
    note "$(df -h --output=avail "$HOME_DIR" | tail -1 | tr -d ' ') free for $HOME_DIR"
    local free_gb
    free_gb="$(df -BG --output=avail "$HOME_DIR" | tail -1 | tr -dc 0-9)"
    [ "$free_gb" -ge 40 ] && good "there is room" || bad "only $free_gb GB are free; 40 are needed, and more for large models"
    if [ "${VERSION_ID%%.*}" -lt 24 ] 2>/dev/null; then bad "Ubuntu 24.04 or later is needed"; fi
    if ! has_nvidia; then
        if grep -qs 0x10de /sys/class/drm/card*/device/vendor; then
            bad "the NVIDIA driver does not answer. Install it with:  sudo ubuntu-drivers install  and restart the computer"
            return 1
        fi
        case "$(maker)" in
            amd) good "an AMD card: models run on it through Vulkan, training through ROCm"
                 groups | grep -qw render || note "for training, allow yourself to use the card:  sudo usermod -aG render,video $USER  and log in again" ;;
            intel) good "Intel graphics: models run on it through Vulkan, training through XPU" ;;
            *) note "no graphics card was found: everything runs on the processor, and training is far too slow" ;;
        esac
        return 0
    fi
    nvidia-smi --query-gpu=name,memory.total,driver_version --format=csv,noheader | while read -r line; do note "$line"; done
    if [ "$(driver_major)" -ge "$LEAST_DRIVER" ]; then
        good "the driver is new enough for CUDA 13"
    else
        bad "driver $(driver_major) is too old: CUDA 13 needs $LEAST_DRIVER or later. Run  sudo ubuntu-drivers install  and restart"
        return 1
    fi
}

step_packages() {
    local list="build-essential cmake ninja-build pkg-config curl ca-certificates git python3 python3-venv python3-pip
        libavcodec-dev libavformat-dev libavutil-dev libswscale-dev libjpeg-dev libpng-dev
        libgl1-mesa-dev libegl1-mesa-dev libfontconfig1 libfreetype6 libdbus-1-3 libglib2.0-0t64 libxkbcommon0
        libxkbcommon-x11-0 libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 libxcb-randr0 libxcb-render-util0
        libxcb-shape0 libxcb-shm0 libxcb-sync1 libxcb-util1 libxcb-xfixes0 libxcb-xinerama0 libxcb-xkb1 libx11-xcb1
        libsm6 libice6 fonts-noto-core libvulkan1 mesa-vulkan-drivers libpulse0"
    # What PyTorch needs for Intel's cards.
    [ "$(maker)" = intel ] && list="$list libze1 libze-intel-gpu1 intel-opencl-icd"
    local wanted=() missing=() package
    for package in $list; do
        dpkg -s "$package" > /dev/null 2>&1 || missing+=("$package")
    done
    if [ "${#missing[@]}" = 0 ]; then good "all packages are there"; return 0; fi
    echo "  Missing: ${missing[*]}"
    ask "Install them with apt? (asks for your password)" || { bad "packages are missing"; return 1; }
    sudo apt-get update || true
    # Names differ a little between Ubuntu versions: what does not exist is left out and named.
    for package in "${missing[@]}"; do
        if apt-cache show "$package" > /dev/null 2>&1; then wanted+=("$package"); else note "Ubuntu has no package $package here; going on without it"; fi
    done
    sudo apt-get install -y "${wanted[@]}" && good "packages installed" || { bad "apt could not install the packages"; return 1; }
}

# Qt's part for TIFF was made with the library of Ubuntu 22.04. Newer ones bring the next version,
# which has everything that it uses; only the name differs.
older_tiff() {
    local part="$QT/plugins/imageformats/libqtiff.so" now
    [ -f "$part" ] && ldd "$part" | grep -q 'libtiff.so.5 => not found' || return 0
    now="$(ldconfig -p | awk '/libtiff\.so\.6 .*x86-64/{print $NF; exit}')"
    [ -n "$now" ] && ln -sf "$now" "$QT/lib/libtiff.so.5"
    ldd "$part" | grep 'not found' && bad "TIFF images cannot be read: Qt's part for them lacks a library" || good "TIFF images, with the library of this Ubuntu"
    return 0
}

step_qt() {
    # With the part for sound, which older runs of this script did not fetch.
    if { [ -x "$QT/bin/qmake6" ] || [ -x "$QT/bin/qmake" ]; } && [ -d "$QT/include/QtMultimedia" ] && [ -f "$QT/plugins/imageformats/libqwebp.so" ]; then good "Qt $QT_VERSION is there"; older_tiff; return 0; fi
    ask "Download Qt $QT_VERSION from download.qt.io (1.5 GB unpacked)?" || { bad "Qt is missing"; return 1; }
    [ -x "$HOME_DIR/tools-env/bin/python" ] || log qt python3 -m venv "$HOME_DIR/tools-env" || return 1
    log qt "$HOME_DIR/tools-env/bin/pip" install --upgrade pip aqtinstall || return 1
    log qt "$HOME_DIR/tools-env/bin/python" -m aqt install-qt linux desktop "$QT_VERSION" linux_gcc_64 -m qtmultimedia qtimageformats -O "$HOME_DIR/Qt" \
        && good "Qt $QT_VERSION" || { bad "Qt could not be installed"; return 1; }
    older_tiff
}

step_opencv() {
    if [ -f "$OPENCV/lib/pkgconfig/opencv4.pc" ]; then good "OpenCV is there"; return 0; fi
    ask "Download and compile OpenCV $OPENCV_VERSION (90 MB, about 5 minutes)?" || { bad "OpenCV is missing"; return 1; }
    local archive="$DOWNLOADS/opencv-$OPENCV_VERSION.tar.gz" source="$BUILD/opencv-$OPENCV_VERSION"
    fetch "https://github.com/opencv/opencv/archive/refs/tags/$OPENCV_VERSION.tar.gz" "$archive" || { bad "OpenCV could not be downloaded"; return 1; }
    mkdir -p "$BUILD"
    [ -d "$source" ] || log opencv tar -xzf "$archive" -C "$BUILD" || return 1
    log opencv cmake -S "$source" -B "$source/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$OPENCV" \
        -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_LIST=core,imgproc,imgcodecs,video,videoio,dnn,calib3d,features2d,flann \
        -DOPENCV_GENERATE_PKGCONFIG=ON -DWITH_FFMPEG=ON -DWITH_GTK=OFF -DWITH_QT=OFF -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF \
        -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF -DBUILD_JAVA=OFF -DBUILD_opencv_python3=OFF \
        -DCMAKE_INSTALL_RPATH='$ORIGIN' || { bad "OpenCV could not be configured"; return 1; }
    grep -qE 'FFMPEG: +YES' "$LOGS/opencv.log" || note "OpenCV was made without FFmpeg, so many videos will not open. See $LOGS/opencv.log"
    log opencv cmake --build "$source/build" -j "$JOBS" && log opencv cmake --install "$source/build" \
        && good "OpenCV $OPENCV_VERSION" || { bad "OpenCV could not be compiled"; return 1; }
}

step_onnx() {
    local options=() size=20
    has_nvidia && { options=(--cuda); size=260; }
    if [ -d "$ORT/include" ] && [ -d "$DEPS/gpu/webgpu" ] && { ! has_nvidia || [ -d "$DEPS/gpu/cuda" ]; }; then
        good "ONNX Runtime is there"
        return 0
    fi
    ask "Download ONNX Runtime with its parts for your card ($size MB, github.com and pypi.org)?" || { bad "ONNX Runtime is missing"; return 1; }
    log onnx python3 "$PROJECT/tools/get_runtime.py" --to "$DEPS" --downloads "$DOWNLOADS" "${options[@]}" \
        && good "ONNX Runtime" || { bad "ONNX Runtime could not be fetched"; return 1; }
}

step_training() {
    local python="$ENV_DIR/bin/python" index
    # AMD's ROCm and Intel's XPU come with these packages; only the kernel's driver is needed.
    case "$(maker)" in
        nvidia) index=cu132 ;;
        amd) index=rocm10.2 ;;
        intel) index=xpu ;;
        *) index=cpu ;;
    esac
    if ! "$python" -c 'import torch, transformers, peft' 2> /dev/null; then
        ask "Make the training environment with PyTorch for your card ($index, up to 8 GB)?" || { bad "the training environment is missing"; return 1; }
        [ -x "$python" ] || log training python3 -m venv "$ENV_DIR" || { bad "Python could not make an environment"; return 1; }
        echo "  installing PyTorch; this takes a while ..."
        log training "$ENV_DIR/bin/pip" install --upgrade pip || return 1
        log training "$ENV_DIR/bin/pip" install torch torchvision --index-url "https://download.pytorch.org/whl/$index" || { bad "PyTorch could not be installed"; return 1; }
        log training "$ENV_DIR/bin/pip" install 'transformers>=5.10.1,<6' 'peft>=0.19' 'accelerate>=1.0' pillow numpy jinja2 bitsandbytes \
            sentencepiece || { bad "the training packages could not be installed"; return 1; }
        # Makes Qwen3.5 and later quick. Training works without it. For NVIDIA only.
        if [ "$index" = cu132 ]; then
            log training "$ENV_DIR/bin/pip" install flash-linear-attention || note "flash-linear-attention could not be installed: Qwen3.5 and later will train slowly"
        fi
    fi
    PYTHONPATH="$PROJECT/resources/vlm/common" "$python" - > "$LOGS/training-card.log" 2>&1 <<'PYTHON'
import torch, transformers
import vlm_run
print(f"PyTorch {torch.__version__}, transformers {transformers.__version__}")
card = vlm_run.Card()
if card.kind != "cpu":
    x = torch.randn(4096, 4096, device=card.device, dtype=card.dtype)
    print(f"{card.name}: {card.memory:.0f} GB, {card.dtype}, calculates: {bool(torch.isfinite((x @ x).float().sum()))}")
PYTHON
    while read -r line; do note "$line"; done < "$LOGS/training-card.log"
    if grep -q 'calculates: True' "$LOGS/training-card.log"; then
        good "the training environment uses the card"
    elif [ "$(maker)" = none ]; then
        note "PyTorch works, on the processor"
    else
        bad "PyTorch cannot use the card"
        return 1
    fi
}

# RF-DETR asks for other versions of some packages than the language models do.
step_detector() {
    local python="$DETECTOR_DIR/bin/python" index
    case "$(maker)" in
        nvidia) index=cu132 ;;
        amd) index=rocm10.2 ;;
        intel) index=xpu ;;
        *) index=cpu ;;
    esac
    if ! "$python" -c 'import rfdetr, onnxruntime' 2> /dev/null; then
        ask "Make the environment for training detectors with RF-DETR ($index, up to 8 GB)?" || { note "training detectors is left out"; return 0; }
        [ -x "$python" ] || log detector python3 -m venv "$DETECTOR_DIR" || { bad "Python could not make an environment"; return 1; }
        echo "  installing PyTorch and RF-DETR; this takes a while ..."
        log detector "$DETECTOR_DIR/bin/pip" install --upgrade pip || return 1
        log detector "$DETECTOR_DIR/bin/pip" install torch torchvision --index-url "https://download.pytorch.org/whl/$index" || { bad "PyTorch could not be installed"; return 1; }
        log detector "$DETECTOR_DIR/bin/pip" install -r "$PROJECT/resources/detector/requirements.txt" || { bad "RF-DETR could not be installed"; return 1; }
    fi
    if "$python" -c 'import torch, rfdetr; from importlib.metadata import version; print("RF-DETR", version("rfdetr"), "with PyTorch", torch.__version__, "- card:", torch.cuda.is_available())' \
            > "$LOGS/detector-card.log" 2>> "$LOGS/detector.log"; then
        good "$(tail -1 "$LOGS/detector-card.log")"
    else
        bad "RF-DETR does not start"
        return 1
    fi
}

step_build() {
    local qmake="$QT/bin/qmake6"
    [ -x "$qmake" ] || qmake="$QT/bin/qmake"
    [ -x "$qmake" ] || { bad "Qt is missing: run the step qt"; return 1; }
    if ! ls "$PROJECT"/bundled-models/*.onnx > /dev/null 2>&1; then
        # Or that folder is copied from another computer before.
        if ask "Download the small AI models that are built into the program (200 MB from Hugging Face)?"; then
            log models python3 "$PROJECT/tools/bundle_models.py" --public --only clip,reader,detector,local \
                && good "AI models: $(tail -1 "$LOGS/models.log")" || bad "the AI models could not be downloaded"
        else
            note "no AI models are built in"
        fi
    fi
    mkdir -p "$BUILD/app"
    cd "$BUILD/app" || return 1
    export PKG_CONFIG_PATH="$OPENCV/lib/pkgconfig"
    # After the libraries' own folders, so that the program also starts from here.
    log build "$qmake" "$PROJECT/PicAnnotate.pro" CONFIG+=release "ONNXRUNTIME_DIR=$ORT" \
        "ONNXRUNTIME_WEBGPU_DIR=$DEPS/gpu/webgpu" "ONNXRUNTIME_CUDA_DIR=$DEPS/gpu/cuda" \
        "QMAKE_RPATHDIR=$OPENCV/lib $ORT/lib" || { bad "qmake failed"; return 1; }
    grep -q 'Graphics part webgpu from' "$LOGS/build.log" && good "its part for graphics cards is there" || bad "the part for graphics cards was not found"
    log build make -j "$JOBS" && good "PicAnnotate is built" || { bad "PicAnnotate could not be compiled"; return 1; }
}

# Copies a program's libraries that are not Ubuntu's own into app/lib.
collect() {
    local file library
    for file in "$@"; do
        LD_LIBRARY_PATH="$APP/lib:$QT/lib:$OPENCV/lib:$ORT/lib" ldd "$file" 2> /dev/null | awk '$2 == "=>" && $3 ~ /^\// {print $3}' \
        | while read -r library; do
            case "$library" in
                "$QT"/*|"$OPENCV"/*|"$ORT"/*) [ -e "$APP/lib/$(basename "$library")" ] || cp -L "$library" "$APP/lib/" ;;
            esac
        done
    done
}

step_app() {
    [ -x "$BUILD/app/PicAnnotate" ] || { bad "PicAnnotate is not built yet: run the step build"; return 1; }
    rm -rf "$APP.new"
    local kept="$APP"
    APP="$APP.new"
    mkdir -p "$APP/lib" "$APP/plugins"
    cp "$BUILD/app/PicAnnotate" "$APP/"
    cp -R "$BUILD/app/models" "$APP/" 2> /dev/null || true
    local group
    for group in platforms platforminputcontexts xcbglintegrations imageformats iconengines styles platformthemes tls multimedia \
                 wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client; do
        [ -d "$QT/plugins/$group" ] && cp -R "$QT/plugins/$group" "$APP/plugins/"
    done
    rm -f "$APP"/plugins/multimedia/*gstreamer*    # its other way needs GStreamer; FFmpeg is there
    cp -L "$ORT"/lib/libonnxruntime.so.1 "$APP/lib/"
    cp -R "$BUILD/app/gpu" "$APP/"
    # Twice: the libraries that were copied need others.
    collect "$APP/PicAnnotate" "$APP"/plugins/*/*.so
    collect "$APP"/lib/*.so*
    printf '[Paths]\nPrefix=.\nLibraries=lib\nPlugins=plugins\n' > "$APP/qt.conf"
    local lacking
    if [ -d "$APP/gpu/cuda" ]; then
        # The CUDA libraries that ONNX Runtime needs came with PyTorch. Links, not copies:
        # they are 2 GB. The program loads what lies beside its CUDA part.
        local packages count=0 library
        packages="$(echo "$ENV_DIR"/lib/python3*/site-packages/nvidia)"
        if [ -d "$packages" ]; then
            while read -r library; do
                [ -e "$APP/gpu/cuda/$(basename "$library")" ] || cp -lL "$library" "$APP/gpu/cuda/" 2> /dev/null || cp -L "$library" "$APP/gpu/cuda/"
                count=$((count + 1))
            done < <(find "$packages" \( -name 'libcudart.so.*' -o -name 'libcublas*.so.*' -o -name 'libcufft.so.*' -o -name 'libcudnn*.so.*' \
                                         -o -name 'libnvJitLink.so.*' -o -name 'libnvrtc*.so.*' \) \( -type f -o -type l \))
        fi
        lacking="$(LD_LIBRARY_PATH="$APP/gpu/cuda:$APP/lib" ldd "$APP/gpu/cuda/libonnxruntime_providers_cuda.so" | awk '/not found/{print $1}' | sort -u | tr '\n' ' ')"
        local driver=
        case "$lacking" in *libcuda.so.1*) driver=missing; lacking="${lacking/libcuda.so.1 /}" ;; esac
        if [ -n "$lacking" ]; then
            # Without PyTorch they come from NVIDIA's own packages.
            note "NVIDIA's CUDA libraries are not there yet; fetching them (1 GB) ..."
            if log cuda python3 "$PROJECT/tools/get_runtime.py" --to "$DEPS" --only-cuda --nvidia; then
                cp -l "$DEPS"/gpu/cuda/* "$APP/gpu/cuda/" 2> /dev/null || cp -n "$DEPS"/gpu/cuda/* "$APP/gpu/cuda/"
                count="$(find "$APP/gpu/cuda" -name 'lib*.so*' | wc -l)"
                lacking="$(LD_LIBRARY_PATH="$APP/gpu/cuda:$APP/lib" ldd "$APP/gpu/cuda/libonnxruntime_providers_cuda.so" | awk '/not found/{print $1}' | grep -v libcuda.so.1 | sort -u | tr '\n' ' ')"
            fi
        fi
        if [ -n "$lacking" ]; then bad "the CUDA part lacks $lacking: models will use the card through Vulkan instead"
        elif [ -n "$driver" ]; then bad "NVIDIA's driver is missing (libcuda.so.1). Install it with:  sudo ubuntu-drivers install  and restart"
        else good "$count CUDA libraries are beside the program"; fi
    fi
    lacking="$(ldd "$APP/PicAnnotate" "$APP/plugins/platforms/libqxcb.so" | awk '/not found/{print $1}' | sort -u | tr '\n' ' ')"
    [ -z "$lacking" ] || { bad "missing libraries: $lacking"; APP="$kept"; return 1; }
    if QT_QPA_PLATFORM=offscreen timeout 60 "$APP/PicAnnotate" --version > "$LOGS/app.log" 2>&1; then
        good "it starts: $(grep '^PicAnnotate' "$LOGS/app.log")"
        # As the program does it itself the first time: the processor's results against the card's.
        local part answer
        for part in cuda webgpu; do
            [ -d "$APP/gpu/$part" ] || continue
            answer="$(timeout 180 "$APP/PicAnnotate" --try-gpu "$part" 2>> "$LOGS/app.log" | grep '"works"' | tail -1)"
            case "$answer" in
                *'"works":true'*) good "models run on the card through $part: $answer" ;;
                *) if [ "$(maker)" = none ]; then note "$part: no card"; else bad "models do not run on the card through $part: ${answer:-no answer}"; fi ;;
            esac
        done
    else
        bad "it does not start; see $LOGS/app.log"
        tail -5 "$LOGS/app.log" | sed 's/^/    /' | tee -a "$REPORT"
        APP="$kept"
        return 1
    fi
    rm -rf "$kept"
    mv "$APP" "$kept"
    APP="$kept"

    mkdir -p "$HOME/.local/share/applications" "$HOME/.local/share/icons/hicolor/scalable/apps"
    cp "$PROJECT/resources/brand/picannotate.svg" "$HOME/.local/share/icons/hicolor/scalable/apps/picannotate.svg"
    cat > "$HOME/.local/share/applications/picannotate.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=PicAnnotate
Comment=Annotate images and videos for training
Exec="$APP/PicAnnotate"
Icon=picannotate
Categories=Graphics;Science;
StartupWMClass=PicAnnotate
DESKTOP
    good "ready to run: $APP/PicAnnotate, also in the applications menu"
}

step_models() {
    [ -x "$APP/PicAnnotate" ] || { bad "run the step app first"; return 1; }
    local size=0.5 models=(dfine-s sam2.1-tiny-encoder grounding-dino-tiny-int8 edgetam-video)
    [ "$(maker)" = none ] || { size=2.2; models=(dfine-x sam2.1-large-encoder grounding-dino-tiny edgetam-video sam2.1-tiny-video); }
    ask "Download $size GB of models: a detector (D-FINE), outlines and following in videos (SAM 2.1, EdgeTAM) and finding by text (Grounding DINO)?" \
        || { note "the strong models were not downloaded; AI > Model Manager has them too"; return 0; }
    echo "  downloading $size GB from Hugging Face ..."
    if log get-models env QT_QPA_PLATFORM=offscreen "$APP/PicAnnotate" --get-model "${models[@]}"; then
        good "ready and in use: ${models[*]}"
    else
        bad "not all models could be downloaded"
    fi
    [ "$(maker)" = none ] && return 0
    # Never by --yes: this one has a licence that somebody has to agree to.
    if [ "$sam3" = 0 ] && [ -t 0 ] && [ "$yes" = 0 ]; then
        echo
        echo "  SAM 3 finds by text, outlines and follows better than those (3.7 GB). It is under Meta's own"
        echo "  SAM License: free, also for products, but not for military, weapons, nuclear or espionage use."
        echo "  https://github.com/facebookresearch/sam3/blob/main/LICENSE"
        local answer
        read -r -p "  Type yes to agree to it and download SAM 3, or press Enter to leave it out: " answer
        [ "$answer" = yes ] && sam3=1
    fi
    if [ "$sam3" = 1 ]; then
        echo "  downloading SAM 3 ..."
        if log get-models env QT_QPA_PLATFORM=offscreen "$APP/PicAnnotate" --get-model sam3 sam3-encoder sam3-video; then
            good "ready and in use: SAM 3"
        else
            bad "SAM 3 could not be downloaded"
        fi
    else
        note "SAM 3 was left out; bash tools/ubuntu/setup.sh --sam3 models adds it"
    fi
}

step_tests() {
    export QT_DIR="$QT" ONNXRUNTIME_DIR="$ORT" PYTHON="$ENV_DIR/bin/python" PKG_CONFIG_PATH="$OPENCV/lib/pkgconfig"
    # Training detectors and classes of images needs packages that the other environment lacks.
    if [ -x "$DETECTOR_DIR/bin/python" ]; then export PICANNOTATE_DETECTOR_PYTHON="$DETECTOR_DIR/bin/python"; fi
    export PICANNOTATE_TEST_BUILD="$BUILD/tests" JOBS
    export PICANNOTATE_MODELS="${XDG_DATA_HOME:-$HOME/.local/share}/ShutterSpeedLabs/PicAnnotate/models"
    # MobileSAM is exported with PyTorch on another computer; SAM 2.1 takes its place here.
    [ -e "$PROJECT/bundled-models/mobile-sam-encoder.onnx" ] || export PICANNOTATE_TEST_FEW_MODELS=1
    export LD_LIBRARY_PATH="$APP/lib:$OPENCV/lib:$ORT/lib:$QT/lib"
    # SAM 3 is tried on a photograph of two cats that half the world tests with.
    if [ -d "$PICANNOTATE_MODELS/sam3" ] && fetch http://images.cocodataset.org/val2017/000000039769.jpg "$DOWNLOADS/cats.jpg"; then
        export PICANNOTATE_CATS="$DOWNLOADS/cats.jpg"
    fi
    echo "  compiling and running the tests; about 10 minutes ..."
    if bash "$PROJECT/tests/run_all.sh" > "$LOGS/tests.log" 2>&1; then good "$(tail -1 "$LOGS/tests.log")"
    else bad "some of the tests"; tail -30 "$LOGS/tests.log" | sed 's/^/    /' | tee -a "$REPORT"; fi
    local card names
    export PICANNOTATE_GPU_DIR="$APP/gpu"
    for card in webgpu cuda; do
        { [ "$(maker)" != none ] && [ -d "$APP/gpu/$card" ]; } || continue
        names="inference-$card finders-$card drafts-$card"
        # shellcheck disable=SC2086
        if bash "$PROJECT/tests/run_all.sh" --no-build $names > "$LOGS/tests-$card.log" 2>&1; then
            good "on the card through $card: $(tail -1 "$LOGS/tests-$card.log")"
        else
            bad "the tests on the card through $card"
            tail -30 "$LOGS/tests-$card.log" | sed 's/^/    /' | tee -a "$REPORT"
        fi
        grep -hE 'ms with|ms/frame|encode|running on|runs on the CPU' "$BUILD"/tests/logs/*-"$card".log 2> /dev/null | sed 's/^/  /' | tee -a "$REPORT"
    done
    unset PICANNOTATE_GPU_DIR
    unset LD_LIBRARY_PATH
}

step_ollama() {
    if ! command -v ollama > /dev/null; then
        ask "Install Ollama, the AI server for drafts, with its own installer (ollama.com; asks for your password)?" \
            || { note "Ollama was not installed; drafts by an AI model need it or another server"; return 0; }
        fetch https://ollama.com/install.sh "$DOWNLOADS/ollama-install.sh" || { bad "Ollama's installer could not be downloaded"; return 1; }
        sh "$DOWNLOADS/ollama-install.sh" 2>&1 | tee "$LOGS/ollama.log"
        if [ "${PIPESTATUS[0]}" != 0 ] || ! command -v ollama > /dev/null; then
            tail -n 12 "$LOGS/ollama.log" >> "$REPORT"
            bad "Ollama could not be installed"; return 1
        fi
    fi
    good "$(ollama --version 2> /dev/null | tail -1)"
    local settings=/etc/systemd/system/ollama.service.d/picannotate.conf
    if [ -d /etc/systemd/system ] && [ ! -f "$settings" ] \
       && ask "Let Ollama read longer texts and two images at a time? (writes $settings)"; then
        sudo mkdir -p "$(dirname "$settings")"
        printf '[Service]\nEnvironment="OLLAMA_CONTEXT_LENGTH=16384"\nEnvironment="OLLAMA_NUM_PARALLEL=2"\n' | sudo tee "$settings" > /dev/null
        sudo systemctl daemon-reload && sudo systemctl restart ollama
        sleep 3
    fi
    if ! ollama list 2> /dev/null | grep -qE 'qwen3|gemma4'; then
        local model=qwen3.8:27b
        if [ "$yes" = 0 ] && [ -t 0 ]; then
            echo "  Which model shall write the drafts?"
            echo "    1  qwen3.8:27b   the best that fits 32 GB; 17 GB to download"
            echo "    2  qwen3.5:9b    quicker, and leaves room on the card; 6 GB"
            echo "    3  none now"
            read -r -p "  [1] " choice
            case "$choice" in 2) model=qwen3.5:9b ;; 3) model= ;; esac
        fi
        if [ -n "$model" ]; then
            ollama pull "$model" && good "$model is there. Choose it in PicAnnotate: AI > Write Drafts with AI" || bad "$model could not be downloaded"
        fi
    else
        good "models: $(ollama list | awk 'NR > 1 {printf "%s ", $1}')"
    fi
}

step_try() {
    local python="$ENV_DIR/bin/python" samples="$BUILD/tests/out/models" name model log
    [ -d "$samples" ] || { bad "there are no samples to train on: run the step tests first"; return 1; }
    ask "Try each training script for a few steps? Downloads the models it tries: 0.5 GB for Florence-2, 6 to 10 GB for each other" || return 0
    command -v ollama > /dev/null && ollama ps 2> /dev/null | awk 'NR > 1 {print $1}' | while read -r model; do ollama stop "$model"; done
    for name in florence2 qwen internvl gemma4 paligemma; do
        case "$name" in
            gemma4|paligemma)
                if ! "$python" -c 'from huggingface_hub import whoami; whoami()' 2> /dev/null; then
                    note "$name left out: its makers want you to accept their terms on huggingface.co first, then log in with:"
                    note "  $ENV_DIR/bin/hf auth login"
                    continue
                fi ;;
        esac
        log="$LOGS/try-$name.log"
        echo "  $name ..."
        if "$python" "$samples/$name/train_$name.py" --steps 10 --batch 1 --grad-accum 1 --eval-samples 4 --eval-split train \
               --output "$HOME_DIR/try/$name" --progress > "$log" 2>&1; then
            good "$name trains. $(grep -o '"gpu_gb": [0-9.]*' "$log" | sort -t: -k2 -n | tail -1 | sed 's/"gpu_gb":/Memory of the card used (GB):/')"
        else
            bad "$name"
            tail -n 12 "$log" | sed 's/^/    /' | tee -a "$REPORT"
        fi
    done
}

# ---- run them -----------------------------------------------------------------------------
{ echo "PicAnnotate on Ubuntu, $(date '+%Y-%m-%d %H:%M')"; echo "steps: ${steps[*]}"; } > "$REPORT"
for step in "${steps[@]}"; do
    say "$step"
    echo "$step" >> "$REPORT"
    : > "$LOGS/$step.log"
    "step_$step"
    result=$?
    cd "$PROJECT" || exit 1
    # Later steps need these; without a card or a test they can go on.
    case "$step" in packages|qt|opencv|onnx|build|app)
        if [ "$result" != 0 ]; then
            say "Stopped at \"$step\". When that is put right, run this script again: it goes on from there."
            break
        fi ;;
    esac
done
say "$([ "$failures" = 0 ] && echo "Everything worked." || echo "$failures thing(s) did not work.") The report is in $REPORT"
exit "$((failures > 0))"
