# C 号 Agent：Canvas（标注、合成与输出）测试
if(NOT TARGET qtshot_canvas)
    message(FATAL_ERROR "tests/c_canvas 需要先定义 qtshot_canvas 目标")
endif()

find_package(Qt6 REQUIRED COMPONENTS Test)

add_executable(tst_canvas tst_canvas.cpp)
target_link_libraries(tst_canvas PRIVATE qtshot_canvas Qt6::Test)

add_test(NAME tst_canvas COMMAND tst_canvas)
set_tests_properties(tst_canvas PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 240)
