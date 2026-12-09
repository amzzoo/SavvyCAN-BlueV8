cmake_minimum_required(VERSION 3.21)
project(BlueV8D2Fake LANGUAGES C CXX)
find_package(Qt6 6.7 REQUIRED COMPONENTS Core Test SerialBus Widgets SerialPort Network PrintSupport Qml)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOUIC_SEARCH_PATHS "${CMAKE_CURRENT_SOURCE_DIR}/../../ui")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(ROOT "../.." ABSOLUTE)
set(PCAN_BASIC_INCLUDE_DIR "" CACHE PATH "Official SDK Include directory")
if(NOT EXISTS "${PCAN_BASIC_INCLUDE_DIR}/PCANBasic.h")
    message(FATAL_ERROR "PCAN_BASIC_INCLUDE_DIR must contain the unmodified official PCANBasic.h")
endif()
# Compile the verbatim production importer and its existing FD helpers, with real Qt.
# Other import formats are outside this focused executable; the app builds the entire file.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ROOT}/framefileio.cpp")
file(READ "${ROOT}/framefileio.cpp" IMPORT_SOURCE)
string(FIND "${IMPORT_SOURCE}" "//PCAN TRC 2.x" START)
string(FIND "${IMPORT_SOURCE}" "//supporting two styles now" END)
math(EXPR LENGTH "${END}-${START}")
string(SUBSTRING "${IMPORT_SOURCE}" ${START} ${LENGTH} IMPORT_METHODS)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/trc_import.cpp"
    "#include \"framefileio.h\"\n#include <cmath>\n#include <limits>\n${IMPORT_METHODS}")
set(D2_PRODUCTION_SOURCES
    "${ROOT}/connections/pcandiagnostics.cpp" "${ROOT}/connections/pcandiagnostics.h"
    "${ROOT}/connections/pcanbasicconnection.cpp" "${ROOT}/connections/pcanbasicconnection.h" "${ROOT}/bus_protocols/diagnosticids.h"
    "${ROOT}/connections/pcansendsink.cpp" "${ROOT}/connections/pcansendsink.h" "${ROOT}/connections/sendticket.h"
    # Issue #4 7516969432: the send session's diagnostics record.
    "${ROOT}/connections/jsonllog.cpp" "${ROOT}/connections/jsonllog.h" "${ROOT}/bus_protocols/diagnosticnotes.h"
    # Issue #4 audit 7514603428: ISO-TP and OBD-II over the send session (request/answer loop).
    "${ROOT}/bus_protocols/isotp_handler.cpp" "${ROOT}/bus_protocols/isotp_handler.h"
    "${ROOT}/bus_protocols/obd2_poller.cpp" "${ROOT}/bus_protocols/obd2_poller.h"
    "${ROOT}/bus_protocols/uds_handler.cpp" "${ROOT}/bus_protocols/uds_handler.h" # issue #4 7522133770: answer attribution
    "${ROOT}/bus_protocols/obd2_pids.cpp" "${ROOT}/bus_protocols/obd2_pids.h"
    "${ROOT}/canfilter.cpp" "${ROOT}/canfilter.h"
    "${ROOT}/sendsessionwindow.cpp" "${ROOT}/sendsessionwindow.h"
    "${ROOT}/connections/canconnection.cpp" "${ROOT}/connections/canconnection.h"
    "${ROOT}/connections/canconmanager.cpp" "${ROOT}/connections/canconmanager.h"
    "${ROOT}/connections/canconnectionmodel.cpp" "${ROOT}/connections/canconnectionmodel.h"
    "${ROOT}/connections/canbus.cpp" "${ROOT}/connections/canbus.h"
    "${ROOT}/connections/connectionwindow.cpp" "${ROOT}/connections/connectionwindow.h"
    "${ROOT}/connections/newconnectiondialog.cpp" "${ROOT}/connections/newconnectiondialog.h"
    # The real dialog references these discovery functions. As in the app's
    # USE_LIBUSB=OFF validation build, no libusb/device discovery is enabled.
    "${ROOT}/connections/picoflexray.cpp" "${ROOT}/connections/picoflexray.h"
    "${ROOT}/connections/picoflexrayparser.cpp" "${ROOT}/connections/picoflexrayparser.h"
    "${ROOT}/helpwindow.cpp" "${ROOT}/helpwindow.h"
    # Issue #2 preflight: runtime discovery, system checks and the readiness panel.
    "${ROOT}/connections/pcanruntime.cpp" "${ROOT}/connections/pcanruntime.h"
    "${ROOT}/systemreadiness.cpp" "${ROOT}/systemreadiness.h"
    "${ROOT}/readinesspanel.cpp" "${ROOT}/readinesspanel.h"
    # Issue #2 System Load sampler, main-window bar and health.jsonl field.
    "${ROOT}/systemload.cpp" "${ROOT}/systemload.h" "${ROOT}/systemloadstate.h"
    # Issue #2 session check after Stop.
    "${ROOT}/sessionacceptance.cpp" "${ROOT}/sessionacceptance.h"
    "${ROOT}/capturesessionspanel.cpp" "${ROOT}/capturesessionspanel.h"
    "${ROOT}/sessionzip.cpp" "${ROOT}/sessionzip.h"
    "${ROOT}/r2client.cpp" "${ROOT}/r2client.h" "${ROOT}/r2upload.cpp" "${ROOT}/r2upload.h"
    "${ROOT}/r2dialogs.cpp" "${ROOT}/r2dialogs.h"
    "${ROOT}/third_party/miniz/miniz.c" "${ROOT}/third_party/miniz/miniz.h"
    "${CMAKE_CURRENT_BINARY_DIR}/trc_import.cpp")
