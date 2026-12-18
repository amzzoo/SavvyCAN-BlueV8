cmake_minimum_required(VERSION 3.21)
project(SavvyCAN VERSION 1.0 LANGUAGES C CXX)

set(QT_MIN_VERSION 6.7) # CANConnection uses the bool return of QObject::moveToThread

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC_SEARCH_PATHS ${CMAKE_CURRENT_SOURCE_DIR}/ui)

option(USE_DBUS "Enable DBus support" OFF)
option(BUILD_TESTS "Build test target" OFF)
option(BLUEV8_P1_TESTS "Build focused P1 regression tests using the production application sources" OFF)
option(BLUEV8_P1_SANITIZERS "Instrument P1 regression tests with ASan/UBSan" OFF)
option(USE_SANITIZER "Enable sanitizers for Debug builds" OFF)
option(USE_LIBUSB "pico-flexray (FlexRay over USB) support, if libusb-1.0 is found" ON)

set(SAVVYCAN_QT_COMPONENTS Core Gui PrintSupport SerialBus SerialPort Widgets Network OpenGL Qml)
if(NOT BLUEV8_P1_TESTS)
    list(APPEND SAVVYCAN_QT_COMPONENTS Help)
endif()
find_package(Qt6 ${QT_MIN_VERSION} CONFIG REQUIRED COMPONENTS ${SAVVYCAN_QT_COMPONENTS})
find_package(OpenGL REQUIRED)

if(Qt6_VERSION VERSION_LESS ${QT_MIN_VERSION})
    message(FATAL_ERROR "Qt version ${Qt6_VERSION} found, but ${QT_MIN_VERSION} or higher is required")
endif()

# Function for setting debug and sanitizer flags
function(set_debug_sanitizer_options target_name)
    if(CMAKE_BUILD_TYPE STREQUAL Debug)
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -g -O0)
        if(USE_SANITIZER)
            target_compile_options(${target_name} PRIVATE -fsanitize=address -fsanitize=undefined -fno-omit-frame-pointer)
            target_link_options(${target_name} PRIVATE -fsanitize=address -fsanitize=undefined)
        endif()
    endif()
endfunction()

if(USE_DBUS AND UNIX AND NOT APPLE)
    find_package(Qt6 ${QT_MIN_VERSION} CONFIG REQUIRED COMPONENTS DBus)
endif()

qt_standard_project_setup()

