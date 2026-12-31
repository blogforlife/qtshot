# Owned by Agent D. Offscreen QtTest suite for SettingsStore, PinRepo and
# PinManager/PinWindow (state machine + display transform logic).
# Real multi-monitor / DPI / global-hotkey / tray acceptance stays manual (lead).

add_executable(qtshot_tests_d
    tst_d_pin_settings.cpp
    fakes.h
)

target_include_directories(qtshot_tests_d PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(qtshot_tests_d PRIVATE
    qtshot_pin
    Qt6::Test
    Qt6::Widgets
    Qt6::Sql
    Qt6::Gui
    Qt6::Core
)

add_test(NAME d_pin_settings COMMAND qtshot_tests_d)
set_tests_properties(d_pin_settings PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    TIMEOUT 240
    LABELS "d;unit"
)
