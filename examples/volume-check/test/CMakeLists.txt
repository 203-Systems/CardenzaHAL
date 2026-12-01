# volume-check's pure code on the computer (no ESP-IDF): the music's level and the screen.
#   cmake -S examples/volume-check/test -B <build> && cmake --build <build> && ctest --test-dir <build>
cmake_minimum_required(VERSION 3.16)
project(volume_check_test CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(main ${CMAKE_CURRENT_LIST_DIR}/../main)
add_executable(volume_check_test check.cpp ${main}/music.cpp ${main}/screen.cpp ${main}/font.cpp)
target_include_directories(volume_check_test PRIVATE ${main})
target_compile_options(volume_check_test PRIVATE -Wall -Wextra -Werror)
enable_testing()
add_test(NAME volume_check COMMAND volume_check_test ${CMAKE_CURRENT_BINARY_DIR})
