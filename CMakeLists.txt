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
  src/costs.cpp
  src/sim_broker.cpp
  src/backtester.cpp
  src/tiger/tiger_rules.cpp
  src/tiger/bar_compare.cpp
  src/trader/trader.cpp
)
target_include_directories(core PUBLIC src)

add_executable(check_data src/check_data_main.cpp)
target_link_libraries(check_data PRIVATE core)

add_executable(backtest src/backtest_main.cpp)
target_link_libraries(backtest PRIVATE core)

enable_testing()
add_executable(test_data tests/test_data.cpp)
target_link_libraries(test_data PRIVATE core)
add_test(NAME data COMMAND test_data)

add_executable(test_strategy tests/test_strategy.cpp)
target_link_libraries(test_strategy PRIVATE core)
add_test(NAME strategy COMMAND test_strategy)

add_executable(test_backtest tests/test_backtest.cpp)
target_link_libraries(test_backtest PRIVATE core)
add_test(NAME backtest COMMAND test_backtest)

add_executable(test_trader tests/test_trader.cpp)
target_link_libraries(test_trader PRIVATE core)
target_compile_definitions(test_trader PRIVATE PROJECT_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME trader COMMAND test_trader)

add_executable(test_tiger tests/test_tiger.cpp)
target_link_libraries(test_tiger PRIVATE core)
target_compile_definitions(test_tiger PRIVATE PROJECT_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME tiger COMMAND test_tiger)

# ---- Tiger read-only client (needs the Tiger SDK; skipped cleanly if it is not set up) ----
# Run tools/setup_tiger_sdk.ps1 once to create third_party/. Everything above builds without it.
set(TIGER_SDK_DIR "${CMAKE_SOURCE_DIR}/third_party/tiger" CACHE PATH "Folder with include/ and lib/{Debug,Release}")
set(TIGER_BOOST_INCLUDE "${CMAKE_SOURCE_DIR}/third_party/vcpkg_installed/x64-windows/include" CACHE PATH "Folder containing boost/")
if(WIN32 AND EXISTS "${TIGER_SDK_DIR}/include/tigerapi/quote_client.h" AND EXISTS "${TIGER_BOOST_INCLUDE}/boost/optional.hpp")
  set(TIGER_LIBS "${TIGER_SDK_DIR}/lib")
  add_library(tiger_reader src/tiger/tiger_reader.cpp src/tiger/tiger_orders.cpp)
  # SYSTEM: warnings inside the SDK's own headers are not ours to fix.
  target_include_directories(tiger_reader SYSTEM PUBLIC "${TIGER_SDK_DIR}/include" "${TIGER_BOOST_INCLUDE}")
  target_link_libraries(tiger_reader PUBLIC core
    debug "${TIGER_LIBS}/Debug/openapi-cpp-sdk.lib" optimized "${TIGER_LIBS}/Release/openapi-cpp-sdk.lib"
    debug "${TIGER_LIBS}/Debug/cpprest_2_10d.lib" optimized "${TIGER_LIBS}/Release/cpprest_2_10.lib")
  # The SDK headers say 'using namespace std', which clashes with Windows' 'byte' type; this switches off std::byte.
  target_compile_definitions(tiger_reader PRIVATE _HAS_STD_BYTE=0)
  # The SDK's bundled cpprest headers use an STL feature MSVC marks deprecated; harmless, silence it.
  target_compile_definitions(tiger_reader PUBLIC _SILENCE_STDEXT_ARR_ITERS_DEPRECATION_WARNING _CRT_SECURE_NO_WARNINGS)
  add_executable(tiger_check src/tiger_check_main.cpp)
  target_link_libraries(tiger_check PRIVATE tiger_reader)
  add_executable(paper_trader src/paper_trader_main.cpp)
  target_link_libraries(paper_trader PRIVATE tiger_reader)
  add_custom_command(TARGET paper_trader POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${TIGER_LIBS}/$<IF:$<CONFIG:Debug>,Debug,Release>" "$<TARGET_FILE_DIR:paper_trader>")
  # The SDK is a DLL and needs its helper DLLs next to the exe.
  add_custom_command(TARGET tiger_check POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${TIGER_LIBS}/$<IF:$<CONFIG:Debug>,Debug,Release>" "$<TARGET_FILE_DIR:tiger_check>")
else()
  message(STATUS "Tiger SDK not set up: skipping tiger_check (see tools/setup_tiger_sdk.ps1)")
endif()
