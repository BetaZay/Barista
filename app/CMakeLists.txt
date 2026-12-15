if(BARISTA_BUILD_ENGINE)
    add_executable(drcd service/engine_main.cpp)
    target_link_libraries(drcd PRIVATE barista_drh_server drc_host)
    target_compile_features(drcd PRIVATE cxx_std_20)

    add_executable(drcd_reencode_replay service/reencode_replay_main.cpp)
    target_link_libraries(drcd_reencode_replay PRIVATE barista_drh_encoder)

    add_executable(drcctl service/control_main.cpp)
    target_link_libraries(drcctl PRIVATE drcctl_core drc_host)
    target_compile_features(drcctl PRIVATE cxx_std_20)
endif()

if(NOT BARISTA_BUILD_DESKTOP)
    return()
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Widgets Network Svg Multimedia)
set(CMAKE_AUTOMOC ON)
add_library(barista_cli STATIC cli/cli.cpp cli/cli.h)
target_link_libraries(barista_cli PUBLIC Qt6::Core PRIVATE barista_core)
if(WIN32)
    add_library(barista_windows_host STATIC windows/host_inventory.cpp windows/guest_image.cpp windows/guest_status.cpp windows/guest_session.cpp windows/guest_console.cpp windows/guest_reply.cpp windows/service_client.cpp windows/media_clients.cpp)
    target_link_libraries(barista_windows_host PUBLIC Qt6::Core PRIVATE Qt6::Network setupapi advapi32 shell32 uuid iphlpapi ole32 version)
    target_link_libraries(barista_cli PUBLIC barista_windows_host)
    add_executable(barista-host windows/service_main.cpp windows/host_backend.cpp)
    target_link_libraries(barista-host PRIVATE barista_windows_host barista_api advapi32)
    install(TARGETS barista-host RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
add_executable(barista-cli cli/main.cpp)
target_link_libraries(barista-cli PRIVATE barista_cli)
install(TARGETS barista-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
set(BARISTA_INTERFACE_ICONS
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/dropdown.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/check.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/home.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/gamepad-alt.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/computer.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/signal-high.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/cog.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/info-circle.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/plus.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/caret-right.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/stop.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/reload.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/external.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/save.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/pencil.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/trash.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/exit.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons/kenney/copy.svg"
)
set(BARISTA_INTERFACE_FONTS
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/fonts/Figtree-Regular.ttf"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/fonts/Figtree-Medium.ttf"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/fonts/Figtree-SemiBold.ttf"
    "${CMAKE_CURRENT_SOURCE_DIR}/branding/fonts/Figtree-Bold.ttf"
)
add_executable(barista gui/main.cpp gui/window.cpp gui/window.h gui/cafe_icons.cpp gui/cafe_icons.h gui/ui_icons.cpp gui/ui_icons.h
    gui/amiibo_catalog.cpp gui/amiibo_catalog.h
    gui/cafe_theme.cpp gui/cafe_theme.h gui/pairing_pattern.h gui/control_client.cpp gui/control_client.h
    gui/single_instance.cpp gui/single_instance.h gui/update_checker.cpp gui/update_checker.h
    gui/desktop_streamer.cpp gui/desktop_streamer.h gui/desktop_audio.cpp gui/desktop_audio.h)
target_link_libraries(barista PRIVATE Qt6::Widgets Qt6::Network Qt6::Svg Qt6::Multimedia barista_core barista_cli)
qt_add_resources(barista branding PREFIX "/barista" BASE "${PROJECT_SOURCE_DIR}"
    FILES "${PROJECT_SOURCE_DIR}/barista-logo.png")
qt_add_resources(barista interface_icons PREFIX "/barista/icons" BASE "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons"
    FILES ${BARISTA_INTERFACE_ICONS})
qt_add_resources(barista interface_fonts PREFIX "/barista/fonts" BASE "${CMAKE_CURRENT_SOURCE_DIR}/branding/fonts"
    FILES ${BARISTA_INTERFACE_FONTS})
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Qt6 REQUIRED COMPONENTS DBus)
    if(BUILD_TESTING)
        find_program(BARISTA_DBUS_RUN_SESSION dbus-run-session REQUIRED)
    endif()
    target_link_libraries(barista_cli PRIVATE Qt6::DBus)
    target_compile_definitions(barista_cli PRIVATE BARISTA_LINUX_CONTROL=1)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)
    pkg_check_modules(XCB_CAPTURE REQUIRED IMPORTED_TARGET xcb xcb-xfixes)
    target_sources(barista PRIVATE gui/portal_capture.cpp gui/portal_capture.h gui/x11_capture.cpp gui/x11_capture.h)
    target_link_libraries(barista PRIVATE PkgConfig::PIPEWIRE PkgConfig::XCB_CAPTURE)
    target_compile_definitions(barista PRIVATE BARISTA_PORTAL_CAPTURE=1 BARISTA_X11_CAPTURE=1 BARISTA_DESKTOP_AUDIO=1)
    target_link_libraries(barista PRIVATE Qt6::DBus)
    target_compile_definitions(barista PRIVATE BARISTA_LINUX_CONTROL=1)
    if(BARISTA_BUILD_ENGINE)
        pkg_check_modules(BARISTA_NL REQUIRED IMPORTED_TARGET libnl-genl-3.0)
        find_program(BARISTA_PKCHECK pkcheck REQUIRED)
        find_program(BARISTA_PKEXEC pkexec REQUIRED)
        find_program(BARISTA_MODPROBE modprobe REQUIRED)
        if(BARISTA_INIT_SYSTEM STREQUAL "systemd")
            find_program(BARISTA_SYSTEMCTL systemctl REQUIRED)
        else()
            set(BARISTA_SYSTEMCTL "")
        endif()
        # Resolve directory aliases, retaining modprobe's name for kmod dispatch.
        get_filename_component(BARISTA_MODPROBE_DIR "${BARISTA_MODPROBE}" DIRECTORY)
        file(REAL_PATH "${BARISTA_MODPROBE_DIR}" BARISTA_MODPROBE_DIR)
        get_filename_component(BARISTA_MODPROBE_NAME "${BARISTA_MODPROBE}" NAME)
        add_executable(barista-service service/main.cpp service/service.cpp service/service.h
            service/iwd_handoff.cpp service/iwd_handoff.h
            service/session_interface.cpp service/session_interface.h
            service/log_sanitizer.cpp service/log_sanitizer.h
            branding/idle_screen.cpp
            service/uinput_output.cpp service/uinput_output.h)
        qt_add_resources(barista-service service_branding PREFIX "/barista" BASE "${PROJECT_SOURCE_DIR}"
            FILES "${PROJECT_SOURCE_DIR}/barista-logo.png")
        if(BUILD_TESTING)
            find_package(Python3 COMPONENTS Interpreter REQUIRED)
            add_executable(barista_iwd_handoff_test service/iwd_handoff_test.cpp service/iwd_handoff.cpp)
            target_link_libraries(barista_iwd_handoff_test PRIVATE Qt6::Core Qt6::DBus)
            add_test(NAME barista_iwd_handoff COMMAND ${BARISTA_DBUS_RUN_SESSION} -- $<TARGET_FILE:barista_iwd_handoff_test>)
            add_executable(barista_session_interface_test service/session_interface_test.cpp service/session_interface.cpp)
            target_link_libraries(barista_session_interface_test PRIVATE Qt6::Core barista_api PkgConfig::BARISTA_NL)
            target_link_options(barista_session_interface_test PRIVATE
                "LINKER:--wrap=genl_ctrl_resolve,--wrap=if_nametoindex,--wrap=nl_send_auto"
                "LINKER:--wrap=nl_recvmsgs,--wrap=nl_wait_for_ack,--wrap=nl_send_sync")
            add_test(NAME barista_session_interface COMMAND barista_session_interface_test)
            set_tests_properties(barista_iwd_handoff barista_session_interface PROPERTIES TIMEOUT 15)
            add_executable(barista_uinput_test service/uinput_output_test.cpp service/uinput_output.cpp)
            target_link_libraries(barista_uinput_test PRIVATE barista_core)
            target_link_options(barista_uinput_test PRIVATE
                "-Wl,--wrap=open" "-Wl,--wrap=ioctl" "-Wl,--wrap=write" "-Wl,--wrap=close")
            add_test(NAME barista_uinput COMMAND barista_uinput_test)
            add_test(NAME barista_capture_analysis COMMAND ${Python3_EXECUTABLE}
                -m unittest discover -s ${PROJECT_SOURCE_DIR}/scripts/capture-analysis -p "test_*.py")
            add_test(NAME barista_capture_workflow COMMAND ${Python3_EXECUTABLE}
                ${PROJECT_SOURCE_DIR}/scripts/test-capture-workflow.py)
            add_executable(barista_log_sanitizer_test service/log_sanitizer_test.cpp
                service/log_sanitizer.cpp service/log_sanitizer.h)
            target_link_libraries(barista_log_sanitizer_test PRIVATE Qt6::Core)
            add_test(NAME barista_log_sanitizer COMMAND barista_log_sanitizer_test)
            add_executable(barista_idle_test branding/idle_screen_test.cpp branding/idle_screen.cpp)
            target_link_libraries(barista_idle_test PRIVATE Qt6::Gui barista_core)
            qt_add_resources(barista_idle_test idle_branding PREFIX "/barista" BASE "${PROJECT_SOURCE_DIR}"
                FILES "${PROJECT_SOURCE_DIR}/barista-logo.png")
            add_test(NAME barista_idle_screen COMMAND barista_idle_test)
        endif()
        target_link_libraries(barista-service PRIVATE Qt6::Core Qt6::Gui Qt6::DBus Qt6::Network
            barista_core Barista::engine PkgConfig::BARISTA_NL)
        target_compile_definitions(barista-service PRIVATE
            BARISTA_WORKER="${CMAKE_INSTALL_FULL_LIBEXECDIR}/barista/barista-engine"
            BARISTA_HOSTAPD="${CMAKE_INSTALL_FULL_LIBEXECDIR}/barista/barista-hostapd"
            BARISTA_PKCHECK="${BARISTA_PKCHECK}"
            BARISTA_MODPROBE="${BARISTA_MODPROBE_DIR}/${BARISTA_MODPROBE_NAME}"
            BARISTA_SYSTEMCTL="${BARISTA_SYSTEMCTL}")
        install(TARGETS barista-service RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/barista)
        install(FILES ../packaging/linux/70-barista-motion.rules DESTINATION lib/udev/rules.d)
        add_executable(barista-capture service/capture_main.cpp)
        target_link_libraries(barista-capture PRIVATE Qt6::Core Qt6::DBus)
        target_compile_definitions(barista-capture PRIVATE
            BARISTA_PKEXEC="${BARISTA_PKEXEC}"
            BARISTA_CAPTURE_HELPER="${CMAKE_INSTALL_FULL_LIBEXECDIR}/barista/barista-capture-helper")
        install(TARGETS barista-capture RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT CaptureWorkflow)
        install(PROGRAMS ../scripts/barista-capture-helper.py
            DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/barista RENAME barista-capture-helper COMPONENT CaptureWorkflow)
        install(DIRECTORY ../scripts/capture-analysis/
            DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/barista/capture-analysis COMPONENT CaptureWorkflow
            FILES_MATCHING PATTERN "*.py" PATTERN "test_*.py" EXCLUDE PATTERN "__pycache__" EXCLUDE)
        configure_file(../packaging/linux/org.barista.capture-session.policy.in
            org.barista.capture-session.policy @ONLY)
        install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.barista.capture-session.policy
            DESTINATION ${CMAKE_INSTALL_DATADIR}/polkit-1/actions COMPONENT CaptureWorkflow)
        set(BARISTA_CAPTURE_AUTH_USER "" CACHE STRING "Optional local active user allowed to capture/manage sessions without prompting")
        if(NOT BARISTA_CAPTURE_AUTH_USER STREQUAL "")
            if(NOT BARISTA_CAPTURE_AUTH_USER MATCHES "^[a-z_][a-z0-9_-]*[$]?$")
                message(FATAL_ERROR "BARISTA_CAPTURE_AUTH_USER must be a local account name")
            endif()
            configure_file(../packaging/linux/49-barista-capture.rules.in
                49-barista-capture.rules @ONLY)
            install(FILES ${CMAKE_CURRENT_BINARY_DIR}/49-barista-capture.rules
                DESTINATION /etc/polkit-1/rules.d COMPONENT CaptureAuthorization)
        endif()
        install(PROGRAMS $<TARGET_FILE:drcd> DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/barista RENAME barista-engine)
        install(PROGRAMS "${DRC_HOSTAPD_BINARY}" DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/barista RENAME barista-hostapd)
        configure_file(../packaging/linux/barista.service.in barista.service @ONLY)
        set(BARISTA_DBUS_EXEC "${CMAKE_INSTALL_FULL_LIBEXECDIR}/barista/barista-service")
        set(BARISTA_DBUS_SYSTEMD "SystemdService=barista.service")
        if(NOT BARISTA_INIT_SYSTEM STREQUAL "systemd")
            set(BARISTA_DBUS_SYSTEMD "")
            configure_file(../packaging/linux/service-launch.in service-launch @ONLY)
            install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/service-launch
                DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/barista RENAME barista-service-launch)
        endif()
        if(BARISTA_INIT_SYSTEM STREQUAL "runit")
            configure_file(../packaging/runit/run.in runit-run @ONLY)
            configure_file(../packaging/runit/activate.in runit-activate @ONLY)
            install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/runit-run DESTINATION ${BARISTA_RUNIT_SERVICE_DIR} RENAME run)
            install(PROGRAMS ../packaging/linux/service-ready DESTINATION ${BARISTA_RUNIT_SERVICE_DIR} RENAME check)
            install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/runit-activate
                DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/barista RENAME barista-runit-activate)
            set(BARISTA_DBUS_EXEC "${CMAKE_INSTALL_FULL_LIBEXECDIR}/barista/barista-runit-activate")
        elseif(BARISTA_INIT_SYSTEM STREQUAL "openrc")
            configure_file(../packaging/openrc/barista.in openrc-barista @ONLY)
            configure_file(../packaging/openrc/activate.in openrc-activate @ONLY)
            install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/openrc-barista
                DESTINATION ${BARISTA_OPENRC_SERVICE_DIR} RENAME barista)
            install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/openrc-activate
                DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/barista RENAME barista-openrc-activate)
            install(PROGRAMS ../packaging/linux/service-ready
                DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/barista RENAME barista-service-ready)
            set(BARISTA_DBUS_EXEC "${CMAKE_INSTALL_FULL_LIBEXECDIR}/barista/barista-openrc-activate")
        endif()
        configure_file(../packaging/linux/org.barista.Service1.service.in org.barista.Service1.service @ONLY)
        # systemd units are not architecture-specific libraries (lib64 or a
        # Debian multiarch lib directory are not vendor unit search paths).
        if(BARISTA_INIT_SYSTEM STREQUAL "systemd")
            install(FILES ${CMAKE_CURRENT_BINARY_DIR}/barista.service DESTINATION lib/systemd/system)
        endif()
        install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.barista.Service1.service DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/system-services)
        install(FILES ../packaging/linux/org.barista.Service1.conf DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/system.d)
        install(FILES ../packaging/linux/org.barista.manage-session.policy DESTINATION ${CMAKE_INSTALL_DATADIR}/polkit-1/actions)
    endif()