qt_add_executable(SavvyCAN WIN32 MACOSX_BUNDLE
    afm/afmlogic.cpp afm/afmlogic.h
    afm/afmrunsettings.h
    afm/afmdiagbridge.cpp afm/afmdiagbridge.h
    afm/afmsimpanel.cpp afm/afmsimpanel.h
    afm/afmframefilter.cpp afm/afmframefilter.h
    afm/afmsimworker.cpp afm/afmsimworker.h
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher.h
    third_party/monocypher/monocypher-ed25519.c third_party/monocypher/monocypher-ed25519.h
    bisectwindow.cpp bisectwindow.h
    blfhandler.cpp blfhandler.h
    croplogdialog.cpp croplogdialog.h
    bus_protocols/isotp_handler.cpp bus_protocols/isotp_handler.h bus_protocols/diagnosticnotes.h
    bus_protocols/diagnosticsettings.h bus_protocols/diagnosticids.h
    bus_protocols/handler_factory.cpp bus_protocols/handler_factory.h
    bus_protocols/isotp_message.h
    bus_protocols/j1939_handler.cpp bus_protocols/j1939_handler.h
    bus_protocols/obd2_pids.cpp bus_protocols/obd2_pids.h
    bus_protocols/obd2_poller.cpp bus_protocols/obd2_poller.h
    bus_protocols/obd2_dbc.cpp bus_protocols/obd2_dbc.h
    bus_protocols/uds_handler.cpp bus_protocols/uds_handler.h
    can_structs.cpp can_structs.h
    can_trigger_structs.h
    canbridgewindow.cpp canbridgewindow.h
    candatagrid.cpp candatagrid.h
    canfilter.cpp canfilter.h
    canframemodel.cpp canframemodel.h
    config.h
    connections/canbus.cpp connections/canbus.h
    connections/canconconst.h
    connections/canconfactory.cpp connections/canconfactory.h
    connections/canconmanager.cpp connections/canconmanager.h
    connections/canconnection.cpp connections/canconnection.h connections/sendticket.h
    connections/pcansendsink.cpp connections/pcansendsink.h
    connections/capturesettings.h
    connections/capturenaming.h
    connections/jsonllog.cpp connections/jsonllog.h
    connections/canconnectionmodel.cpp connections/canconnectionmodel.h
    connections/canlogserver.cpp connections/canlogserver.h
    connections/canserver.cpp connections/canserver.h
    connections/picoflexray.cpp connections/picoflexray.h
    connections/picoflexrayparser.cpp connections/picoflexrayparser.h
    connections/connectionwindow.cpp connections/connectionwindow.h
    connections/gvretserial.cpp connections/gvretserial.h
    connections/lawicel_serial.cpp connections/lawicel_serial.h
    connections/mqtt_bus.cpp connections/mqtt_bus.h
    connections/newconnectiondialog.cpp connections/newconnectiondialog.h
    connections/serialbusconnection.cpp connections/serialbusconnection.h
    connections/socketcand.cpp connections/socketcand.h
    dbc/dbc_classes.cpp dbc/dbc_classes.h
    dbc/dbchandler.cpp dbc/dbchandler.h
    dbc/dbcloadsavewindow.cpp dbc/dbcloadsavewindow.h
    dbc/dbcmaineditor.cpp dbc/dbcmaineditor.h
    dbc/dbcmessageeditor.cpp dbc/dbcmessageeditor.h
    dbc/dbcnodeduplicateeditor.cpp dbc/dbcnodeduplicateeditor.h
    dbc/dbcnodeeditor.cpp dbc/dbcnodeeditor.h
    dbc/dbcnoderebaseeditor.cpp dbc/dbcnoderebaseeditor.h
    dbc/dbcsignaleditor.cpp dbc/dbcsignaleditor.h
    filterutility.cpp filterutility.h
    re/udsfirmwareuploaderwindow.cpp re/udsfirmwareuploaderwindow.h
    framefileio.cpp framefileio.h
    lognotes.cpp lognotes.h
    lognotesdialog.cpp lognotesdialog.h
    lognotespanel.cpp lognotespanel.h
    markerpresets.cpp markerpresets.h
    markerpresetsdialog.cpp markerpresetsdialog.h
    shortcutcheck.cpp shortcutcheck.h
    frameplaybackobject.cpp frameplaybackobject.h
    frameplaybackwindow.cpp frameplaybackwindow.h
    framesenderobject.cpp framesenderobject.h
    framesenderwindow.cpp framesenderwindow.h
    github/githubaccountdialog.cpp github/githubaccountdialog.h
    github/githubbrowserdialog.cpp github/githubbrowserdialog.h
    github/githubcache.cpp github/githubcache.h
    github/githubclient.cpp github/githubclient.h
    github/githubdeviceflow.cpp github/githubdeviceflow.h
    github/githubhelp.h
    github/githubsettings.cpp github/githubsettings.h
    helpwindow.cpp helpwindow.h
    jsedit.cpp jsedit.h
    main.cpp
    mainsettingsdialog.cpp mainsettingsdialog.h
    mainwindow.cpp mainwindow.h captureerrorslot.h
    buildinfo.cpp buildinfo.h # issue #22: the build number in the window title
    appupdate.cpp appupdate.h # savvycan-cap#7: the update check and download at start
    readinesspanel.cpp readinesspanel.h systemreadiness.cpp systemreadiness.h connections/capturelocation.h
    systemload.cpp systemload.h systemloadstate.h
    leftstatspanel.cpp leftstatspanel.h # issue #4 7538044052: main-window left-side statistics
    displaysettings.h # issue #15 item 7: the main window's display values
    vehiclestate.cpp vehiclestate.h # issue #4 7552123787: Vehicle State dropdowns
    sendsessionwindow.cpp sendsessionwindow.h
    bluev8settingsdialog.cpp bluev8settingsdialog.h
    capturesessionspanel.cpp capturesessionspanel.h sessionacceptance.cpp sessionacceptance.h
    sessionzip.cpp sessionzip.h third_party/miniz/miniz.c third_party/miniz/miniz.h
    r2client.cpp r2client.h r2upload.cpp r2upload.h r2dialogs.cpp r2dialogs.h
    motorcontrollerconfigwindow.cpp motorcontrollerconfigwindow.h
    mqtt/qmqtt.h
    mqtt/qmqtt_client.cpp mqtt/qmqtt_client.h mqtt/qmqtt_client_p.cpp mqtt/qmqtt_client_p.h
    mqtt/qmqtt_frame.cpp mqtt/qmqtt_frame.h
    mqtt/qmqtt_global.h
    mqtt/qmqtt_message.cpp mqtt/qmqtt_message.h mqtt/qmqtt_message_p.h
    mqtt/qmqtt_network.cpp mqtt/qmqtt_network_p.h
    mqtt/qmqtt_networkinterface.h
    mqtt/qmqtt_routedmessage.h
    mqtt/qmqtt_router.cpp mqtt/qmqtt_router.h
    mqtt/qmqtt_routesubscription.cpp mqtt/qmqtt_routesubscription.h
    mqtt/qmqtt_socket.cpp mqtt/qmqtt_socket_p.h
    mqtt/qmqtt_socketinterface.h
    mqtt/qmqtt_ssl_socket.cpp mqtt/qmqtt_ssl_socket_p.h
    mqtt/qmqtt_timer.cpp mqtt/qmqtt_timer_p.h
    mqtt/qmqtt_timerinterface.h
    mqtt/qmqtt_websocket.cpp mqtt/qmqtt_websocket_p.h
    mqtt/qmqtt_websocketiodevice.cpp mqtt/qmqtt_websocketiodevice_p.h
    pcaplite.cpp pcaplite.h
    qcpaxistickerhex.cpp qcpaxistickerhex.h
    qcustomplot.cpp qcustomplot.h
    re/dbccomparatorwindow.cpp re/dbccomparatorwindow.h
    re/discretestatewindow.cpp re/discretestatewindow.h
    re/filecomparatorwindow.cpp re/filecomparatorwindow.h
    re/flowviewwindow.cpp re/flowviewwindow.h
    re/frameinfowindow.cpp re/frameinfowindow.h
    re/fuzzingwindow.cpp re/fuzzingwindow.h
    re/graphingwindow.cpp re/graphingwindow.h
    re/isotp_interpreterwindow.cpp re/isotp_interpreterwindow.h
    re/newgraphdialog.cpp re/newgraphdialog.h
    re/rangestatewindow.cpp re/rangestatewindow.h
    re/searchwindow.cpp re/searchwindow.h
    re/sniffer/SnifferDelegate.cpp re/sniffer/SnifferDelegate.h
    re/sniffer/snifferitem.cpp re/sniffer/snifferitem.h
    re/sniffer/sniffermodel.cpp re/sniffer/sniffermodel.h
    re/sniffer/snifferwindow.cpp re/sniffer/snifferwindow.h
    re/temporalgraphwindow.cpp re/temporalgraphwindow.h
    re/udsscanwindow.cpp re/udsscanwindow.h
    re/obd2window.cpp re/obd2window.h
    scriptcontainer.cpp scriptcontainer.h
    scriptingwindow.cpp scriptingwindow.h
    signalviewerwindow.cpp signalviewerwindow.h
    simplecrypt.cpp simplecrypt.h
    triggerdialog.cpp triggerdialog.h triggerdialog.ui
    utility.cpp utility.h
    utils/HexSpinBox.h
    utils/lfqueue.h
    images.qrc icons.qrc
    ui/bisectwindow.ui ui/canbridgewindow.ui ui/candatagrid.ui ui/connectionwindow.ui ui/dbccomparatorwindow.ui ui/dbcloadsavewindow.ui ui/dbcmaineditor.ui ui/dbcmessageeditor.ui ui/dbcnodeduplicateeditor.ui ui/dbcnodeeditor.ui ui/dbcnoderebaseeditor.ui ui/dbcsignaleditor.ui ui/discretestatewindow.ui ui/filecomparatorwindow.ui ui/udsfirmwareuploaderwindow.ui ui/flowviewwindow.ui ui/frameinfowindow.ui ui/frameplaybackwindow.ui ui/framesenderwindow.ui ui/fuzzingwindow.ui ui/graphingwindow.ui ui/helpwindow.ui ui/isotp_interpreterwindow.ui ui/mainsettingsdialog.ui ui/mainwindow.ui ui/motorcontrollerconfigwindow.ui ui/newconnectiondialog.ui ui/newgraphdialog.ui ui/rangestatewindow.ui ui/scriptingwindow.ui ui/searchwindow.ui ui/signalviewerwindow.ui ui/snifferwindow.ui ui/temporalgraphwindow.ui ui/udsscanwindow.ui
)

