# Agent A (Platform) tests. Registered from src/platform/win/CMakeLists.txt:
# the repository root CMakeLists does not add a tests/ directory itself.

find_package(Qt6 6.8 REQUIRED COMPONENTS Test)

# QTest executables (console programs).
function(qtshot_add_platform_qtest target source)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE qtshot_platform Qt6::Test)
    set_target_properties(${target} PROPERTIES AUTOMOC ON)
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        TIMEOUT 180)
endfunction()

qtshot_add_platform_qtest(tst_hotkeys tst_hotkeys.cpp)
qtshot_add_platform_qtest(tst_mapping tst_mapping.cpp)
qtshot_add_platform_qtest(tst_winservices tst_winservices.cpp)

# Plain executable (no QCoreApplication at all) exercising the documented
# "not initialized" failure paths. It never touches the real Run key.
add_executable(tst_noapp tst_noapp.cpp)
target_link_libraries(tst_noapp PRIVATE qtshot_platform)
add_test(NAME tst_noapp COMMAND tst_noapp)
set_tests_properties(tst_noapp PROPERTIES TIMEOUT 60)
