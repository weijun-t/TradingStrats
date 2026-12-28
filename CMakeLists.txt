cmake_minimum_required(VERSION 3.16)
project(TradingStrats LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /permissive-)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Core code lives in a library so the CLI and the tests share it.
add_library(core
  src/date.cpp
  src/data_loader.cpp
  src/strategy.cpp
)
target_include_directories(core PUBLIC src)

add_executable(check_data src/check_data_main.cpp)
target_link_libraries(check_data PRIVATE core)

enable_testing()
add_executable(test_data tests/test_data.cpp)
target_link_libraries(test_data PRIVATE core)
add_test(NAME data COMMAND test_data)

add_executable(test_strategy tests/test_strategy.cpp)
target_link_libraries(test_strategy PRIVATE core)
add_test(NAME strategy COMMAND test_strategy)
