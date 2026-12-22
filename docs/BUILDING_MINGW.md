<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# Building with Qt's MinGW kit

The project normally builds with MSVC against the prebuilt OpenCV in
`C:\OpenCV\build\x64\vc16`. MinGW cannot link that build, because MSVC and GCC
use different C++ ABIs. To build with Qt's **Desktop Qt 6.11 MinGW 64-bit**
kit, first build OpenCV once with the same compiler. No downloads are needed:
the OpenCV package already contains the full source tree in
`C:\OpenCV\sources`.

## 1. Build OpenCV with MinGW (once)

This builds only the modules PicAnnotate uses (core, imgproc, imgcodecs,
videoio, dnn, video) into a single `libopencv_world490.dll`, and installs it
to `C:\OpenCV\mingw64`. It takes about 10 minutes on 8 cores.

From a Git Bash prompt:

```sh
export PATH=/c/Qt/Tools/mingw1310_64/bin:/c/Qt/Tools/Ninja:$PATH
mkdir -p ~/opencv-mingw-build && cd ~/opencv-mingw-build
/c/Qt/Tools/CMake_64/bin/cmake.exe -G Ninja C:/OpenCV/sources \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ \
  -DCMAKE_INSTALL_PREFIX=C:/OpenCV/mingw64 \
  -DCMAKE_CXX_FLAGS="-Wa,-mbig-obj" \
  -DBUILD_LIST=core,imgproc,imgcodecs,videoio,dnn,video \
  -DBUILD_opencv_world=ON -DBUILD_SHARED_LIBS=ON -DBUILD_opencv_highgui=OFF \
  -DWITH_IPP=OFF -DWITH_FFMPEG=OFF -DWITH_MSMF=OFF -DWITH_DSHOW=OFF -DWITH_OBSENSOR=OFF \
  -DWITH_GSTREAMER=OFF -DWITH_ADE=OFF -DWITH_QUIRC=OFF -DWITH_OPENEXR=OFF -DWITH_JASPER=OFF \
  -DWITH_OPENJPEG=OFF -DWITH_VTK=OFF -DWITH_WIN32UI=OFF -DWITH_1394=OFF -DWITH_LAPACK=OFF \
  -DWITH_EIGEN=OFF -DWITH_ITT=OFF \
  -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_DOCS=OFF \
  -DBUILD_JAVA=OFF -DBUILD_opencv_python3=OFF -DBUILD_opencv_python2=OFF -DBUILD_opencv_apps=OFF \
  -DOPENCV_GENERATE_SETUPVARS=OFF -DINSTALL_CREATE_DISTRIB=OFF
/c/Qt/Tools/CMake_64/bin/cmake.exe --build . -j 8
/c/Qt/Tools/CMake_64/bin/cmake.exe --install .
```

Why these options:

- `BUILD_opencv_highgui=OFF` is needed. Without it, a world build that leaves
  highgui out of `BUILD_LIST` fails to configure.
- `WITH_IPP=OFF` and `WITH_FFMPEG=OFF` skip the two parts that would download
  binaries from GitHub at configure time.
- `WITH_MSMF` and `WITH_DSHOW` are Windows camera and video back ends that
  need MSVC headers. The app reads video through FFmpeg (step 2).

## 2. Add the FFmpeg plugin for video

Without FFmpeg, this OpenCV cannot open any video file. The MSVC package
already has OpenCV's FFmpeg plugin, and it has a plain C interface, so MinGW
builds can load it too. Copy it next to the MinGW DLL:

```sh
cp /c/OpenCV/build/x64/vc16/bin/opencv_videoio_ffmpeg490_64.dll /c/OpenCV/mingw64/x64/mingw/bin/
```

## 3. Build PicAnnotate

Open the project in Qt Creator with the MinGW kit, or build it from a shell:

