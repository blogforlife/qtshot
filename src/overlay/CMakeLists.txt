# Owned by Agent B. Target: qtshot_overlay
# Overlay interaction, annotation host, output orchestration (ScreenshotSessionController).
# contracts/Overlay.h is listed here (and only here) so AUTOMOC generates its meta object.

set(QTSHOT_OVERLAY_SOURCES
    ${CMAKE_SOURCE_DIR}/src/contracts/Overlay.h
    SelectionGeometry.h
    SelectionGeometry.cpp
    OverlayWindow.h
    OverlayWindow.cpp
    ScreenshotSessionController.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/common/Toast.h
    ${CMAKE_SOURCE_DIR}/src/ui/common/Toast.cpp
)

add_library(qtshot_overlay STATIC ${QTSHOT_OVERLAY_SOURCES})

target_include_directories(qtshot_overlay PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_compile_features(qtshot_overlay PUBLIC cxx_std_20)
target_link_libraries(qtshot_overlay PUBLIC qtshot_canvas qtshot_platform Qt6::Widgets)

if(BUILD_TESTING AND EXISTS "${CMAKE_SOURCE_DIR}/tests/b_overlay/CMakeLists.txt")
    add_subdirectory("${CMAKE_SOURCE_DIR}/tests/b_overlay" "${CMAKE_BINARY_DIR}/tests/b_overlay")
endif()
