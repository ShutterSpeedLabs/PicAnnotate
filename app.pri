# Everything of the app but main.cpp, for the app itself and for its tests, which
# link the same files as a library (tests/applib).

QT += core gui widgets network svg
CONFIG += c++17
INCLUDEPATH += $$PWD

isEmpty(VERSION): VERSION = 0.1.0
DEFINES += APP_VERSION=\\\"$$VERSION\\\"

# The tests get these files as a library and only need the settings.
!app_library_only {

SOURCES += \
    $$PWD/picannotate.cpp \
    $$PWD/mainwindowactions.cpp \
    $$PWD/picannotate_ai.cpp \
    $$PWD/picannotate_curate.cpp \
    $$PWD/picannotate_find.cpp \
    $$PWD/picannotate_paint.cpp \
    $$PWD/picannotate_review.cpp \
    $$PWD/ai/autoannotator.cpp \
    $$PWD/ai/autotrackrun.cpp \
    $$PWD/ai/bundledmodels.cpp \
    $$PWD/ai/chatserver.cpp \
    $$PWD/ai/clipclassifier.cpp \
    $$PWD/ai/clipcontroller.cpp \
    $$PWD/ai/cliptokenizer.cpp \
    $$PWD/ai/cudasetup.cpp \
    $$PWD/ai/detector.cpp \
    $$PWD/ai/detrdetector.cpp \
    $$PWD/ai/draftprompts.cpp \
    $$PWD/ai/draftwriter.cpp \
    $$PWD/ai/followrun.cpp \
    $$PWD/ai/gputrials.cpp \
    $$PWD/ai/graphicscards.cpp \
    $$PWD/ai/imageblob.cpp \
    $$PWD/ai/imageindex.cpp \
    $$PWD/ai/inferencetypes.cpp \
    $$PWD/ai/labelmistakes.cpp \
    $$PWD/ai/maskoutline.cpp \
    $$PWD/ai/modeldownload.cpp \
    $$PWD/ai/modelmanager.cpp \
    $$PWD/ai/modelregistry.cpp \
    $$PWD/ai/modelspec.cpp \
    $$PWD/ai/onnxmetadata.cpp \
    $$PWD/ai/onnxpatch.cpp \
    $$PWD/ai/onnxsession.cpp \
    $$PWD/ai/outlinerun.cpp \
    $$PWD/ai/paligemmamaskencoder.cpp \
    $$PWD/ai/predictioncontroller.cpp \
    $$PWD/ai/predictionstore.cpp \
    $$PWD/ai/sam3detector.cpp \
    $$PWD/ai/samcontroller.cpp \
    $$PWD/ai/samsegmenter.cpp \
    $$PWD/ai/samvideo.cpp \
    $$PWD/ai/tensor.cpp \
    $$PWD/ai/textdetector.cpp \
    $$PWD/ai/textreader.cpp \
    $$PWD/ai/trainrun.cpp \
    $$PWD/ai/wordpieces.cpp \
    $$PWD/ai/yolodetector.cpp \
    $$PWD/core/annoshape.cpp \
    $$PWD/core/annotationcommands.cpp \
    $$PWD/core/annotationcontroller.cpp \
    $$PWD/core/appsettings.cpp \
    $$PWD/core/fileio.cpp \
    $$PWD/core/frameannotations.cpp \
    $$PWD/core/framecache.cpp \
    $$PWD/core/framesearch.cpp \
    $$PWD/core/imagefoldersource.cpp \
    $$PWD/core/imagetext.cpp \
    $$PWD/core/keypointtemplate.cpp \
    $$PWD/core/labelclass.cpp \
    $$PWD/core/labelschema.cpp \
    $$PWD/core/mediatexts.cpp \
    $$PWD/core/prediction.cpp \
    $$PWD/core/project.cpp \
    $$PWD/core/questionwordings.cpp \
    $$PWD/core/skeletontemplate.cpp \
    $$PWD/core/tracktimeline.cpp \
    $$PWD/core/videoframesource.cpp \
    $$PWD/io/classificationformat.cpp \
    $$PWD/io/cocoformat.cpp \
    $$PWD/io/cocorle.cpp \
    $$PWD/io/cvatformat.cpp \
    $$PWD/io/datasetassembler.cpp \
    $$PWD/io/datasetbuilder.cpp \
    $$PWD/io/datasetcheck.cpp \
    $$PWD/io/datasetdetector.cpp \
    $$PWD/io/datasetformat.cpp \
    $$PWD/io/datasetimporter.cpp \
    $$PWD/io/dotaformat.cpp \
    $$PWD/io/exportloop.cpp \
    $$PWD/io/folderscan.cpp \
    $$PWD/io/formatregistry.cpp \
    $$PWD/io/frameexporter.cpp \
    $$PWD/io/imagelikeness.cpp \
    $$PWD/io/imageparts.cpp \
    $$PWD/io/imagesonlyformat.cpp \
    $$PWD/io/iogeometry.cpp \
    $$PWD/io/labelmeformat.cpp \
    $$PWD/io/labelstudioformat.cpp \
    $$PWD/io/maskformat.cpp \
    $$PWD/io/maskpaint.cpp \
    $$PWD/io/maskpolygons.cpp \
    $$PWD/io/modelanswers.cpp \
    $$PWD/io/motformat.cpp \
    $$PWD/io/scalabelformat.cpp \
    $$PWD/io/splitplanner.cpp \
    $$PWD/io/vlmdataset.cpp \
    $$PWD/io/vlmformat.cpp \
    $$PWD/io/vlmmodels.cpp \
    $$PWD/io/vlmquestions.cpp \
    $$PWD/io/vlmrecords.cpp \
    $$PWD/io/vlmsyntax.cpp \
    $$PWD/io/vlmtalks.cpp \
    $$PWD/io/vocformat.cpp \
    $$PWD/io/yoloformat.cpp \
    $$PWD/mcp/mcpaccess.cpp \
    $$PWD/mcp/mcphost.cpp \
    $$PWD/mcp/mcphttp.cpp \
    $$PWD/mcp/mcpserver.cpp \
    $$PWD/mcp/mcpstdio.cpp \
    $$PWD/mcp/mcptools.cpp \
    $$PWD/mcp/mcptools_curate.cpp \
    $$PWD/mcp/mcptools_drafts.cpp \
    $$PWD/mcp/mcptools_media.cpp \
    $$PWD/mcp/mcptools_models.cpp \
    $$PWD/mcp/mcptools_project.cpp \
    $$PWD/mcp/mcptools_shapes.cpp \
    $$PWD/trackers/cvimageconvert.cpp \
    $$PWD/trackers/detectionlinker.cpp \
    $$PWD/trackers/objecttracker.cpp \
    $$PWD/trackers/trackcontroller.cpp \
    $$PWD/ui/aboutdialog.cpp \
    $$PWD/ui/actionregistry.cpp \
    $$PWD/ui/agentsdialog.cpp \
    $$PWD/ui/annotationgraphicsview.cpp \
    $$PWD/ui/branding.cpp \
    $$PWD/ui/classeditdialog.cpp \
    $$PWD/ui/classpicker.cpp \
    $$PWD/ui/comparedialog.cpp \
    $$PWD/ui/datasetcheckdialog.cpp \
    $$PWD/ui/datasetsummarydialog.cpp \
    $$PWD/ui/datasetwizard.cpp \
    $$PWD/ui/draftsdialog.cpp \
    $$PWD/ui/exportdatasetdialog.cpp \
    $$PWD/ui/fieldspanel.cpp \
    $$PWD/ui/findtracksdialog.cpp \
    $$PWD/ui/followdialog.cpp \
    $$PWD/ui/framelistpanel.cpp \
    $$PWD/ui/framenavigator.cpp \
    $$PWD/ui/imageadjustpanel.cpp \
    $$PWD/ui/imageclasspanel.cpp \
    $$PWD/ui/importdatasetdialog.cpp \
    $$PWD/ui/labelpanel.cpp \
    $$PWD/ui/mediapanel.cpp \
    $$PWD/ui/mistakesdialog.cpp \
    $$PWD/ui/modelmanagerdialog.cpp \
    $$PWD/ui/multipointshapeitem.cpp \
    $$PWD/ui/outlinedialog.cpp \
    $$PWD/ui/predictionpanel.cpp \
    $$PWD/ui/preferencesdialog.cpp \
    $$PWD/ui/progressrunner.cpp \
    $$PWD/ui/recentpaths.cpp \
    $$PWD/ui/rectshapeitem.cpp \
    $$PWD/ui/reviewbar.cpp \
    $$PWD/ui/runonwidget.cpp \
    $$PWD/ui/shapetablepanel.cpp \
    $$PWD/ui/shortcutsdialog.cpp \
    $$PWD/ui/similardialog.cpp \
    $$PWD/ui/statusinfo.cpp \
    $$PWD/ui/textpanel.cpp \
    $$PWD/ui/theme.cpp \
    $$PWD/ui/trackpanel.cpp \
    $$PWD/ui/trainingwordsdialog.cpp \
    $$PWD/ui/trainwindow.cpp \
    $$PWD/ui/vertexhandle.cpp \
    $$PWD/ui/welcomeoverlay.cpp

HEADERS += \
    $$PWD/picannotate.h \
    $$PWD/mainwindowactions.h \
    $$PWD/ai/autoannotator.h \
    $$PWD/ai/autotrackrun.h \
    $$PWD/ai/bundledmodels.h \
    $$PWD/ai/chatserver.h \
    $$PWD/ai/clipclassifier.h \
    $$PWD/ai/clipcontroller.h \
    $$PWD/ai/cliptokenizer.h \
    $$PWD/ai/cudasetup.h \
    $$PWD/ai/detector.h \
    $$PWD/ai/detrdetector.h \
    $$PWD/ai/draftprompts.h \
    $$PWD/ai/draftwriter.h \
    $$PWD/ai/followrun.h \
    $$PWD/ai/gputrials.h \
    $$PWD/ai/graphicscards.h \
    $$PWD/ai/imageblob.h \
    $$PWD/ai/imageindex.h \
    $$PWD/ai/inferencetypes.h \
    $$PWD/ai/labelmistakes.h \
    $$PWD/ai/maskoutline.h \
    $$PWD/ai/modeldownload.h \
    $$PWD/ai/modelmanager.h \
    $$PWD/ai/modelregistry.h \
    $$PWD/ai/modelspec.h \
    $$PWD/ai/onnxmetadata.h \
    $$PWD/ai/onnxpatch.h \
    $$PWD/ai/onnxsession.h \
    $$PWD/ai/outlinerun.h \
    $$PWD/ai/paligemmamaskencoder.h \
    $$PWD/ai/predictioncontroller.h \
    $$PWD/ai/predictionstore.h \
    $$PWD/ai/sam3detector.h \
    $$PWD/ai/samcontroller.h \
    $$PWD/ai/samsegmenter.h \
    $$PWD/ai/samvideo.h \
    $$PWD/ai/tensor.h \
    $$PWD/ai/textdetector.h \
    $$PWD/ai/textreader.h \
    $$PWD/ai/trainrun.h \
    $$PWD/ai/wordpieces.h \
    $$PWD/ai/yolodetector.h \
    $$PWD/core/annoshape.h \
    $$PWD/core/annotationcommands.h \
    $$PWD/core/annotationcontroller.h \
    $$PWD/core/appsettings.h \
    $$PWD/core/datasetsplit.h \
    $$PWD/core/fileio.h \
    $$PWD/core/frameannotations.h \
    $$PWD/core/framecache.h \
    $$PWD/core/framesearch.h \
    $$PWD/core/framesource.h \
    $$PWD/core/imagefoldersource.h \
    $$PWD/core/imagetext.h \
    $$PWD/core/keypointtemplate.h \
    $$PWD/core/labelclass.h \
    $$PWD/core/labelschema.h \
    $$PWD/core/mediatexts.h \
    $$PWD/core/naturalorder.h \
    $$PWD/core/prediction.h \
    $$PWD/core/project.h \
    $$PWD/core/questionwordings.h \
    $$PWD/core/skeletontemplate.h \
    $$PWD/core/tracktimeline.h \
    $$PWD/core/videoframesource.h \
    $$PWD/io/classificationformat.h \
    $$PWD/io/cocoformat.h \
    $$PWD/io/cocorle.h \
    $$PWD/io/cvatformat.h \
    $$PWD/io/datasetassembler.h \
    $$PWD/io/datasetbuilder.h \
    $$PWD/io/datasetcheck.h \
    $$PWD/io/datasetdetector.h \
    $$PWD/io/datasetformat.h \
    $$PWD/io/datasetimporter.h \
    $$PWD/io/dotaformat.h \
    $$PWD/io/exportloop.h \
    $$PWD/io/folderscan.h \
    $$PWD/io/formatregistry.h \
    $$PWD/io/frameexporter.h \
    $$PWD/io/imagelikeness.h \
    $$PWD/io/imageparts.h \
    $$PWD/io/imagesonlyformat.h \
    $$PWD/io/iogeometry.h \
    $$PWD/io/labelmeformat.h \
    $$PWD/io/labelstudioformat.h \
    $$PWD/io/maskformat.h \
    $$PWD/io/maskpaint.h \
    $$PWD/io/maskpolygons.h \
    $$PWD/io/modelanswers.h \
    $$PWD/io/motformat.h \
    $$PWD/io/parallelfor.h \
    $$PWD/io/scalabelformat.h \
    $$PWD/io/splitplanner.h \
    $$PWD/io/vlmdataset.h \
    $$PWD/io/vlmformat.h \
    $$PWD/io/vlmmodels.h \
    $$PWD/io/vlmquestions.h \
    $$PWD/io/vlmrecords.h \
    $$PWD/io/vlmsyntax.h \
    $$PWD/io/vlmtalks.h \
    $$PWD/io/vocformat.h \
    $$PWD/io/yoloformat.h \
    $$PWD/mcp/mcpaccess.h \
    $$PWD/mcp/mcphost.h \
    $$PWD/mcp/mcphttp.h \
    $$PWD/mcp/mcpserver.h \
    $$PWD/mcp/mcpstdio.h \
    $$PWD/mcp/mcptools.h \
    $$PWD/mcp/mcptools_p.h \
    $$PWD/trackers/cvimageconvert.h \
    $$PWD/trackers/detectionlinker.h \
    $$PWD/trackers/objecttracker.h \
    $$PWD/trackers/trackcontroller.h \
    $$PWD/ui/aboutdialog.h \
    $$PWD/ui/actionregistry.h \
    $$PWD/ui/agentsdialog.h \
    $$PWD/ui/annotationgraphicsview.h \
    $$PWD/ui/branding.h \
    $$PWD/ui/canvasutil.h \
    $$PWD/ui/classeditdialog.h \
    $$PWD/ui/classpicker.h \
    $$PWD/ui/comparedialog.h \
    $$PWD/ui/datasetcheckdialog.h \
    $$PWD/ui/datasetsummarydialog.h \
    $$PWD/ui/datasetwizard.h \
    $$PWD/ui/draftsdialog.h \
    $$PWD/ui/exportdatasetdialog.h \
    $$PWD/ui/fieldspanel.h \
    $$PWD/ui/findtracksdialog.h \
    $$PWD/ui/followdialog.h \
    $$PWD/ui/framelistpanel.h \
    $$PWD/ui/framenavigator.h \
    $$PWD/ui/imageadjustpanel.h \
    $$PWD/ui/imageclasspanel.h \
    $$PWD/ui/importdatasetdialog.h \
    $$PWD/ui/labelpanel.h \
    $$PWD/ui/mediapanel.h \
    $$PWD/ui/mistakesdialog.h \
    $$PWD/ui/modelmanagerdialog.h \
    $$PWD/ui/multipointshapeitem.h \
    $$PWD/ui/outlinedialog.h \
    $$PWD/ui/predictionpanel.h \
    $$PWD/ui/preferencesdialog.h \
    $$PWD/ui/progressrunner.h \
    $$PWD/ui/recentpaths.h \
    $$PWD/ui/rectshapeitem.h \
    $$PWD/ui/reviewbar.h \
    $$PWD/ui/runonwidget.h \
    $$PWD/ui/shapetablepanel.h \
    $$PWD/ui/shortcutsdialog.h \
    $$PWD/ui/similardialog.h \
    $$PWD/ui/statusinfo.h \
    $$PWD/ui/textpanel.h \
    $$PWD/ui/theme.h \
    $$PWD/ui/trackpanel.h \
    $$PWD/ui/trainingwordsdialog.h \
    $$PWD/ui/trainwindow.h \
    $$PWD/ui/vertexhandle.h \
    $$PWD/ui/welcomeoverlay.h

FORMS += \
    $$PWD/picannotate.ui

}

