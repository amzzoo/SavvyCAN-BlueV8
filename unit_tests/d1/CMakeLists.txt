cmake_minimum_required(VERSION 3.21)
project(BlueV8D1Regression LANGUAGES CXX)

# Standalone target: does not change SavvyCAN's application build or require hardware.
# The existing CANConnection constructor uses moveToThread's Qt 6.7 bool return.
find_package(Qt6 6.7 REQUIRED COMPONENTS Core Test SerialBus)
find_package(Threads REQUIRED)
set(CMAKE_AUTOMOC ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(BLUEV8_ASAN_UBSAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(BLUEV8_TSAN "Enable ThreadSanitizer (separate build)" OFF)
if(BLUEV8_ASAN_UBSAN AND BLUEV8_TSAN)
    message(FATAL_ERROR "ASan and TSan require separate builds")
endif()
if((BLUEV8_ASAN_UBSAN OR BLUEV8_TSAN) AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    message(FATAL_ERROR "These sanitizer options require Clang/GCC; use a plain build with MSVC")
endif()

get_filename_component(SAVVYCAN_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
add_executable(bluev8_d1_qt
    tst_d1_qt.cpp
    "${SAVVYCAN_ROOT}/connections/canconnection.cpp"
    "${SAVVYCAN_ROOT}/connections/canconnection.h"
    "${SAVVYCAN_ROOT}/connections/canconmanager.cpp"
    "${SAVVYCAN_ROOT}/connections/canconmanager.h"
    "${SAVVYCAN_ROOT}/connections/canconnectionmodel.cpp"
    "${SAVVYCAN_ROOT}/connections/canconnectionmodel.h"
    "${SAVVYCAN_ROOT}/connections/canbus.cpp"
    "${SAVVYCAN_ROOT}/connections/canbus.h"
)
target_include_directories(bluev8_d1_qt PRIVATE "${SAVVYCAN_ROOT}")
target_link_libraries(bluev8_d1_qt PRIVATE Qt6::Core Qt6::Test Qt6::SerialBus Threads::Threads)
if(BLUEV8_ASAN_UBSAN)
    target_compile_options(bluev8_d1_qt PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(bluev8_d1_qt PRIVATE -fsanitize=address,undefined)
elseif(BLUEV8_TSAN)
    target_compile_options(bluev8_d1_qt PRIVATE -fsanitize=thread -fno-omit-frame-pointer)
    target_link_options(bluev8_d1_qt PRIVATE -fsanitize=thread)
endif()
enable_testing()
add_test(NAME bluev8_d1_qt COMMAND bluev8_d1_qt
    -o "qt-test.txt,txt" -o "qt-test.xml,junitxml")
set_tests_properties(bluev8_d1_qt PROPERTIES TIMEOUT 90)
