#!/usr/bin/env bash
# Builds PicAnnotate and makes what people install: a setup program for Windows, an
# AppImage and a .deb for Linux, a .dmg for Mac.
#
#   tools/package/package.sh FOLDER      puts them into FOLDER
#
# Needs, as environment variables:
#   QT_DIR       Qt for this system, e.g. ~/Qt/6.11.0/gcc_64
#   OPENCV_DIR   what tools/package/opencv.sh made
#   DEPS_DIR     what tools/get_runtime.py made
# On Linux also LINUXDEPLOY and APPIMAGETOOL, the programs of these names; on Windows
# Inno Setup 6.
set -eu
PROJECT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
mkdir -p "$1"
OUT="$(cd "$1" && pwd)"
BUILD="${PACKAGE_BUILD:-$PROJECT/build/package}"
JOBS="${JOBS:-$(nproc 2> /dev/null || sysctl -n hw.ncpu 2> /dev/null || echo 4)}"
VERSION="$(sed -n 's/^VERSION = //p' "$PROJECT/PicAnnotate.pro" | tr -d '\r')"
mkdir -p "$BUILD"
cd "$BUILD"

compile() {   # compile MAKE [qmake arguments]
    local make="$1" qmake
    shift
    qmake="$(command -v qmake6 || command -v qmake)"
    "$qmake" "$PROJECT_NATIVE/PicAnnotate.pro" CONFIG+=release "$@" > qmake.log 2>&1 || { cat qmake.log; exit 1; }
    grep 'Project MESSAGE' qmake.log || true
    "$make" -j"$JOBS" > make.log 2>&1 || { grep -E 'error|undefined|Error' make.log | head -40; exit 1; }
}

licences() {   # what belongs to the libraries that go along
    mkdir -p "$1"
    cp "$DEPS_DIR/onnxruntime/LICENSE" "$1/onnxruntime.txt"
    cp "$DEPS_DIR/onnxruntime/ThirdPartyNotices.txt" "$1/onnxruntime-third-parties.txt"
    cp "$DEPS_DIR/gpu/webgpu/ThirdPartyNotices.txt" "$1/onnxruntime-webgpu-third-parties.txt"
    cp "$PROJECT/docs/THIRD_PARTY.md" "$1/"
}

# The window offers these kinds of images. Qt keeps the parts that read them in a package of its
# own, and without it everything builds, only these images stay empty.
pictures_there() {   # pictures_there FOLDER
    local kind
    for kind in jpeg webp tiff; do
        [ -n "$(find "$1" -type f \( -name "q$kind.*" -o -name "libq$kind.*" \) | head -1)" ] \
            || { echo "The part of Qt that reads $kind images is not in the package"; exit 1; }
    done
}