if(APPLE)
    set(APP_ICON_MACOS "${CMAKE_CURRENT_SOURCE_DIR}/icons/SavvyIcon.icns")
    set_source_files_properties(${APP_ICON_MACOS} PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources"
    )
    target_sources(SavvyCAN PRIVATE ${APP_ICON_MACOS})
    set_target_properties(SavvyCAN PROPERTIES
        MACOSX_BUNDLE_ICON_FILE SavvyIcon.icns
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.cmake"
    )
endif()

target_include_directories(SavvyCAN PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/mqtt
    ${CMAKE_CURRENT_SOURCE_DIR}/utils
    ${CMAKE_CURRENT_SOURCE_DIR}/bus_protocols
    ${CMAKE_CURRENT_SOURCE_DIR}/connections
)

target_compile_definitions(SavvyCAN PRIVATE
    QCUSTOMPLOT_USE_OPENGL
)

if(CMAKE_BUILD_TYPE STREQUAL Release)
    target_compile_definitions(SavvyCAN PRIVATE QT_NO_DEBUG_OUTPUT)
endif()

set_debug_sanitizer_options(SavvyCAN)

target_link_libraries(SavvyCAN PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::PrintSupport
    Qt6::SerialBus
    Qt6::SerialPort
    Qt6::Widgets
    Qt6::Network
    Qt6::OpenGL
    Qt6::Qml # for QJSEngine
    OpenGL::GL
)

