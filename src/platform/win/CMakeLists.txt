# Owned by Agent A. Target: qtshot_platform
#
# Only this file defines qtshot_platform. Other modules link it and include
# public headers as "platform/win/<Header>.h" (include root: <repo>/src).

set(QTSHOT_PLATFORM_HEADERS
    PlatformInit.h
    DpiMapper.h
    WinCaptureBackend.h
    WinDisplayEnum.h
    WinScreenService.h
    WinWindowEnumerator.h
    ClipboardService.h
    HotkeyMapping.h
    HotkeyRegistry.h
    GlobalHotkeyService.h
    AutoStartService.h
    SingleInstanceGuard.h
)

set(QTSHOT_PLATFORM_SOURCES
    PlatformInit.cpp
    DpiMapper.cpp
    WinCaptureBackend.cpp
    WinDisplayEnum.cpp
    WinScreenService.cpp
    WinWindowEnumerator.cpp
    ClipboardService.cpp
    HotkeyMapping.cpp
    HotkeyRegistry.cpp
    GlobalHotkeyService.cpp
    AutoStartService.cpp
    SingleInstanceGuard.cpp
)

add_library(qtshot_platform STATIC ${QTSHOT_PLATFORM_HEADERS} ${QTSHOT_PLATFORM_SOURCES})

# In the real build QTSHOT_SOURCE_ROOT == CMAKE_SOURCE_DIR (the repository
# root). The variable only exists so the same CMakeLists can be compiled in an
# isolated probe build while other modules are still being written.
if(NOT DEFINED QTSHOT_SOURCE_ROOT)
    set(QTSHOT_SOURCE_ROOT "${CMAKE_SOURCE_DIR}")
endif()

target_include_directories(qtshot_platform PUBLIC ${QTSHOT_SOURCE_ROOT}/src)

target_compile_features(qtshot_platform PUBLIC cxx_std_20)

target_link_libraries(qtshot_platform
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        user32
        gdi32
        shell32
        advapi32
        dwmapi
)

# Agent A's tests live in tests/a_platform (owned by Agent A). The repository
# root CMakeLists does not add a tests/ directory, so this module registers its
# own tests with CTest. If the lead later adds tests/a_platform from the root,
# remove this block (adding the same subdirectory twice is a CMake error).
option(QTSHOT_PLATFORM_BUILD_TESTS "Build Agent A platform tests" ON)
if(QTSHOT_PLATFORM_BUILD_TESTS
   AND EXISTS "${QTSHOT_SOURCE_ROOT}/tests/a_platform/CMakeLists.txt")
    add_subdirectory("${QTSHOT_SOURCE_ROOT}/tests/a_platform"
                     "${CMAKE_BINARY_DIR}/tests/a_platform")
endif()