# The models that are too large to be compiled in lie in a folder of their own.
models_beside() {   # models_beside FOLDER
    local from="$PROJECT/bundled-models/beside"
    if [ -d "$from" ]; then
        mkdir -p "$1"
        cp "$from"/* "$1/"
        ls -la "$1"
    else
        echo "No models in bundled-models/beside: the package goes without the language model."
    fi
}

# ONNX Runtime was built with Microsoft's compiler and needs its C++ runtime, which not
# every computer has. Microsoft allows to put it beside a program. Visual Studio brings it.
microsoft_runtime() {   # microsoft_runtime FOLDER
    local where from
    where="$("/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products '*' -property installationPath | tr -d '\r')"
    from="$(find "$(cygpath -u "$where")/VC/Redist/MSVC" -type d -path '*x64/Microsoft.VC*.CRT' ! -path '*onecore*' ! -path '*debug*' | sort | tail -1)"
    [ -n "$from" ] || { echo "Microsoft's C++ runtime was not found in $where"; exit 1; }
    echo "Microsoft's C++ runtime from $from"
    cp "$from"/msvcp140.dll "$from"/msvcp140_1.dll "$from"/msvcp140_atomic_wait.dll "$from"/vcruntime140.dll "$from"/vcruntime140_1.dll "$1/"
    # The graphics part is looked after from its own folder.
    cp "$from"/msvcp140_atomic_wait.dll "$1/gpu/webgpu/"
}

# Every library that is not Windows' own must be in the package: on the computer that makes
# it, it may just happen to be installed.
all_there() {   # all_there FOLDER
    local file name lacking=0
    while IFS= read -r file; do
        for name in $(objdump -p "$file" | sed -n 's/.*DLL Name: //p' | tr -d '\r'); do
            case "$(printf '%s' "$name" | tr 'A-Z' 'a-z')" in
                msvcp*|vcruntime*|concrt*|vcomp*|lib*|qt6*|onnxruntime*|opencv*)
                    if [ -z "$(find "$1" "$(dirname "$file")" -maxdepth 1 -iname "$name" | head -1)" ]; then
                        echo "$(basename "$file") needs $name, which is not in the package"
                        lacking=1
                    fi ;;
            esac
        done
    done < <(find "$1" -type f \( -name '*.dll' -o -name '*.exe' \))
    [ "$lacking" = 0 ] || exit 1
    echo "Every library that is needed is in the package."
}

# Agents start the program without a window and talk to it. An error box that nobody sees would
# keep it waiting for ever.
answers_without_window() {   # answers_without_window PROGRAM
    local said limit=(timeout 60)
    # A Mac has no such command, but Perl.
    command -v timeout > /dev/null || limit=(perl -e 'alarm 60; exec @ARGV')
    said="$( (echo '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"package","version":"1"}}}'; sleep 20) \
             | "${limit[@]}" "$1" --mcp-headless 2>&1 | head -c 20000 || true)"
    case "$said" in
        *serverInfo*) echo "It answers without a window." ;;
        *) echo "It does not answer without a window: $said"; exit 1 ;;
    esac
}

windows() {
    PROJECT_NATIVE="$(cygpath -m "$PROJECT")"
    export PATH="$QT_DIR/bin:$PATH"
    compile mingw32-make "ONNXRUNTIME_DIR=$(cygpath -m "$DEPS_DIR/onnxruntime")" \
        "ONNXRUNTIME_WEBGPU_DIR=$(cygpath -m "$DEPS_DIR/gpu/webgpu")" "OPENCV_MINGW_DIR=$(cygpath -m "$OPENCV_DIR")"
    windeployqt --release --compiler-runtime --no-translations --no-system-d3d-compiler release/PicAnnotate.exe > deploy.log
    # For agents that start it without a window; windeployqt takes only the part for windows.
    cp "$QT_DIR/plugins/platforms/qoffscreen.dll" release/platforms/
    licences release/licences
    models_beside release/models
    microsoft_runtime release
    all_there release
    pictures_there release
    # Object files lie in the same folder.
    rm -f release/*.o release/*.h release/*.cpp release/*.a
    # What else the build leaves there; the translations are inside the program.
    rm -f release/*.moc release/object_script.* release/qmake_* release/*.qrc release/*.qm
    rm -rf release/.qm
    ./release/PicAnnotate.exe --version
    answers_without_window ./release/PicAnnotate.exe
    iscc="$(command -v iscc || echo "/c/Program Files (x86)/Inno Setup 6/ISCC.exe")"
    MSYS2_ARG_CONV_EXCL='*' "$iscc" /Qp "/DAppVersion=$VERSION" "/DSource=$(cygpath -w "$BUILD/release")" \
        "/O$(cygpath -w "$OUT")" "$(cygpath -w "$PROJECT/tools/windows/installer.iss")"
}

linux() {
    PROJECT_NATIVE="$PROJECT"
    export PATH="$QT_DIR/bin:$PATH" PKG_CONFIG_PATH="$OPENCV_DIR/lib/pkgconfig"
    export LD_LIBRARY_PATH="$QT_DIR/lib:$OPENCV_DIR/lib:$DEPS_DIR/onnxruntime/lib"
    compile make "ONNXRUNTIME_DIR=$DEPS_DIR/onnxruntime" "ONNXRUNTIME_WEBGPU_DIR=$DEPS_DIR/gpu/webgpu"

    local app="$BUILD/AppDir" group plugin only=()
    rm -rf "$app"
    mkdir -p "$app/usr/bin" "$app/usr/plugins" "$app/usr/share/applications" "$app/usr/share/icons/hicolor/scalable/apps"
    cp PicAnnotate "$app/usr/bin/"
    cp -R models gpu "$app/usr/bin/"
    models_beside "$app/usr/bin/models"
    licences "$app/usr/share/doc/picannotate"
    cp "$PROJECT/tools/linux/picannotate.desktop" "$app/usr/share/applications/"
    cp "$PROJECT/resources/brand/picannotate.svg" "$app/usr/share/icons/hicolor/scalable/apps/"
    for group in platforms platforminputcontexts xcbglintegrations egldeviceintegrations imageformats iconengines styles \
                 platformthemes tls multimedia wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client; do
        [ -d "$QT_DIR/plugins/$group" ] && cp -R "$QT_DIR/plugins/$group" "$app/usr/plugins/"
    done
    # Sound goes through FFmpeg, the same one as videos; the other way would need GStreamer.
    rm -f "$app"/usr/plugins/multimedia/*gstreamer*
    printf '[Paths]\nPrefix=..\nLibraries=lib\nPlugins=plugins\n' > "$app/usr/bin/qt.conf"
    for plugin in "$app"/usr/plugins/*/; do only+=(--deploy-deps-only "$plugin"); done
    # Copies the libraries that not every Linux has, and tells each file where they are.
    NO_STRIP=1 APPIMAGE_EXTRACT_AND_RUN=1 "$LINUXDEPLOY" --appdir "$app" --executable "$app/usr/bin/PicAnnotate" \
        --desktop-file "$app/usr/share/applications/picannotate.desktop" \
        --icon-file "$app/usr/share/icons/hicolor/scalable/apps/picannotate.svg" "${only[@]}" > deploy.log 2>&1 \
        || { tail -40 deploy.log; exit 1; }
    # From here on only what was copied counts.
    unset LD_LIBRARY_PATH
    QT_QPA_PLATFORM=offscreen "$app/usr/bin/PicAnnotate" --version
    answers_without_window "$app/usr/bin/PicAnnotate"
    pictures_there "$app/usr/plugins"

    ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$APPIMAGETOOL" --no-appstream "$app" "$OUT/PicAnnotate-$VERSION-x86_64.AppImage" \
        > appimage.log 2>&1 || { tail -20 appimage.log; exit 1; }

    # The same files as a package for Ubuntu and Debian, in /opt.
    local deb="$BUILD/deb"
    rm -rf "$deb"
    mkdir -p "$deb/DEBIAN" "$deb/opt" "$deb/usr/bin" "$deb/usr/share/applications" "$deb/usr/share/icons/hicolor/scalable/apps"
    cp -R "$app/usr" "$deb/opt/picannotate"
    rm -rf "$deb/opt/picannotate/share"
    mkdir -p "$deb/usr/share/doc"
    cp -R "$app/usr/share/doc/picannotate" "$deb/usr/share/doc/"
    cp "$PROJECT/tools/linux/picannotate.desktop" "$deb/usr/share/applications/"
    cp "$PROJECT/resources/brand/picannotate.svg" "$deb/usr/share/icons/hicolor/scalable/apps/"
    ln -s /opt/picannotate/bin/PicAnnotate "$deb/usr/bin/PicAnnotate"
    cat > "$deb/DEBIAN/control" <<CONTROL
Package: picannotate
Version: $VERSION
Architecture: amd64
Maintainer: ShutterSpeed Labs <noreply@github.com>
Installed-Size: $(du -sk "$deb/opt" | cut -f1)
Depends: libc6 (>= 2.35), libstdc++6, libgl1, libegl1, libfontconfig1, libfreetype6, libdbus-1-3, libx11-6, libx11-xcb1, libxcb1, libglib2.0-0t64 | libglib2.0-0, libpulse0
Recommends: libvulkan1, mesa-vulkan-drivers, fonts-noto-core
Section: graphics
Priority: optional
Homepage: https://github.com/ShutterSpeedLabs/PicAnnotate
Description: Annotate images and videos for training
 Boxes, polygons, keypoints, texts, chats and events for datasets of detection,
 segmentation and vision-language models, with AI models that run on any
 graphics card or on the processor.
CONTROL
    dpkg-deb --root-owner-group --build "$deb" "$OUT/picannotate_${VERSION}_amd64.deb" > deb.log
}

