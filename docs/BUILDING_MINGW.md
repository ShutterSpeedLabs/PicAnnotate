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

ONNX Runtime (SAM and CLIP) is optional and detected as described in
`docs/AI_SETUP.md`. Its C++ API is a header-only wrapper over a C API, so the
prebuilt Windows SDK should work with MinGW too. That combination has not been
tested yet.