```sh
export PATH=/c/Qt/Tools/mingw1310_64/bin:/c/Qt/6.11.0/mingw_64/bin:$PATH
mkdir -p build/mingw-release && cd build/mingw-release
qmake ../../PicAnnotate.pro CONFIG+=release
mingw32-make -j8
```

`PicAnnotate.pro` finds the MinGW OpenCV in `C:\OpenCV\mingw64`. To use
another folder, set `OPENCV_MINGW_DIR`. The OpenCV DLL and the FFmpeg plugin
are copied next to `PicAnnotate.exe` after linking.

To run the exe outside Qt Creator, also run `windeployqt` on it once. This
copies the Qt DLLs and the platform plugin beside it.

## 4. ONNX Runtime with DirectML (SAM and CLIP)

Microsoft's prebuilt ONNX Runtime works with MinGW: its C++ API is a
header-only wrapper over a C API. The DirectML build, which runs SAM and CLIP
on any DirectX 12 GPU (Intel, AMD or NVIDIA), ships only as two NuGet packages:

| Package | What to take |
|---|---|
| [Microsoft.ML.OnnxRuntime.DirectML](https://www.nuget.org/packages/Microsoft.ML.OnnxRuntime.DirectML) | `build/native/include/*` and `runtimes/win-x64/native/*` |
| [Microsoft.AI.DirectML](https://www.nuget.org/packages/Microsoft.AI.DirectML) | `bin/x64-win/DirectML.dll` and `.lib`, `include/DirectML*.h` |

A `.nupkg` is a zip file. Arrange the files as one SDK folder:

```text
onnxruntime-directml-1.24.4  include\   onnxruntime_cxx_api.h, dml_provider_factory.h, DirectML.h, ...
  lib\       onnxruntime.dll, onnxruntime.lib, DirectML.dll, DirectML.lib
```

Then pass it to qmake:

```sh
qmake ../../PicAnnotate.pro CONFIG+=release ONNXRUNTIME_DIR=D:/sdk/onnxruntime-directml-1.24.4
```

qmake prints *DirectML provider available*, and both DLLs are copied next to
`PicAnnotate.exe`. They must stay there: Windows has its own, older
`onnxruntime.dll` in System32, which it would otherwise load first.

`DirectML.h` uses MSVC-only annotations that MinGW cannot parse, so under
MinGW `ai/onnxsession.cpp` declares the one function it needs,
`OrtSessionOptionsAppendExecutionProvider_DML`, instead of including the
header. That function is a plain C export of `onnxruntime.dll`.

## 5. Bundle the models into the executable

`tools/bundle_models.py` gathers the models compiled into `PicAnnotate.exe`:
YOLOv8 n/s/m, YOLOv8 n/s-seg, YOLO11 n/n-seg, MobileSAM, CLIP ViT-B/32 int8,
NanoTrack and the PaliGemma mask encoder. It writes them, with
`bundled_models.qrc`, into `bundled-models\`, which git ignores. When that file
exists, qmake compiles every model in (*Bundled models found*); without it the
app builds as before and finds models on disk.

The YOLO and MobileSAM exports run PyTorch, so use a separate environment:

```sh
python -m venv ../PicAnnotate-models/venv
../PicAnnotate-models/venv/Scripts/python -m pip install torch torchvision --index-url https://download.pytorch.org/whl/cpu
../PicAnnotate-models/venv/Scripts/python -m pip install ultralytics onnx onnxslim timm
../PicAnnotate-models/venv/Scripts/python -m pip install git+https://github.com/ChaoningZhang/MobileSAM.git
../PicAnnotate-models/venv/Scripts/python tools/bundle_models.py --pgvq path/to/paligemma-mask-encoder.pgvq
```

The models are about 450 MB, and the executable grows by that much. They are
stored uncompressed, so YOLO, SAM and CLIP are read straight from the
executable's memory. NanoTrack is unpacked once to the cache folder, because
OpenCV's tracker only opens files.

A file with the same name in `<application folder>\models\` or the download
folder replaces the built-in copy.