# Copies into the Mac's bundle what the program, and what was copied before, ask for by
# "@rpath": OpenCV and ONNX Runtime. macdeployqt sees to Qt only.
collect_mac() {   # collect_mac PROGRAM FRAMEWORKS
    local more=1 name from
    while [ "$more" = 1 ]; do
        more=0
        for name in $(otool -L "$1" "$2"/*.dylib 2> /dev/null | sed -n 's#^[[:space:]]*@rpath/\([^/ ]*\.dylib\) .*#\1#p' | sort -u); do
            [ -e "$2/$name" ] && continue
            for from in "$OPENCV_DIR/lib" "$DEPS_DIR/onnxruntime/lib"; do
                if [ -e "$from/$name" ]; then
                    cp -L "$from/$name" "$2/"
                    chmod u+w "$2/$name"
                    more=1
                    break
                fi
            done
        done
    done
}

mac() {
    PROJECT_NATIVE="$PROJECT"
    export PATH="$QT_DIR/bin:$PATH" PKG_CONFIG_PATH="$OPENCV_DIR/lib/pkgconfig"
    compile make "ONNXRUNTIME_DIR=$DEPS_DIR/onnxruntime" "ONNXRUNTIME_WEBGPU_DIR=$DEPS_DIR/gpu/webgpu" \
        QMAKE_MACOSX_DEPLOYMENT_TARGET=14.0 QMAKE_APPLE_DEVICE_ARCHS=arm64
    local app="$BUILD/PicAnnotate.app" library
    licences "$app/Contents/Resources/licences"
    models_beside "$app/Contents/Resources/models"
    mkdir -p "$app/Contents/Frameworks"
    collect_mac "$app/Contents/MacOS/PicAnnotate" "$app/Contents/Frameworks"
    ls "$app/Contents/Frameworks"
    macdeployqt "$app" "-libpath=$OPENCV_DIR/lib" "-libpath=$DEPS_DIR/onnxruntime/lib" -verbose=1 > deploy.log 2>&1 \
        || { cat deploy.log; exit 1; }
    # For agents that start it without a window; macdeployqt takes only the part for the screen.
    cp "$QT_DIR/plugins/platforms/libqoffscreen.dylib" "$app/Contents/PlugIns/platforms/"
    # Signed by nobody in particular: enough for the chip to run it, not for Apple to
    # know it. From the inside out.
    find "$app/Contents" \( -name '*.dylib' -o -name '*.so' \) -type f -print0 | while IFS= read -r -d '' library; do
        codesign --force --sign - "$library" 2> /dev/null
    done
    codesign --force --deep --sign - "$app"
    codesign --verify --deep "$app"
    "$app/Contents/MacOS/PicAnnotate" --version
    answers_without_window "$app/Contents/MacOS/PicAnnotate"
    pictures_there "$app/Contents/PlugIns"

    local disk="$BUILD/dmg"
    rm -rf "$disk"
    mkdir -p "$disk"
    cp -R "$app" "$disk/"
    ln -s /Applications "$disk/Applications"
    hdiutil create -volname PicAnnotate -srcfolder "$disk" -ov -format UDZO "$OUT/PicAnnotate-$VERSION-mac-arm64.dmg" > dmg.log
}

case "$(uname -s)" in
    MINGW*|MSYS*) windows ;;
    Darwin) mac ;;
    *) linux ;;
esac
ls -la "$OUT"
