cmake_minimum_required(VERSION 3.24)

project(QtShot VERSION 0.1.0 LANGUAGES CXX)

# This machine's MSVC 14.44 STL has five corrupted comparison tokens `<= >` in
# __msvc_string_view.hpp (the system installation is read-only). When that
# exact defect is detected, generate a repaired copy in the build tree and
# put it first on the include path. Healthy toolchains are never shadowed.
if(MSVC)
    # .../VC/Tools/MSVC/<version>/bin/Hostx64/x64/cl.exe -> .../<version>
    get_filename_component(_qtshot_cl_x64_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_qtshot_cl_host_dir "${_qtshot_cl_x64_dir}" DIRECTORY)
    get_filename_component(_qtshot_cl_bin_dir "${_qtshot_cl_host_dir}" DIRECTORY)
    get_filename_component(_qtshot_msvc_toolset_dir "${_qtshot_cl_bin_dir}" DIRECTORY)
    set(_qtshot_string_view_header "${_qtshot_msvc_toolset_dir}/include/__msvc_string_view.hpp")
    if(EXISTS "${_qtshot_string_view_header}")
        file(READ "${_qtshot_string_view_header}" _qtshot_string_view_text)
        string(FIND "${_qtshot_string_view_text}" "<= >" _qtshot_bad_operator_pos)
        if(NOT _qtshot_bad_operator_pos EQUAL -1)
            string(REPLACE "<= >" "<=>" _qtshot_string_view_fixed "${_qtshot_string_view_text}")
            set(_qtshot_msvc_compat_dir "${CMAKE_BINARY_DIR}/msvc_stl_compat")
            file(MAKE_DIRECTORY "${_qtshot_msvc_compat_dir}")
            file(WRITE "${_qtshot_msvc_compat_dir}/__msvc_string_view.hpp" "${_qtshot_string_view_fixed}")
            include_directories(BEFORE "${_qtshot_msvc_compat_dir}")
            message(STATUS "QtShot: applied local MSVC STL string_view compatibility header")
        endif()
    endif()
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Sql Test)

if(MSVC)
    add_compile_options(/utf-8 /permissive- /Zc:__cplusplus /EHsc)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

add_compile_definitions(QTSHOT_VERSION="${PROJECT_VERSION}")

# Each module owns its CMakeLists and target. The lead-owned app directory wires them.
foreach(module_dir
        src/platform/win
        src/annotation
        src/overlay
        src/pin
        src/app)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${module_dir}/CMakeLists.txt")
        add_subdirectory("${module_dir}")
    endif()
endforeach()

# Guard against accidentally bringing the forbidden network module into the app.
get_directory_property(QTSHOT_LINK_LIBRARIES DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" LINK_LIBRARIES)
if("Qt6::Network" IN_LIST QTSHOT_LINK_LIBRARIES)
    message(FATAL_ERROR "Qt6::Network must not be linked by QtShot")
endif()
