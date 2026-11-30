cmake_minimum_required(VERSION 3.10)
project(Launcher_quazip)

# Builds quazip (../quazip, upstream's repository as a submodule, unmodified) the way the
# Launcher uses it: its own shared library, with the Qt the Launcher is built with, from Qt 5.6
# up. Upstream's own build files are not used: they need a newer CMake than the oldest build
# image has, name the library differently and pick the Qt themselves.

find_package(ZLIB REQUIRED)
find_package(${Launcher_QT} COMPONENTS Core REQUIRED)

set(QUAZIP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../quazip/quazip")

# The archive, file and directory classes. Left out: JlCompress and what comes with it
# (JlOptions, QuaCompress, QuaExtract), which the Launcher doesn't use; launcher/ZipFiles.h
# does that part.
set(QUAZIP_SRC
    ${QUAZIP_DIR}/ioapi.h
    ${QUAZIP_DIR}/minizip_crypt.h
    ${QUAZIP_DIR}/qioapi.cpp
    ${QUAZIP_DIR}/quaadler32.cpp
    ${QUAZIP_DIR}/quaadler32.h
    ${QUAZIP_DIR}/quachecksum32.cpp
    ${QUAZIP_DIR}/quachecksum32.h
    ${QUAZIP_DIR}/quacrc32.cpp
    ${QUAZIP_DIR}/quacrc32.h
    ${QUAZIP_DIR}/quagzipfile.cpp
    ${QUAZIP_DIR}/quagzipfile.h
    ${QUAZIP_DIR}/quaziodevice.cpp
    ${QUAZIP_DIR}/quaziodevice.h
    ${QUAZIP_DIR}/quazip.cpp
    ${QUAZIP_DIR}/quazip.h
    ${QUAZIP_DIR}/quazip_global.h
    ${QUAZIP_DIR}/quazip_qt_compat.h
    ${QUAZIP_DIR}/quazip_textcodec.cpp
    ${QUAZIP_DIR}/quazip_textcodec.h
    ${QUAZIP_DIR}/quazipdir.cpp
    ${QUAZIP_DIR}/quazipdir.h
    ${QUAZIP_DIR}/quazipfile.cpp
    ${QUAZIP_DIR}/quazipfile.h
    ${QUAZIP_DIR}/quazipfileinfo.cpp
    ${QUAZIP_DIR}/quazipfileinfo.h
    ${QUAZIP_DIR}/quazipnewinfo.cpp
    ${QUAZIP_DIR}/quazipnewinfo.h
    ${QUAZIP_DIR}/unzip.c
    ${QUAZIP_DIR}/unzip.h
    ${QUAZIP_DIR}/zip.c
    ${QUAZIP_DIR}/zip.h
)

# File name and comment codecs: QTextCodec in Qt 5. Qt 6 has it only in its Core5Compat module,
# which we don't use; without it quazip uses QStringConverter (UTF-8, UTF-16, UTF-32, Latin-1
# and the system's encoding).
if(Launcher_QT_VERSION_MAJOR STREQUAL "5")
    set(QUAZIP_CAN_USE_QTEXTCODEC TRUE)
endif()
configure_file(${QUAZIP_DIR}/quazip_config.h.in ${CMAKE_CURRENT_BINARY_DIR}/quazip_config.h)

if (${Launcher_QT}_POSITION_INDEPENDENT_CODE)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

add_library(Launcher_quazip SHARED ${QUAZIP_SRC})
target_include_directories(Launcher_quazip PUBLIC "${QUAZIP_DIR}" "${CMAKE_CURRENT_BINARY_DIR}" PRIVATE ${ZLIB_INCLUDE_DIRS})
target_link_libraries(Launcher_quazip ${Launcher_QT}::Core ${ZLIB_LIBRARIES})
target_compile_definitions(Launcher_quazip PRIVATE "-DQUAZIP_BUILD")
set_target_properties(Launcher_quazip PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN 1)
# quazip writes zlib's z_const, which zlib has since 1.2.5.2. The Windows images' zlib is
# 1.2.3, whose buffers are never const: there it is nothing.
if(ZLIB_VERSION_STRING VERSION_LESS "1.2.5.2")
    target_compile_definitions(Launcher_quazip PRIVATE "z_const=")
endif()

# quazip uses two Qt macros that Qt 5.6 doesn't have yet. OldQt.h defines them where they are
# missing, and goes in front of every C++ file that sees quazip's headers, ours included.
target_compile_options(Launcher_quazip PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:-include;${CMAKE_CURRENT_SOURCE_DIR}/OldQt.h>")

install(
    TARGETS Launcher_quazip
    RUNTIME DESTINATION ${LIBRARY_DEST_DIR}
    LIBRARY DESTINATION ${LIBRARY_DEST_DIR}
)
