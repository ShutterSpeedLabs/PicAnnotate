include(../test.pri)
TARGET = test_inference
SOURCES += inference_main.cpp
RESOURCES += ../../resources.qrc
exists($$PWD/../../bundled-models/bundled_models.qrc) {
    RESOURCES += ../../bundled-models/bundled_models.qrc
    CONFIG += resources_big
}
