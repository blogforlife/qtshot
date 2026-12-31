# Owned by Agent B. Offscreen-testable overlay state machine and geometry tests.

add_executable(tst_b_overlay
    tst_b_overlay.cpp
    fakes.h
)

target_include_directories(tst_b_overlay PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(tst_b_overlay PRIVATE qtshot_overlay Qt6::Test)

add_test(NAME b_overlay COMMAND tst_b_overlay)
set_tests_properties(b_overlay PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    TIMEOUT 60
)