if(NOT BLUEV8_P1_TESTS)
    target_link_libraries(SavvyCAN PRIVATE Qt6::Help)
endif()

if(USE_DBUS AND UNIX AND NOT APPLE)
    target_link_libraries(SavvyCAN PRIVATE Qt6::DBus)
endif()

# libusb-1.0 for the pico-flexray connection: pkg-config first, then a plain search (vcpkg, or set
# LIBUSB_INCLUDE_DIR/LIBUSB_LIBRARY by hand). Without it, SavvyCAN builds without pico-flexray support.
if(USE_LIBUSB)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(LIBUSB QUIET IMPORTED_TARGET libusb-1.0)
    endif()
    if(LIBUSB_FOUND)
        target_link_libraries(SavvyCAN PRIVATE PkgConfig::LIBUSB)
    else()
        find_path(LIBUSB_INCLUDE_DIR libusb.h PATH_SUFFIXES libusb-1.0)
        find_library(LIBUSB_LIBRARY NAMES usb-1.0 libusb-1.0)
        if(LIBUSB_INCLUDE_DIR AND LIBUSB_LIBRARY)
            set(LIBUSB_FOUND TRUE)
            target_include_directories(SavvyCAN PRIVATE ${LIBUSB_INCLUDE_DIR})
            target_link_libraries(SavvyCAN PRIVATE ${LIBUSB_LIBRARY})
        endif()
    endif()
    if(LIBUSB_FOUND)
        target_compile_definitions(SavvyCAN PRIVATE HAVE_LIBUSB)
        message(STATUS "libusb-1.0 found: pico-flexray support enabled")
    else()
        message(STATUS "libusb-1.0 not found: pico-flexray support disabled")
    endif()
