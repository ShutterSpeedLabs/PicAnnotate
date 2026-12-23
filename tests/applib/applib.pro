# Everything of the app but main.cpp as a library, for the tests to link.
TEMPLATE = lib
CONFIG += staticlib
TARGET = applib
include(../../app.pri)

# ui_picannotate.h, where the window tests can find it too.
UI_DIR = $$OUT_PWD

# Makes building the tests several times faster.
CONFIG += precompile_header
PRECOMPILED_HEADER = $$PWD/applib_pch.h
