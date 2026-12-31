# Owned by Agent C. Target: qtshot_canvas
# Canvas: annotation document/interaction, compositing and PNG/JPEG output.

set(QTSHOT_CANVAS_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/../contracts/Canvas.h
    AnnotationController.cpp
    AnnotationText.cpp
    AnnotationTypes.cpp
    ../compositing/Compositor.cpp
    ../compositing/ImageEncoder.cpp
    ../output/ImageOutputService.cpp
    ../output/OutputController.cpp
    ../output/OutputPaths.cpp
    ../ui/annotation/AnnotationCanvas.cpp
    ../ui/annotation/AnnotationToolBar.cpp
)

add_library(qtshot_canvas STATIC ${QTSHOT_CANVAS_SOURCES})

target_include_directories(qtshot_canvas PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

# qtshot_platform (owned by Agent A) provides IClipboardService.
target_link_libraries(qtshot_canvas PUBLIC Qt6::Widgets qtshot_platform Qt6::Gui Qt6::Core)

if(BUILD_TESTING AND EXISTS "${CMAKE_SOURCE_DIR}/tests/c_canvas/CMakeLists.txt")
    add_subdirectory("${CMAKE_SOURCE_DIR}/tests/c_canvas" "${CMAKE_BINARY_DIR}/tests/c_canvas")
endif()