endif()

# Issue #2: the build's commit for session.json (CI: GITHUB_SHA; else git at configure time; else UNKNOWN).
# Only pcandiagnostics.cpp and buildinfo.cpp see it, so a new commit does not rebuild everything.
# Issue #22 7780720498: buildinfo.cpp also gets the CI run number, the version's suffix (V242.<number>,
# as in the installer: run_d2_windows.ps1 Get-BuildVersion); none: a local build.
set(BLUEV8_BUILD_SHA "$ENV{GITHUB_SHA}")
if(NOT BLUEV8_BUILD_SHA)
    execute_process(COMMAND git rev-parse HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                    OUTPUT_VARIABLE BLUEV8_BUILD_SHA OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
if(BLUEV8_BUILD_SHA MATCHES "^[0-9a-f]+$")
    set_source_files_properties(connections/pcandiagnostics.cpp PROPERTIES COMPILE_DEFINITIONS "BLUEV8_BUILD_SHA=\"${BLUEV8_BUILD_SHA}\"")
    set_property(SOURCE buildinfo.cpp APPEND PROPERTY COMPILE_DEFINITIONS "BLUEV8_BUILD_SHA=\"${BLUEV8_BUILD_SHA}\"")
endif()
if("$ENV{GITHUB_RUN_NUMBER}" MATCHES "^[0-9]+$")
    set_property(SOURCE buildinfo.cpp APPEND PROPERTY COMPILE_DEFINITIONS "BLUEV8_BUILD_NUMBER=\"$ENV{GITHUB_RUN_NUMBER}\"")
endif()
option(BLUEV8_NATIVE_PCAN "Build the Windows x64 native PCAN-Basic passive backend" ${WIN32})
set(PCAN_BASIC_INCLUDE_DIR "" CACHE PATH "Directory containing the official PEAK PCANBasic.h")
if(BLUEV8_NATIVE_PCAN)
    if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "Native PCAN-Basic requires Windows x64")
    endif()
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|x64)$")
        message(FATAL_ERROR "Native PCAN-Basic currently supports x64 only")
    endif()
    if(NOT EXISTS "${PCAN_BASIC_INCLUDE_DIR}/PCANBasic.h")
        message(FATAL_ERROR "Set PCAN_BASIC_INCLUDE_DIR to the official SDK Include directory")
    endif()
    target_sources(SavvyCAN PRIVATE connections/pcanbasicconnection.cpp connections/pcanbasicconnection.h connections/pcandiagnostics.cpp connections/pcandiagnostics.h connections/pcanruntime.cpp connections/pcanruntime.h)
    target_include_directories(SavvyCAN PRIVATE "${PCAN_BASIC_INCLUDE_DIR}")
    target_compile_definitions(SavvyCAN PRIVATE BLUEV8_NATIVE_PCAN)
    # QLibrary resolves the six native entry points at runtime: no import library required.
    # Place the separately licensed official x64 PCANBasic.dll beside SavvyCAN.exe.
endif()

if(WIN32)
    set_target_properties(SavvyCAN PROPERTIES WIN32_EXECUTABLE TRUE)
    target_sources(SavvyCAN PRIVATE icons/SavvyIcon.rc)
endif()

if(UNIX AND NOT APPLE)
    if(NOT DEFINED PREFIX)
        set(PREFIX "/usr/local")
    endif()
    install(TARGETS SavvyCAN RUNTIME DESTINATION ${PREFIX}/bin)
    install(FILES SavvyCAN.desktop DESTINATION ${PREFIX}/share/applications)
    install(DIRECTORY icons/hicolor DESTINATION ${PREFIX}/share/icons)
    install(DIRECTORY examples DESTINATION ${PREFIX}/share/savvycan)
    install(DIRECTORY help DESTINATION ${PREFIX}/share/savvycan)
