cmake_minimum_required(VERSION 3.20)

project(SerialAssistant VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Quick QuickControls2 SerialPort)

qt_standard_project_setup(REQUIRES 6.8)

option(SERIAL_ASSISTANT_INCLINOMETER "Build the SCL3300 inclinometer edition" OFF)
if(SERIAL_ASSISTANT_INCLINOMETER)
    set(manual_default "${CMAKE_CURRENT_SOURCE_DIR}/../三轴倾角仪用户手册_通信与设备配置_整机低通版.docx")
else()
    set(manual_default "${CMAKE_CURRENT_SOURCE_DIR}/../../文档/用户手册/三轴振动传感器用户手册v1.docx")
endif()
set(SERIAL_ASSISTANT_USER_MANUAL "" CACHE FILEPATH "Optional edition-specific user manual")
set(user_manual_source "${manual_default}")
if(SERIAL_ASSISTANT_USER_MANUAL)
    set(user_manual_source "${SERIAL_ASSISTANT_USER_MANUAL}")
endif()
if(EXISTS "${user_manual_source}")
    configure_file("${user_manual_source}" "${CMAKE_CURRENT_BINARY_DIR}/user-manual.docx" COPYONLY)
endif()

qt_add_executable(SerialAssistant
    main.cpp
    app_icon.rc
        backend/io/serial_port_controller.cpp
        backend/io/serial_port_controller.h
        backend/protocol/adxl355_parser.cpp
        backend/protocol/adxl355_parser.h
        backend/protocol/vibration_protocol.cpp
        backend/protocol/vibration_protocol.h
        backend/protocol/vibration_session.cpp
        backend/protocol/vibration_session.h
        backend/protocol/inclinometer_protocol.cpp
        backend/protocol/inclinometer_protocol.h
        backend/protocol/inclinometer_session.cpp
        backend/protocol/inclinometer_session.h
        backend/plot/accel_controller.cpp
        backend/plot/accel_controller.h
        backend/plot/accel_plot.cpp
        backend/plot/accel_plot.h
        backend/settings/settings_manager.cpp
        backend/settings/settings_manager.h
)

qt_add_qml_module(SerialAssistant
    URI SerialAssistant
    VERSION 1.0
    QML_FILES
        qml/Main.qml
        qml/components/EButton.qml
        qml/components/EDropdown.qml
        qml/components/EInput.qml
        qml/components/ETheme.qml
        qml/components/MaterialIcon.qml
        qml/components/cards/WaveformPanel.qml
        qml/components/cards/SerialSettingsDialog.qml
        qml/components/cards/DeviceControlPanel.qml
        qml/components/cards/InclinometerControlPanel.qml
    RESOURCES
        qml/assets/fonts/MaterialSymbolsRounded.ttf
        qml/assets/icons/app_icon.png
        qml/assets/icons/app_icon_256.png
        qml/assets/icons/app_icon.ico
)

target_include_directories(SerialAssistant PRIVATE backend/plot)

target_link_libraries(SerialAssistant
    PRIVATE
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::SerialPort
)

target_compile_options(SerialAssistant
    PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/utf-8>
        $<$<CXX_COMPILER_ID:GNU>:-finput-charset=UTF-8>
        $<$<CXX_COMPILER_ID:GNU>:-fexec-charset=UTF-8>
)

set_target_properties(SerialAssistant PROPERTIES WIN32_EXECUTABLE TRUE)
if(SERIAL_ASSISTANT_INCLINOMETER)
    target_compile_definitions(SerialAssistant PRIVATE SERIAL_ASSISTANT_INCLINOMETER=1)
    set_target_properties(SerialAssistant PROPERTIES OUTPUT_NAME InclinometerAssistant)
endif()