win32: LIBS += -ldwmapi

# Qt 6.11.0 uses an instruction of Apple's chips whose header it does not include, which
# compilers since Xcode 26 no longer forgive.
macx {
    # Qt could also build for Intel Macs, but ONNX Runtime no longer does.
    QMAKE_APPLE_DEVICE_ARCHS = arm64
    QMAKE_CXXFLAGS += -include arm_acle.h
}

win32-g++ {
    # MinGW cannot link the MSVC OpenCV below (different C++ ABI); it needs an
    # OpenCV built with the same compiler. docs/BUILDING_MINGW.md shows how to
    # build one from C:/OpenCV/sources. Point at it with OPENCV_MINGW_DIR, as an
    # environment variable or a qmake argument.
    isEmpty(OPENCV_MINGW_DIR): OPENCV_MINGW_DIR = $$(OPENCV_MINGW_DIR)
    isEmpty(OPENCV_MINGW_DIR): OPENCV_MINGW_DIR = C:/OpenCV/mingw64
    !exists($$OPENCV_MINGW_DIR/include/opencv2/core.hpp): \
        error("No MinGW OpenCV at $$OPENCV_MINGW_DIR. See docs/BUILDING_MINGW.md.")
    INCLUDEPATH += $$OPENCV_MINGW_DIR/include
    # Its name ends in the version: opencv_world490, opencv_world4140.
    OPENCV_WORLD = $$files($$OPENCV_MINGW_DIR/x64/mingw/lib/libopencv_world*.dll.a)
    OPENCV_WORLD = $$basename(OPENCV_WORLD)
    OPENCV_WORLD = $$replace(OPENCV_WORLD, "^lib", "")
    OPENCV_WORLD = $$replace(OPENCV_WORLD, "\\.dll\\.a$", "")
    LIBS += -L$$OPENCV_MINGW_DIR/x64/mingw/lib -l$$first(OPENCV_WORLD)
} else: win32 {
    INCLUDEPATH += C:/OpenCV/build/include
    LIBS += -LC:/OpenCV/build/x64/vc16/lib
    CONFIG(debug, debug|release) {
        LIBS += -lopencv_world490d
    } else {
        LIBS += -lopencv_world490
    }
} else {
    # Linux and Mac: the system's OpenCV (libopencv-dev, or Homebrew's opencv), or one
    # that tools/package/opencv.sh made and PKG_CONFIG_PATH leads to. Only the parts the
    # app uses are linked, as the package lists every module there is.
    !system(pkg-config --exists opencv4): \
        error("OpenCV was not found. On Ubuntu: sudo apt install libopencv-dev pkg-config. On a Mac: brew install opencv pkgconf")
    QMAKE_CXXFLAGS += $$system(pkg-config --cflags opencv4)
    OPENCV_LIB_DIR = $$system(pkg-config --variable=libdir opencv4)
    LIBS += -L$$OPENCV_LIB_DIR -lopencv_dnn -lopencv_videoio -lopencv_video \
            -lopencv_imgcodecs -lopencv_imgproc -lopencv_core
}

