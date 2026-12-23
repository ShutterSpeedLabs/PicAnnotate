#!/usr/bin/env bash
# Builds the parts of OpenCV that PicAnnotate uses, on Windows (Git Bash, MinGW), Linux
# and Mac. It takes 5 to 15 minutes.
#
#   tools/package/opencv.sh FOLDER       installs into FOLDER
#
# Videos: FFmpeg on Linux and on Windows, the system's own player on a Mac. On Windows it
# is a library that OpenCV fetches and checks. On Linux it is built here, for a reason:
# Ubuntu's own is under the GPL, and a package that contains it would be too. This one is
# under the LGPL. It needs nasm.
set -eu
VERSION=4.14.0
COMMIT=0654a42e19215ef25b1d367d822f3c630447e7c7
TO="$1"
WORK="${OPENCV_WORK:-$(dirname "$TO")/opencv-build}"
JOBS="${JOBS:-$(nproc 2> /dev/null || sysctl -n hw.ncpu 2> /dev/null || echo 4)}"

mkdir -p "$WORK" "$TO"
if [ ! -d "$WORK/source/.git" ]; then
    git clone --quiet --depth 1 --branch "$VERSION" https://github.com/opencv/opencv.git "$WORK/source"
fi
found="$(git -C "$WORK/source" rev-parse HEAD)"
if [ "$found" != "$COMMIT" ]; then
    echo "OpenCV $VERSION is not the one that was looked at: $found"
    exit 1
fi

ffmpeg() {
    local version=n7.1.6 commit=bfc1195a2bc9b3d88cd4d1fddfb23193a6ef08ee source="$WORK/ffmpeg"
    [ -d "$source/.git" ] || git clone --quiet --depth 1 --branch "$version" https://github.com/FFmpeg/FFmpeg.git "$source"
    [ "$(git -C "$source" rev-parse HEAD)" = "$commit" ] || { echo "FFmpeg $version is not the one that was looked at"; exit 1; }
    # Without --enable-gpl and with nothing of the system's: only what is LGPL.
    (cd "$source" && ./configure "--prefix=$TO" --enable-shared --disable-static --disable-programs --disable-doc \
        --disable-autodetect --enable-zlib --disable-avdevice --disable-avfilter --disable-network > "$WORK/ffmpeg-configure.log" 2>&1 \
        || { tail -20 "$WORK/ffmpeg-configure.log"; exit 1; }
     grep '^License' "$WORK/ffmpeg-configure.log"
     make -j"$JOBS" > "$WORK/ffmpeg-build.log" 2>&1 || { tail -30 "$WORK/ffmpeg-build.log"; exit 1; }
     make install > /dev/null)
    export PKG_CONFIG_PATH="$TO/lib/pkgconfig:${PKG_CONFIG_PATH:-}" LD_LIBRARY_PATH="$TO/lib:${LD_LIBRARY_PATH:-}"
}

options=(
    -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON
    -DBUILD_LIST=core,imgproc,imgcodecs,video,videoio,dnn,calib3d,features2d,flann
    -DBUILD_opencv_highgui=OFF -DBUILD_opencv_apps=OFF -DBUILD_JAVA=OFF -DBUILD_opencv_python3=OFF
    -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_DOCS=OFF
    -DWITH_GTK=OFF -DWITH_QT=OFF -DWITH_GSTREAMER=OFF -DWITH_ADE=OFF -DWITH_OPENEXR=OFF -DWITH_JASPER=OFF
    -DWITH_OPENJPEG=OFF -DWITH_QUIRC=OFF -DWITH_VTK=OFF -DWITH_1394=OFF -DWITH_LAPACK=OFF -DWITH_EIGEN=OFF
    -DWITH_ITT=OFF -DWITH_OPENCL=OFF -DWITH_OBSENSOR=OFF
)
case "$(uname -s)" in
    MINGW*|MSYS*)
        options+=(-DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ "-DCMAKE_CXX_FLAGS=-Wa,-mbig-obj" -DBUILD_opencv_world=ON
                  -DWITH_IPP=OFF -DWITH_MSMF=OFF -DWITH_DSHOW=OFF -DWITH_WIN32UI=OFF -DWITH_FFMPEG=ON
                  -DOPENCV_GENERATE_SETUPVARS=OFF -DINSTALL_CREATE_DISTRIB=OFF)
        TO="$(cygpath -m "$TO")"
        ;;
    Darwin)
        options+=(-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 -DCMAKE_OSX_ARCHITECTURES=arm64 -DWITH_FFMPEG=OFF -DWITH_AVFOUNDATION=ON
                  -DBUILD_JPEG=ON -DBUILD_PNG=ON -DBUILD_TIFF=ON -DBUILD_WEBP=ON -DBUILD_ZLIB=ON
                  -DCMAKE_INSTALL_LIBDIR=lib -DOPENCV_GENERATE_PKGCONFIG=ON
                  -DCMAKE_INSTALL_NAME_DIR=@rpath "-DCMAKE_INSTALL_RPATH=@loader_path")
        ;;
    *)
        ffmpeg
        options+=(-DWITH_FFMPEG=ON -DCMAKE_INSTALL_LIBDIR=lib -DOPENCV_GENERATE_PKGCONFIG=ON "-DCMAKE_INSTALL_RPATH=\$ORIGIN")
        ;;
esac
cmake -S "$WORK/source" -B "$WORK/build" -G Ninja "-DCMAKE_INSTALL_PREFIX=$TO" "${options[@]}" > "$WORK/configure.log" 2>&1 \
    || { tail -40 "$WORK/configure.log"; exit 1; }
grep -E '^--   (Video I/O|  FFMPEG|  AVFoundation|C\+\+ Compiler)|FFMPEG:|AVFoundation:' "$WORK/configure.log" || true
cmake --build "$WORK/build" -j "$JOBS" > "$WORK/build.log" 2>&1 || { grep -E 'error|Error' "$WORK/build.log" | head -30; exit 1; }
cmake --install "$WORK/build" > "$WORK/install.log" 2>&1 || { tail -20 "$WORK/install.log"; exit 1; }
echo "OpenCV $VERSION is in $TO"
