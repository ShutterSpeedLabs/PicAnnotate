# What every test program shares: the app's files as a library, built once by
# applib/, and the settings they were built with.

TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle

# The same settings as the library, without compiling its files again.
CONFIG += app_library_only
include(../app.pri)

win32: CONFIG(debug, debug|release): APPLIB_DIR = $$OUT_PWD/../applib/debug
else: win32: APPLIB_DIR = $$OUT_PWD/../applib/release
else: APPLIB_DIR = $$OUT_PWD/../applib
LIBS = -L$$APPLIB_DIR -lapplib $$LIBS
win32-g++|unix: PRE_TARGETDEPS += $$APPLIB_DIR/libapplib.a

# applib/ also holds the window's generated header.
INCLUDEPATH += $$PWD $$OUT_PWD/../applib
DEPENDPATH += $$PWD/..

# Where the project and the test data are; testpaths.h turns it into paths.
DEFINES += TEST_PROJECT_DIR=\\\"$$clean_path($$PWD/..)\\\"