add_executable(bluev8_d2_fake tst_pcan.cpp ${D2_PRODUCTION_SOURCES})
target_include_directories(bluev8_d2_fake PRIVATE "${ROOT}" "${CMAKE_CURRENT_SOURCE_DIR}" "${PCAN_BASIC_INCLUDE_DIR}")
target_compile_definitions(bluev8_d2_fake PRIVATE BLUEV8_NATIVE_PCAN BLUEV8_PCAN_TEST_HOOKS)
if(NOT WIN32)
    target_compile_definitions(bluev8_d2_fake PRIVATE BLUEV8_PCAN_FAKE)
endif()
target_link_libraries(bluev8_d2_fake PRIVATE Qt6::Core Qt6::Test Qt6::SerialBus Qt6::Widgets Qt6::SerialPort Qt6::Network Qt6::PrintSupport Qt6::Qml)
option(BLUEV8_ASAN_UBSAN "Instrument the actual Qt/Fake backend" OFF)
if(BLUEV8_ASAN_UBSAN)
    target_compile_options(bluev8_d2_fake PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(bluev8_d2_fake PRIVATE -fsanitize=address,undefined)
endif()
enable_testing()
add_test(NAME bluev8_d2_fake COMMAND bluev8_d2_fake
    -o "qt-test.txt,txt" -o "qt-test.xml,junitxml")
set_tests_properties(bluev8_d2_fake PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 180) # System Load on/off runs add ~20 s

# Issue #2 R2 upload: SigV4, credential seam and the uploader against an in-process fake S3.
# Issue #4 7552123787: the upload window packs a chosen folder (sessionzip), so the ZIP code is linked.
add_executable(bluev8_d2_r2 tst_r2.cpp fake_s3.h
    "${ROOT}/r2client.cpp" "${ROOT}/r2client.h" "${ROOT}/r2upload.cpp" "${ROOT}/r2upload.h"
    "${ROOT}/r2dialogs.cpp" "${ROOT}/r2dialogs.h"
    "${ROOT}/sessionzip.cpp" "${ROOT}/sessionzip.h" "${ROOT}/sessionacceptance.cpp" "${ROOT}/sessionacceptance.h"
    "${ROOT}/third_party/miniz/miniz.c" "${ROOT}/third_party/miniz/miniz.h")
target_include_directories(bluev8_d2_r2 PRIVATE "${ROOT}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(bluev8_d2_r2 PRIVATE Qt6::Core Qt6::Network Qt6::Test Qt6::Widgets)
if(BLUEV8_ASAN_UBSAN)
    target_compile_options(bluev8_d2_r2 PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(bluev8_d2_r2 PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME bluev8_d2_r2 COMMAND bluev8_d2_r2 -o "r2-qt.txt,txt" -o "r2-qt.xml,junitxml")
set_tests_properties(bluev8_d2_r2 PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 300)

# Issue #7 real R2 test (not a CTest test: it needs the maintainer's secrets and the internet; the
# workflow runs it only when asked to). Links the product upload, ZIP and session-check code as is.
add_executable(bluev8_r2_live "${ROOT}/tools/r2live/r2live.cpp"
    "${ROOT}/r2client.cpp" "${ROOT}/r2client.h" "${ROOT}/r2upload.cpp" "${ROOT}/r2upload.h"
    "${ROOT}/sessionzip.cpp" "${ROOT}/sessionzip.h" "${ROOT}/sessionacceptance.cpp" "${ROOT}/sessionacceptance.h"
    "${ROOT}/third_party/miniz/miniz.c" "${ROOT}/third_party/miniz/miniz.h")
target_include_directories(bluev8_r2_live PRIVATE "${ROOT}")
target_link_libraries(bluev8_r2_live PRIVATE Qt6::Core Qt6::Network)

# Issue #4 7515041492: the AFM input/logic and PCAN send profile (tools/profile/afm_profile.cpp).
# Off by default: not a test, not in CI. Linux only (thread CPU clocks). Fake PCAN API, offline frames.
option(BLUEV8_AFM_PROFILE "Build the issue #4 AFM/send profile tool" OFF)
if(BLUEV8_AFM_PROFILE AND NOT WIN32)
    # The segment replica runs the production JavaScript runtime, taken verbatim from the worker.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ROOT}/afm/afmsimworker.cpp")
    file(READ "${ROOT}/afm/afmsimworker.cpp" AFM_WORKER_SOURCE)
    string(FIND "${AFM_WORKER_SOURCE}" "R\"JS(" BOOT_START)
    string(FIND "${AFM_WORKER_SOURCE}" ")JS\";" BOOT_END)
    if(BOOT_START LESS 0 OR BOOT_END LESS BOOT_START)
        message(FATAL_ERROR "afm/afmsimworker.cpp: the Bootstrap raw string was not found")
    endif()
    math(EXPR BOOT_LENGTH "${BOOT_END}+4-${BOOT_START}")
    string(SUBSTRING "${AFM_WORKER_SOURCE}" ${BOOT_START} ${BOOT_LENGTH} AFM_BOOTSTRAP)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/afm_profile_bootstrap.h"
        "#pragma once\nstatic const char ProfileBootstrap[] = ${AFM_BOOTSTRAP};\n")
    add_executable(bluev8_afm_profile "${ROOT}/tools/profile/afm_profile.cpp"
        "${ROOT}/afm/afmsimworker.cpp" "${ROOT}/afm/afmsimworker.h"
        "${ROOT}/afm/afmframefilter.cpp" "${ROOT}/afm/afmframefilter.h" ${D2_PRODUCTION_SOURCES})
    target_include_directories(bluev8_afm_profile PRIVATE "${ROOT}" "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}" "${PCAN_BASIC_INCLUDE_DIR}")
    target_compile_definitions(bluev8_afm_profile PRIVATE BLUEV8_NATIVE_PCAN BLUEV8_PCAN_TEST_HOOKS BLUEV8_PCAN_FAKE)
    target_link_libraries(bluev8_afm_profile PRIVATE Qt6::Core Qt6::Test Qt6::SerialBus Qt6::Widgets
        Qt6::SerialPort Qt6::Network Qt6::PrintSupport Qt6::Qml)
endif()
