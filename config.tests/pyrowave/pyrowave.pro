QT -= core gui
CONFIG += console c++17
CONFIG -= app_bundle
include(dependency.pri)
macx {
    !disable-prebuilts: INCLUDEPATH += $$PWD/../../libs/mac/include
    # qtCompileTest launches qmake separately from the app. Link this probe
    # for the same architecture as the runtime being packaged.
    targetArch = $$(PYROWAVE_ARCH)
    !isEmpty(targetArch): QMAKE_APPLE_DEVICE_ARCHS = $$targetArch
}
SOURCES = main.cpp