endif()

# Issue #4 7523944624: default credentials (read-only GitHub token for the private AFM channel,
# dedicated R2 key); an ordinary build has none. Issue #21 7745437398: only encrypted ones are
# compiled in (tools/ci/seal_credentials.mjs; BuiltInCredentials in r2client.h). This repository's
# Windows CI makes the file from its Actions secrets (fork-build.yml) for the published installer.
set(BLUEV8_SEALED_CREDENTIALS_FILE "" CACHE FILEPATH "Output of tools/ci/seal_credentials.mjs")
if(BLUEV8_SEALED_CREDENTIALS_FILE)
    file(READ "${BLUEV8_SEALED_CREDENTIALS_FILE}" BLUEV8_SEALED_CREDENTIALS_HEX HEX)
    # An unencrypted file (it contains "AFM_CHANNEL") is never compiled into a public EXE.
    if(BLUEV8_SEALED_CREDENTIALS_HEX STREQUAL "" OR BLUEV8_SEALED_CREDENTIALS_HEX MATCHES "41464d5f4348414e4e454c")
        message(FATAL_ERROR "BLUEV8_SEALED_CREDENTIALS_FILE is empty or not encrypted")
    endif()
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/sealed-credentials/bluev8_sealed_credentials.h"
         "#define BLUEV8_SEALED_CREDENTIALS_HEX \"${BLUEV8_SEALED_CREDENTIALS_HEX}\"\n")
    target_include_directories(SavvyCAN PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/sealed-credentials")
    message(STATUS "BlueV8: encrypted default credentials compiled in (#21)")
endif()

install(TARGETS SavvyCAN
    BUNDLE DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(BUILD_TESTS)
    find_package(Qt6 ${QT_MIN_VERSION} CONFIG REQUIRED COMPONENTS Test)
    qt_add_executable(SavvyCAN_tests
        test/main.cpp
        test/tst_lfqueue.cpp test/tst_lfqueue.h
        test/tst_cancon.cpp test/tst_cancon.h
        connections/canconfactory.cpp connections/canconfactory.h
        connections/canconnection.cpp connections/canconnection.h connections/sendticket.h
        connections/gvretserial.cpp connections/gvretserial.h
        connections/socketcand.cpp connections/socketcand.h
        connections/canconconst.h
        connections/canbus.cpp connections/canbus.h
        utils/lfqueue.h
    )
    target_include_directories(SavvyCAN_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/mqtt
        ${CMAKE_CURRENT_SOURCE_DIR}/utils
        ${CMAKE_CURRENT_SOURCE_DIR}/bus_protocols
        ${CMAKE_CURRENT_SOURCE_DIR}/connections
    )
    target_link_libraries(SavvyCAN_tests PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::SerialBus
        Qt6::Widgets
        Qt6::Test
    )
    set_debug_sanitizer_options(SavvyCAN_tests)
    install(TARGETS SavvyCAN_tests
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endif()

if(BLUEV8_P1_TESTS)
    find_package(Qt6 ${QT_MIN_VERSION} CONFIG REQUIRED COMPONENTS Test)
    # Reuse the application source/dependency lists; no copied production methods
    # or substitute Qt objects. This opt-in target does not change the app build.
    get_target_property(P1_SOURCES SavvyCAN SOURCES)
    list(REMOVE_ITEM P1_SOURCES main.cpp icons/SavvyIcon.rc)
    # Same production implementation; fault injection exists only in this test TU.
    list(REMOVE_ITEM P1_SOURCES framefileio.cpp)
    list(APPEND P1_SOURCES unit_tests/p1/logging_io.cpp)
    add_library(bluev8_p1_core STATIC ${P1_SOURCES})
    get_target_property(P1_INCLUDES SavvyCAN INCLUDE_DIRECTORIES)
    get_target_property(P1_DEFINITIONS SavvyCAN COMPILE_DEFINITIONS)
    get_target_property(P1_LIBRARIES SavvyCAN LINK_LIBRARIES)
    target_include_directories(bluev8_p1_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${P1_INCLUDES})
    target_compile_definitions(bluev8_p1_core PUBLIC ${P1_DEFINITIONS})
    if(BLUEV8_NATIVE_PCAN)
        target_compile_definitions(bluev8_p1_core PUBLIC BLUEV8_PCAN_TEST_HOOKS)
    endif()
    target_link_libraries(bluev8_p1_core PUBLIC ${P1_LIBRARIES})
    if(BLUEV8_P1_SANITIZERS)
        if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
            message(FATAL_ERROR "P1 ASan/UBSan requires Clang or GCC")
        endif()
        target_compile_options(bluev8_p1_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(bluev8_p1_core PUBLIC -fsanitize=address,undefined)
    endif()
    enable_testing()
    foreach(P1_CASE protocol network ui logging afm)
        add_executable(bluev8_p1_${P1_CASE} unit_tests/p1/tst_${P1_CASE}.cpp)
        target_link_libraries(bluev8_p1_${P1_CASE} PRIVATE bluev8_p1_core Qt6::Test)
        set(P1_ARGUMENTS)
        if(P1_CASE STREQUAL "logging")
            # Focus on affected fault/state paths; reuse the recorded short-load run.
            set(P1_ARGUMENTS headerFailures nthRowFailure emptyAndSingleBatch displayCapacityBoundaries
                repeatedStopIsIdempotent stopNotesDialogFollowsCaptureSetting menuStartStopAndModeSwitch cancelLogCreation
                flushFailureStopsGui finalFlushFailureRejectsClose successfulRoundTripAndNewSessionCounts
                signalBitfieldDirtyRevision signalEmptyUndoPreservesDirty multipleCSVFailuresAcknowledgement
                restartUsesTheCloseFlow updateQuestionDownloadsThenCloses updateWaitsWhileBusy updateCancelLeavesNothing) # savvycan-cap#7
        endif()
        add_test(NAME bluev8_p1_${P1_CASE} COMMAND bluev8_p1_${P1_CASE} ${P1_ARGUMENTS}
            -o "${P1_CASE}-qt.txt,txt" -o "${P1_CASE}-qt.xml,junitxml")
        set_tests_properties(bluev8_p1_${P1_CASE} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
    endforeach()
    # Replay vectors are read at run time: changing the logic or its vectors needs no rebuild.
    target_compile_definitions(bluev8_p1_afm PRIVATE BLUEV8_AFM_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/afm/examples")
    set_tests_properties(bluev8_p1_afm PROPERTIES TIMEOUT 240)
    option(BLUEV8_PCAN_ISOLATION_TESTS "Test CSV failures with the production PCAN reader and injected SDK API" OFF)
    if(BLUEV8_PCAN_ISOLATION_TESTS)
        if(NOT EXISTS "${PCAN_BASIC_INCLUDE_DIR}/PCANBasic.h")
            message(FATAL_ERROR "Isolation test requires the existing official PCANBasic.h")
        endif()
        add_executable(bluev8_p1_isolation unit_tests/p1/tst_logging.cpp)
        target_link_libraries(bluev8_p1_isolation PRIVATE bluev8_p1_core Qt6::Test)
        target_include_directories(bluev8_p1_isolation PRIVATE "${PCAN_BASIC_INCLUDE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/d2")
        target_compile_definitions(bluev8_p1_isolation PRIVATE BLUEV8_PCAN_ISOLATION_TESTS BLUEV8_PCAN_TEST_HOOKS)
        if(NOT BLUEV8_NATIVE_PCAN)
            # Mac software-only target. Do not enable the native factory/application backend.
            target_sources(bluev8_p1_isolation PRIVATE connections/pcanbasicconnection.cpp connections/pcandiagnostics.cpp connections/pcanruntime.cpp)
            target_compile_definitions(bluev8_p1_isolation PRIVATE BLUEV8_NATIVE_PCAN BLUEV8_PCAN_FAKE)
        endif()
        add_test(NAME bluev8_p1_isolation COMMAND bluev8_p1_isolation captureControlsStartStopAndScenario captureRefusedStartShowsPreviousSessionAsPrevious captureNonFatalFailureHeadline captureErrorSlotNeverBlocksEmitter captureControlFailures captureAsyncStopBlockedSdk captureExitUsesAsyncRetirement captureExitFailureRetainsOwner captureExitWithIncompleteTraceFiles captureStopDuringContinuousInput captureCloseCancellation captureCloseRevalidatesDBC captureCloseReopenedCSV captureCloseCSVFailureAcknowledgement captureCloseCompletionRace captureClosePreflightRunsOnce captureSettingsRemainResponsive captureRemovalRestoresDisplayToggle captureBusyCountsEveryConnection systemLoadFollowsRootChangedAfterStop csvFailureKeepsPcanCapture restartStopsTheCaptureFirst restartThenXExits updateWaitsForTheCapture
            -o "isolation-qt.txt,txt" -o "isolation-qt.xml,junitxml")
        set_tests_properties(bluev8_p1_isolation PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
        # AFM simulation (issue #4) against the production PCAN reader with the injected SDK API.
        add_executable(bluev8_p1_afm_isolation unit_tests/p1/tst_afm.cpp)
        target_link_libraries(bluev8_p1_afm_isolation PRIVATE bluev8_p1_core Qt6::Test)
        target_include_directories(bluev8_p1_afm_isolation PRIVATE "${PCAN_BASIC_INCLUDE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/d2")
        target_compile_definitions(bluev8_p1_afm_isolation PRIVATE BLUEV8_PCAN_ISOLATION_TESTS BLUEV8_PCAN_TEST_HOOKS
            BLUEV8_AFM_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/afm/examples")
        if(NOT BLUEV8_NATIVE_PCAN)
            target_sources(bluev8_p1_afm_isolation PRIVATE connections/pcanbasicconnection.cpp connections/pcandiagnostics.cpp connections/pcanruntime.cpp)
            target_compile_definitions(bluev8_p1_afm_isolation PRIVATE BLUEV8_NATIVE_PCAN BLUEV8_PCAN_FAKE)
        endif()
        add_test(NAME bluev8_p1_afm_isolation COMMAND bluev8_p1_afm_isolation
            -o "afm_isolation-qt.txt,txt" -o "afm_isolation-qt.xml,junitxml")
        # Includes the sustained live-load test (about 8 s of Fake PCAN input).
        set_tests_properties(bluev8_p1_afm_isolation PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 240)
    endif()
    option(BLUEV8_PCAN_SOAK_TESTS "Build the opt-in macOS 20-minute software soak executable" OFF)
    if(BLUEV8_PCAN_SOAK_TESTS)
        if(NOT APPLE OR NOT EXISTS "${PCAN_BASIC_INCLUDE_DIR}/PCANBasic.h")
            message(FATAL_ERROR "This soak executable requires macOS and the existing official PCAN SDK header")
        endif()
        add_executable(bluev8_p1_soak unit_tests/p1/tst_soak.cpp connections/pcanbasicconnection.cpp connections/pcandiagnostics.cpp connections/pcanruntime.cpp)
        target_link_libraries(bluev8_p1_soak PRIVATE bluev8_p1_core Qt6::Test)
        target_include_directories(bluev8_p1_soak PRIVATE "${PCAN_BASIC_INCLUDE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/unit_tests/d2")
        target_compile_definitions(bluev8_p1_soak PRIVATE BLUEV8_NATIVE_PCAN BLUEV8_PCAN_FAKE)
        # Explicit opt-in executable only; ordinary CI/CTest does not start a long run.
    endif()
endif()