endif()
install(TARGETS barista RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES branding/fonts/Figtree-OFL.txt DESTINATION ${CMAKE_INSTALL_DATADIR}/barista)
if(WIN32)
    set_target_properties(barista PROPERTIES WIN32_EXECUTABLE TRUE OUTPUT_NAME "Barista")
    target_sources(barista PRIVATE gui/windows_setup.cpp gui/windows_update_panel.cpp gui/windows_update_panel.h windows/windows_updater.cpp)
    if(MSVC)
        target_link_options(barista PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
    endif()
    configure_file(windows/barista.rc.in barista.rc @ONLY)
    target_sources(barista PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/barista.rc")
    qt_generate_deploy_app_script(TARGET barista OUTPUT_SCRIPT barista_deploy
        NO_COMPILER_RUNTIME NO_TRANSLATIONS)
    install(SCRIPT ${barista_deploy})
else()
install(FILES ../packaging/org.barista.Barista.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES ../barista-logo.png DESTINATION ${CMAKE_INSTALL_DATADIR}/pixmaps RENAME org.barista.Barista.png)
endif()
if(BUILD_TESTING)
    # Run the guest's Linux-only launcher tests on a native Linux interpreter.
    if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(Python3 3.10 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_test(NAME barista_windows_guest_control COMMAND ${Python3_EXECUTABLE} -B
                "${PROJECT_SOURCE_DIR}/scripts/windows-guest-control-tests.py")
            set_tests_properties(barista_windows_guest_control PROPERTIES TIMEOUT 15)
        endif()
    endif()
    if(WIN32)
        add_executable(barista_windows_setup_test gui/windows_setup_test.cpp gui/windows_setup.cpp)
        target_link_libraries(barista_windows_setup_test PRIVATE Qt6::Widgets barista_windows_host)
        add_test(NAME barista_windows_first_run COMMAND barista_windows_setup_test)
        add_test(NAME barista_windows_provision COMMAND powershell.exe -NoProfile -NonInteractive
            -ExecutionPolicy Bypass -File "${PROJECT_SOURCE_DIR}/packaging/windows/provision-guest-test.ps1")
        set_tests_properties(barista_windows_first_run PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 15)
        add_test(NAME barista_windows_usb_setup COMMAND powershell.exe -NoProfile -NonInteractive
            -ExecutionPolicy Bypass -File "${PROJECT_SOURCE_DIR}/packaging/windows/setup-usb-test.ps1")
        add_executable(barista_guest_status_test windows/guest_status_test.cpp)
        target_link_libraries(barista_guest_status_test PRIVATE barista_windows_host)
        add_test(NAME barista_guest_status COMMAND barista_guest_status_test)
        set_tests_properties(barista_guest_status PROPERTIES TIMEOUT 20)
        add_executable(barista_guest_reply_test windows/guest_reply_test.cpp)
        target_link_libraries(barista_guest_reply_test PRIVATE barista_windows_host)
        add_test(NAME barista_windows_guest_reply COMMAND barista_guest_reply_test)
        add_executable(barista_guest_console_test windows/guest_console_test.cpp)
        target_link_libraries(barista_guest_console_test PRIVATE barista_windows_host)
        add_test(NAME barista_windows_guest_console COMMAND barista_guest_console_test)
        set_tests_properties(barista_windows_guest_console PROPERTIES TIMEOUT 15)
        add_executable(barista_host_status_test windows/host_status_test.cpp windows/host_backend.cpp)
        target_link_libraries(barista_host_status_test PRIVATE barista_windows_host barista_api)
        add_test(NAME barista_windows_host_status COMMAND barista_host_status_test)
        add_executable(barista_cli_monitor_test windows/cli_monitor_test.cpp)
        target_link_libraries(barista_cli_monitor_test PRIVATE barista_cli)
        add_test(NAME barista_windows_cli_monitor_stop COMMAND barista_cli_monitor_test interrupt)
        add_test(NAME barista_windows_cli_monitor_replacement COMMAND barista_cli_monitor_test replacement)
        add_test(NAME barista_windows_cli_monitor_invalid_start COMMAND barista_cli_monitor_test invalid)
        add_test(NAME barista_windows_cli_monitor_periodic COMMAND barista_cli_monitor_test periodic)
        set_tests_properties(barista_windows_guest_reply barista_windows_host_status
            barista_windows_cli_monitor_periodic
            barista_windows_cli_monitor_invalid_start barista_windows_cli_monitor_stop
            barista_windows_cli_monitor_replacement PROPERTIES TIMEOUT 10)
        add_executable(barista_service_pipe_test windows/service_pipe_test.cpp)
        target_link_libraries(barista_service_pipe_test PRIVATE barista_windows_host)
        add_test(NAME barista_windows_service_pipe COMMAND barista_service_pipe_test $<TARGET_FILE:barista-host>)
        add_test(NAME barista_windows_service_pipe_identity COMMAND barista_service_pipe_test $<TARGET_FILE:barista-host> --wrong-server)
        set_tests_properties(barista_windows_service_pipe barista_windows_service_pipe_identity PROPERTIES TIMEOUT 20)
        add_executable(barista_media_client_test windows/media_client_test.cpp)
        target_link_libraries(barista_media_client_test PRIVATE barista_windows_host Qt6::Network advapi32)
        add_test(NAME barista_windows_media_client COMMAND barista_media_client_test)
        set_tests_properties(barista_windows_media_client PROPERTIES TIMEOUT 15)
    endif()
    add_executable(barista_desktop_audio_test gui/desktop_audio_test.cpp gui/desktop_audio.cpp)
    target_link_libraries(barista_desktop_audio_test PRIVATE barista_core Threads::Threads)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_compile_definitions(barista_desktop_audio_test PRIVATE BARISTA_DESKTOP_AUDIO=1)
        target_link_libraries(barista_desktop_audio_test PRIVATE PkgConfig::PIPEWIRE)
    endif()
    add_test(NAME barista_desktop_audio COMMAND barista_desktop_audio_test)
    add_executable(barista_update_test gui/update_checker_test.cpp gui/update_checker.cpp gui/update_checker.h)
    target_link_libraries(barista_update_test PRIVATE Qt6::Network)
    if(WIN32)
        target_sources(barista_update_test PRIVATE windows/windows_updater.cpp windows/windows_updater_test.cpp)
        target_link_libraries(barista_update_test PRIVATE barista_windows_host)
        add_test(NAME barista_windows_signed_updates COMMAND barista_update_test --windows-signed
            "${PROJECT_BINARY_DIR}/tools/update-verifier/gpgv.exe" "${CMAKE_CURRENT_SOURCE_DIR}/windows/update_fixture.json")
        set_tests_properties(barista_windows_signed_updates PROPERTIES FIXTURES_REQUIRED WindowsUpdateVerifier)
    endif()
    add_test(NAME barista_updates COMMAND barista_update_test)
    add_executable(barista_instance_test gui/single_instance_test.cpp gui/single_instance.cpp gui/single_instance.h)
    target_link_libraries(barista_instance_test PRIVATE Qt6::Network)
    add_test(NAME barista_single_instance COMMAND barista_instance_test)
    set_tests_properties(barista_single_instance PROPERTIES TIMEOUT 10)
    add_executable(barista_window_test gui/window_test.cpp gui/window.cpp gui/window.h
        gui/amiibo_catalog.cpp gui/amiibo_catalog.h
        gui/cafe_icons.cpp gui/cafe_icons.h gui/ui_icons.cpp gui/ui_icons.h gui/cafe_theme.cpp gui/cafe_theme.h gui/pairing_pattern.h
        gui/control_client.cpp gui/control_client.h gui/update_checker.cpp gui/update_checker.h
        gui/desktop_streamer.cpp gui/desktop_streamer.h gui/desktop_audio.cpp gui/desktop_audio.h)
    target_link_libraries(barista_window_test PRIVATE Qt6::Widgets Qt6::Network Qt6::Svg Qt6::Multimedia barista_core)
    add_executable(barista_amiibo_catalog_test gui/amiibo_catalog_test.cpp gui/amiibo_catalog.cpp gui/amiibo_catalog.h)
    target_link_libraries(barista_amiibo_catalog_test PRIVATE Qt6::Gui Qt6::Network)
    add_test(NAME barista_amiibo_catalog COMMAND barista_amiibo_catalog_test)
    set_tests_properties(barista_amiibo_catalog PROPERTIES TIMEOUT 15)
    if(WIN32)
        target_link_libraries(barista_window_test PRIVATE barista_windows_host)
        target_sources(barista_window_test PRIVATE gui/windows_update_panel.cpp gui/windows_update_panel.h windows/windows_updater.cpp)
    endif()
    qt_add_resources(barista_window_test test_branding PREFIX "/barista" BASE "${PROJECT_SOURCE_DIR}"
        FILES "${PROJECT_SOURCE_DIR}/barista-logo.png")
    qt_add_resources(barista_window_test test_interface_icons PREFIX "/barista/icons" BASE "${CMAKE_CURRENT_SOURCE_DIR}/branding/icons"
        FILES ${BARISTA_INTERFACE_ICONS})
    qt_add_resources(barista_window_test test_interface_fonts PREFIX "/barista/fonts" BASE "${CMAKE_CURRENT_SOURCE_DIR}/branding/fonts"
        FILES ${BARISTA_INTERFACE_FONTS})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_libraries(barista_window_test PRIVATE Qt6::DBus PkgConfig::PIPEWIRE PkgConfig::XCB_CAPTURE)
        target_sources(barista_window_test PRIVATE gui/portal_capture.cpp gui/portal_capture.h gui/x11_capture.cpp gui/x11_capture.h)
        target_compile_definitions(barista_window_test PRIVATE BARISTA_PORTAL_CAPTURE=1 BARISTA_X11_CAPTURE=1 BARISTA_DESKTOP_AUDIO=1)
        target_compile_definitions(barista_window_test PRIVATE BARISTA_LINUX_CONTROL=1)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(barista_cli_test cli/cli_test.cpp)
        target_link_libraries(barista_cli_test PRIVATE Qt6::Core Qt6::DBus)
        add_test(NAME barista_cli COMMAND ${BARISTA_DBUS_RUN_SESSION} -- $<TARGET_FILE:barista_cli_test>
            $<TARGET_FILE:barista-cli> $<TARGET_FILE:barista>)
        set_tests_properties(barista_cli PROPERTIES TIMEOUT 30)
        add_executable(barista_portal_test gui/portal_capture_test.cpp gui/portal_capture.cpp gui/portal_capture.h)
        target_link_libraries(barista_portal_test PRIVATE Qt6::Core Qt6::Gui Qt6::DBus PkgConfig::PIPEWIRE)
        add_test(NAME barista_portal_capture COMMAND ${BARISTA_DBUS_RUN_SESSION} -- $<TARGET_FILE:barista_portal_test>)
        set_tests_properties(barista_portal_capture PROPERTIES TIMEOUT 10)
        foreach(capture_variant IN ITEMS native legacy)
            add_executable(barista_x11_${capture_variant}_test gui/x11_capture_test.cpp
                gui/x11_capture.cpp gui/x11_capture.h gui/desktop_streamer.cpp gui/desktop_streamer.h gui/desktop_audio.cpp gui/desktop_audio.h)
            target_link_libraries(barista_x11_${capture_variant}_test PRIVATE Qt6::Widgets Qt6::Multimedia
                barista_core Barista::engine PkgConfig::XCB_CAPTURE PkgConfig::PIPEWIRE)
            target_compile_definitions(barista_x11_${capture_variant}_test PRIVATE BARISTA_X11_CAPTURE=1 BARISTA_DESKTOP_AUDIO=1)
            if(capture_variant STREQUAL "legacy")
                target_compile_definitions(barista_x11_${capture_variant}_test PRIVATE BARISTA_FORCE_LEGACY_CAPTURE=1)
            endif()
        endforeach()
        find_program(BARISTA_XVFB_RUN xvfb-run)
        if(BARISTA_XVFB_RUN)
            foreach(capture_variant IN ITEMS native legacy)
                add_test(NAME barista_x11_${capture_variant}_capture COMMAND ${BARISTA_XVFB_RUN}
                    -a -s "-screen 0 800x600x24" $<TARGET_FILE:barista_x11_${capture_variant}_test>)
                set_tests_properties(barista_x11_${capture_variant}_capture PROPERTIES
                    ENVIRONMENT "QT_QPA_PLATFORM=xcb;XDG_SESSION_TYPE=x11" TIMEOUT 20
                    RESOURCE_LOCK barista_xvfb)
            endforeach()
        endif()
    endif()
    add_test(NAME barista_window_actions COMMAND barista_window_test)
    set_tests_properties(barista_window_actions PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 10)
    set(smoke_app barista)
    if(WIN32 AND MSVC)
        # Exercise the same UI code unattended. The shipping EXE retains its UAC manifest.
        set(smoke_app "$<TARGET_FILE_DIR:barista>/barista-gui-smoke.exe")
        add_custom_command(TARGET barista POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:barista>" "${smoke_app}"
            COMMAND "${CMAKE_MT}" -nologo -manifest "${CMAKE_CURRENT_SOURCE_DIR}/windows/smoke.manifest"
                "-outputresource:${smoke_app};#1" VERBATIM)
    endif()
    add_test(NAME barista_gui_smoke COMMAND ${smoke_app} --smoke-test)
    add_test(NAME barista_pairing_smoke COMMAND ${smoke_app} --smoke-test --smoke-pairing)
    add_test(NAME barista_advanced_smoke COMMAND ${smoke_app} --smoke-test --smoke-advanced)
    add_test(NAME barista_settings_smoke COMMAND ${smoke_app} --smoke-test --smoke-settings)
    add_test(NAME barista_connection_smoke COMMAND ${smoke_app} --smoke-test --smoke-connection)
    add_test(NAME barista_about_smoke COMMAND ${smoke_app} --smoke-test --smoke-about)
    add_test(NAME barista_desktop_smoke COMMAND ${smoke_app} --smoke-test --smoke-desktop)
    set_tests_properties(barista_gui_smoke barista_pairing_smoke barista_advanced_smoke
        barista_settings_smoke barista_connection_smoke barista_about_smoke barista_desktop_smoke PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 10)
endif()
