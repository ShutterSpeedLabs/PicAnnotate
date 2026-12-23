VERSION = 0.1.0

# The files, libraries and settings, which the tests share.
include(app.pri)

SOURCES += main.cpp

# The .exe's own icon (Explorer, shortcuts, the taskbar before the window
# exists) and its file properties. qmake generates the .rc from these.
RC_ICONS = resources/brand/picannotate.ico
QMAKE_TARGET_PRODUCT = PicAnnotate
QMAKE_TARGET_DESCRIPTION = PicAnnotate image and video annotation

# You can make your code fail to compile if it uses deprecated APIs.
# In order to do so, uncomment the following line.
#DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x060000    # disables all the APIs deprecated before Qt 6.0.0

RESOURCES += \
    resources.qrc

# Models compiled into the executable. tools/bundle_models.py fills
# bundled-models/ (git-ignored) and writes this resource file; without it the
# app builds as before and finds models on disk only. resources_big makes rcc
# put the data straight into an object file instead of a giant C++ array.
exists($$PWD/bundled-models/bundled_models.qrc) {
    message("Bundled models found — compiling them into the executable.")
    RESOURCES += bundled-models/bundled_models.qrc
    CONFIG += resources_big
} else {
    message("No bundled-models/bundled_models.qrc — models are not compiled in.")
}

TRANSLATIONS += \
    PicAnnotate_en_IN.ts
CONFIG += lrelease
CONFIG += embed_translations

# Default rules for deployment.
qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target

# ---------------------------------------------------------------------------
# Runtime files that have to sit next to the executable.
#
# The exe lands in a debug/release subfolder under OUT_PWD, so target that
# directly. Each command needs its own line: qmake joins QMAKE_POST_LINK with
# spaces, so without the separator the second copy becomes arguments to the first.
#
# On Linux there is no such subfolder. The program looks for its libraries in lib/
# beside itself first, so that a folder with both runs on another computer too.
# ---------------------------------------------------------------------------
!win32: APP_DEST_DIR = $$OUT_PWD
else: CONFIG(debug, debug|release): APP_DEST_DIR = $$OUT_PWD/debug
else: APP_DEST_DIR = $$OUT_PWD/release
MODELS_DEST_DIR = $$APP_DEST_DIR/models
# The old kind of entry also counts for the libraries that those libraries open, as
# ONNX Runtime does with CUDA's.
unix: QMAKE_LFLAGS += -Wl,--disable-new-dtags -Wl,-rpath,\'\$$ORIGIN/lib\'

# The NanoTrack pair the tracker needs, plus anything else dropped in models/.
win32: QMAKE_POST_LINK += $$QMAKE_COPY_DIR $$shell_path($$PWD/models) $$shell_path($$MODELS_DEST_DIR) $$escape_expand(\\n\\t)
else: QMAKE_POST_LINK += mkdir -p $$shell_quote($$MODELS_DEST_DIR) && cp -R $$shell_quote($$PWD/models)/. $$shell_quote($$MODELS_DEST_DIR)

# The MinGW OpenCV is not on PATH like the MSVC one usually is, so its DLL
# goes next to the exe, with FFmpeg's videoio plugin (a C-only DLL, so the one
# from the MSVC package works) if it was copied beside it.
win32-g++ {
    OPENCV_MINGW_BIN = $$OPENCV_MINGW_DIR/x64/mingw/bin
    for(dll, $$list(libopencv_world490.dll opencv_videoio_ffmpeg490_64.dll)) {
        exists($$OPENCV_MINGW_BIN/$$dll) {
            QMAKE_POST_LINK += $$QMAKE_COPY $$shell_path($$OPENCV_MINGW_BIN/$$dll) $$shell_path($$APP_DEST_DIR) $$escape_expand(\\n\\t)
        }
    }
}

win32:contains(DEFINES, HAVE_ONNXRUNTIME) {
    ORT_RUNTIME_DLL = $$ONNXRUNTIME_DIR/lib/onnxruntime.dll
    exists($$ORT_RUNTIME_DLL) {
        QMAKE_POST_LINK += $$QMAKE_COPY $$shell_path($$ORT_RUNTIME_DLL) $$shell_path($$APP_DEST_DIR) $$escape_expand(\\n\\t)
    }
    # DirectML builds need DirectML.dll alongside; loading fails at startup without it.
    ORT_DML_DLL = $$ONNXRUNTIME_DIR/lib/DirectML.dll
    exists($$ORT_DML_DLL) {
        QMAKE_POST_LINK += $$QMAKE_COPY $$shell_path($$ORT_DML_DLL) $$shell_path($$APP_DEST_DIR) $$escape_expand(\\n\\t)
    }
}