# ---------------------------------------------------------------------------
# ONNX Runtime — optional.
#
# SAM and CLIP need it: their graphs use dynamic shapes and ops (GridSample,
# ScatterND) that OpenCV's DNN module does not implement, and so does the text
# reader. YOLO runs through it too, about three times as fast as through
# cv::dnn, which takes over in a build without it.
#
# The dependency is optional on purpose. Without it the project still builds and
# every ORT-backed feature reports why it is unavailable instead of vanishing —
# a fresh clone compiles before anyone has downloaded a 30MB SDK.
#
# Point it at an unpacked release (onnxruntime-win-x64-<version>, -linux-x64-,
# -osx-arm64-; 1.24.4 or later), either by setting an ONNXRUNTIME_DIR environment
# variable or by passing it to qmake:
#     qmake ONNXRUNTIME_DIR=C:/onnxruntime
#
# Graphics cards need nothing here: their parts are libraries of their own, which
# the program loads from its folder gpu/ (see PicAnnotate.pro and docs/GRAPHICS_CARDS.md).
# ---------------------------------------------------------------------------
isEmpty(ONNXRUNTIME_DIR): ONNXRUNTIME_DIR = $$(ONNXRUNTIME_DIR)
isEmpty(ONNXRUNTIME_DIR) {
    win32: ONNXRUNTIME_DIR = C:/onnxruntime
    else: ONNXRUNTIME_DIR = /opt/onnxruntime
}

exists($$ONNXRUNTIME_DIR/include/onnxruntime_cxx_api.h) {
    message("ONNX Runtime found at $$ONNXRUNTIME_DIR — SAM and CLIP enabled.")
    DEFINES += HAVE_ONNXRUNTIME
    INCLUDEPATH += $$ONNXRUNTIME_DIR/include
    LIBS += -L$$ONNXRUNTIME_DIR/lib -lonnxruntime
} else {
    message("ONNX Runtime not found at $$ONNXRUNTIME_DIR — building without SAM/CLIP.")
    message("  See docs/AI_SETUP.md to enable them.")
}

