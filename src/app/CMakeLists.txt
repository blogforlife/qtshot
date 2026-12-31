# Owned by Lead. Executable target: QtShot
# App layer: main, tray/lifecycle controller, icon and first-run onboarding.

set(QTSHOT_APP_SOURCES
    ${CMAKE_SOURCE_DIR}/src/contracts/AppPaths.h
    main.cpp
    AppController.h
    AppController.cpp
    AppIcon.h
    AppIcon.cpp
    OnboardingDialog.h
    OnboardingDialog.cpp
)

add_executable(qtshot_app WIN32 ${QTSHOT_APP_SOURCES})

target_include_directories(qtshot_app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/pin
    ${CMAKE_SOURCE_DIR}/src/settings
)

target_link_libraries(qtshot_app PRIVATE
    qtshot_platform
    qtshot_canvas
    qtshot_overlay
    qtshot_pin
    Qt6::Widgets
    Qt6::Gui
    Qt6::Core
)

set_target_properties(qtshot_app PROPERTIES
    OUTPUT_NAME "QtShot"
)