option(SERIAL_ASSISTANT_BUILD_TESTS "Build protocol and controller tests" OFF)
if(SERIAL_ASSISTANT_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    qt_add_executable(ymodem_tests
        tests/ymodem_tests.cpp
        backend/protocol/ymodem_sender.cpp
        backend/protocol/ymodem_packets.cpp
        backend/protocol/ymodem_controller.cpp
        backend/protocol/firmware_package.cpp
        backend/protocol/firmware_upgrade.cpp
        backend/io/serial_port_controller.cpp
        backend/settings/settings_manager.cpp
    )
    target_link_libraries(ymodem_tests PRIVATE Qt6::Test Qt6::SerialPort)
    add_test(NAME ymodem_tests COMMAND ymodem_tests)
    qt_add_executable(firmware_upgrade_tests
        tests/firmware_upgrade_tests.cpp
        backend/protocol/firmware_package.cpp
        backend/protocol/firmware_upgrade.cpp
        backend/protocol/ymodem_sender.cpp
        backend/protocol/ymodem_packets.cpp
    )
    target_link_libraries(firmware_upgrade_tests PRIVATE Qt6::Test)
    target_compile_definitions(firmware_upgrade_tests PRIVATE
        IAP_HOST_LIBRARY="${CMAKE_CURRENT_SOURCE_DIR}/../bootloadr/build/tests/iap_host.dll")
    add_test(NAME firmware_upgrade_tests COMMAND firmware_upgrade_tests)
    qt_add_executable(ymodem_ui_tests tests/ymodem_ui_tests.cpp)
    target_link_libraries(ymodem_ui_tests PRIVATE Qt6::Test Qt6::Quick Qt6::QuickControls2)
    target_compile_definitions(ymodem_ui_tests PRIVATE SERIAL_ASSISTANT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME ymodem_ui_tests COMMAND ymodem_ui_tests -platform offscreen)
    qt_add_executable(accel_tests tests/accel_tests.cpp backend/protocol/adxl355_parser.cpp
        backend/plot/accel_controller.cpp backend/plot/accel_plot.cpp)
    target_link_libraries(accel_tests PRIVATE Qt6::Test Qt6::Quick Qt6::QuickControls2)
    target_compile_definitions(accel_tests PRIVATE SERIAL_ASSISTANT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME accel_tests COMMAND accel_tests -platform offscreen)
    qt_add_executable(vibration_tests
        tests/vibration_tests.cpp
        backend/protocol/vibration_protocol.cpp
        backend/protocol/vibration_session.cpp
        backend/protocol/adxl355_parser.cpp
        backend/plot/accel_controller.cpp
        backend/io/serial_port_controller.cpp
        backend/settings/settings_manager.cpp
    )
    target_link_libraries(vibration_tests PRIVATE Qt6::Test Qt6::Quick Qt6::SerialPort)
    set_target_properties(vibration_tests PROPERTIES WIN32_EXECUTABLE FALSE)
    add_test(NAME vibration_tests COMMAND vibration_tests)
    qt_add_executable(inclinometer_tests
        tests/inclinometer_tests.cpp
        backend/protocol/inclinometer_protocol.cpp
        backend/protocol/inclinometer_session.cpp
        backend/protocol/vibration_protocol.cpp
        backend/protocol/adxl355_parser.cpp
        backend/plot/accel_controller.cpp
        backend/io/serial_port_controller.cpp
        backend/settings/settings_manager.cpp
    )
    target_link_libraries(inclinometer_tests PRIVATE Qt6::Test Qt6::Quick Qt6::SerialPort)
    set_target_properties(inclinometer_tests PROPERTIES WIN32_EXECUTABLE FALSE)
    add_test(NAME inclinometer_tests COMMAND inclinometer_tests)
    qt_add_executable(console_tests tests/console_tests.cpp models/console_record_model.cpp backend/console/console_document.cpp)
    target_link_libraries(console_tests PRIVATE Qt6::Test Qt6::Quick Qt6::QuickControls2)
    target_compile_definitions(console_tests PRIVATE SERIAL_ASSISTANT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME console_tests COMMAND console_tests -platform offscreen)
    set_target_properties(console_tests PROPERTIES WIN32_EXECUTABLE FALSE)
    set_tests_properties(accel_tests PROPERTIES ENVIRONMENT "QT_QUICK_BACKEND=software")
    set_target_properties(accel_tests PROPERTIES WIN32_EXECUTABLE FALSE)
    set_target_properties(ymodem_tests firmware_upgrade_tests ymodem_ui_tests PROPERTIES WIN32_EXECUTABLE FALSE)
    set_tests_properties(ymodem_ui_tests PROPERTIES ENVIRONMENT "QT_QUICK_BACKEND=software")
endif()
