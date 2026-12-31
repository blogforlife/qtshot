# Owned by Agent D. Target: qtshot_pin
# Pin windows, pin history (SQLite + PNG), settings store and settings dialog.

set(QTSHOT_PIN_SOURCES
    PinRecord.h
    PinWindow.h
    PinWindow.cpp
    PinRepo.h
    PinRepo.cpp
    PinManager.h
    PinManager.cpp
    ../settings/SettingsStore.h
    ../settings/SettingsStore.cpp
    ../settings/SettingsDialog.h
    ../ui/settings/SettingsDialog.cpp
)

add_library(qtshot_pin STATIC ${QTSHOT_PIN_SOURCES})

# Public include roots: consumers may use
#   #include "settings/SettingsStore.h"
#   #include "settings/SettingsDialog.h"
#   #include "pin/PinManager.h"
#   #include "pin/PinWindow.h"
#   #include "contracts/Types.h"
target_include_directories(qtshot_pin PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src/settings
)

# qtshot_canvas (Agent C) provides ImageOutputService; qtshot_platform (Agent A)
# is linked through it. If a sibling target has not been created yet, CMake
# treats the name as a plain library and the static library still archives.
target_link_libraries(qtshot_pin PUBLIC
    qtshot_canvas
    qtshot_platform
    Qt6::Widgets
    Qt6::Sql
    Qt6::Gui
    Qt6::Core
)

if(BUILD_TESTING AND EXISTS "${CMAKE_SOURCE_DIR}/tests/d_pin_settings/CMakeLists.txt")
    add_subdirectory("${CMAKE_SOURCE_DIR}/tests/d_pin_settings" "${CMAKE_BINARY_DIR}/tests/d_pin_settings")
endif()
