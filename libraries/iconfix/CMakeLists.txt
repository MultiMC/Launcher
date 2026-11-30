cmake_minimum_required(VERSION 3.10)
project(iconfix)

find_package(${Launcher_QT} COMPONENTS Core REQUIRED)
find_package(${Launcher_QT} COMPONENTS Widgets REQUIRED)

set(ICONFIX_SOURCES
xdgicon.h
xdgicon.cpp
internal/qhexstring_p.h
internal/qiconloader.cpp
internal/qiconloader_p.h
)

add_library(Launcher_iconfix SHARED ${ICONFIX_SOURCES})
target_include_directories(Launcher_iconfix PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} "${CMAKE_CURRENT_BINARY_DIR}" )

target_link_libraries(Launcher_iconfix ${Launcher_QT}::Core ${Launcher_QT}::Widgets)

set_target_properties(Launcher_iconfix PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN 1)
generate_export_header(Launcher_iconfix)

# Install it
install(
    TARGETS Launcher_iconfix
    RUNTIME DESTINATION ${LIBRARY_DEST_DIR}
    LIBRARY DESTINATION ${LIBRARY_DEST_DIR}
)
