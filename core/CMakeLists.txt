add_library(barista_api INTERFACE)
add_library(barista::api ALIAS barista_api)
target_include_directories(barista_api INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(barista_api INTERFACE cxx_std_20)

add_library(barista_core INTERFACE)
target_link_libraries(barista_core INTERFACE barista_api)
target_compile_features(barista_core INTERFACE cxx_std_20)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(barista_gamepad_network STATIC drh/server/subnet_conflict.cpp)
    target_link_libraries(barista_gamepad_network PUBLIC barista_api)
    target_link_libraries(barista_core INTERFACE barista_gamepad_network)
    add_library(drc_ipc STATIC api/app_hook.cpp api/app_hook_pixels.cpp)
elseif(WIN32)
    add_library(drc_ipc STATIC api/app_hook_windows.cpp api/app_hook_windows_discovery.cpp api/app_hook_pixels.cpp)
    target_link_libraries(drc_ipc PRIVATE ws2_32 bcrypt advapi32 windowsapp)
else()
    add_library(drc_ipc STATIC api/app_hook_stub.cpp)
endif()
target_include_directories(drc_ipc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(drc_ipc PUBLIC cxx_std_20)
find_package(Threads REQUIRED)
target_link_libraries(drc_ipc PUBLIC Threads::Threads)

if(BARISTA_BUILD_ENGINE)
    find_package(Freetype REQUIRED)
    add_library(drc_host STATIC
        drh/mac_address.cpp
        drh/pairing.cpp
        drh/gamepad_media.cpp
        drh/runtime_transport.cpp
        drh/session.cpp
        drh/version.cpp
    )
    target_include_directories(drc_host PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_features(drc_host PUBLIC cxx_std_20)
    option(BARISTA_EXPERIMENTAL_MONITOR_CLOCK "Use the experimental receive-delay clock estimator" OFF)
    if(BARISTA_EXPERIMENTAL_MONITOR_CLOCK)
        target_compile_definitions(drc_host PRIVATE BARISTA_EXPERIMENTAL_MONITOR_CLOCK=1)
    endif()

    add_library(barista_drh_encoder STATIC
        drh/encoder/gamepad_home_menu.cpp
        drh/encoder/x264/bit_writer.cpp
        drh/encoder/x264/cabac.cpp
        drh/encoder/x264/contexts.cpp
        drh/encoder/x264/minih264e.cpp
        drh/encoder/media_streamer.cpp
        drh/encoder/x264/encoder.cpp
    )
    add_library(barista::drh_encoder ALIAS barista_drh_encoder)
    target_include_directories(barista_drh_encoder PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(barista_drh_encoder
        PUBLIC barista_api
        PRIVATE drc_host drc_ipc Freetype::Freetype m pthread dl
    )
    target_compile_features(barista_drh_encoder PUBLIC cxx_std_20)
    target_compile_definitions(barista_drh_encoder PRIVATE
        BARISTA_HOME_MENU_SOUND="${CMAKE_INSTALL_FULL_DATADIR}/barista/sounds/ui.pcm"
        BARISTA_HOME_MENU_FONT_REGULAR="${CMAKE_INSTALL_FULL_DATADIR}/barista/fonts/Jost-Regular.ttf"
        BARISTA_HOME_MENU_FONT_SEMIBOLD="${CMAKE_INSTALL_FULL_DATADIR}/barista/fonts/Jost-SemiBold.ttf"
        BARISTA_HOME_MENU_LOGO="${CMAKE_INSTALL_FULL_DATADIR}/barista/images/barista-logo-56.rgba"
        BARISTA_HOME_MENU_DEV_FONT_DIR="${PROJECT_SOURCE_DIR}/assets/fonts/jost/static"
        BARISTA_HOME_MENU_DEV_LOGO="${PROJECT_SOURCE_DIR}/assets/images/barista-logo-56.rgba")
    install(FILES "${PROJECT_SOURCE_DIR}/assets/sounds/ui.pcm"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/barista/sounds)
    install(FILES
        "${PROJECT_SOURCE_DIR}/assets/fonts/jost/static/Jost-Regular.ttf"
        "${PROJECT_SOURCE_DIR}/assets/fonts/jost/static/Jost-SemiBold.ttf"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/barista/fonts)
    install(FILES "${PROJECT_SOURCE_DIR}/assets/fonts/jost/OFL.txt"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/barista
        RENAME Jost-OFL.txt)
    install(FILES "${PROJECT_SOURCE_DIR}/assets/images/barista-logo-56.rgba"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/barista/images)

    add_library(barista_drh_server STATIC
        drh/server/interrupt.cpp
        drh/server/server_core.cpp
        drh/server/wifi_capabilities.cpp
    )
    add_library(barista::drh_server ALIAS barista_drh_server)
    add_library(drcd_core ALIAS barista_drh_server)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(barista_drh_server PRIVATE drh/server/backend_linux.cpp)
        target_link_libraries(barista_drh_server PRIVATE barista_gamepad_network)
        if(TARGET drc_hostapd)
            add_dependencies(barista_drh_server drc_hostapd)
            target_compile_definitions(barista_drh_server PRIVATE
                DRCD_DEFAULT_HOSTAPD_BIN="${DRC_HOSTAPD_BINARY}")
        endif()
    else()
        target_sources(barista_drh_server PRIVATE drh/server/backend_noop.cpp)
    endif()
    target_include_directories(barista_drh_server PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(barista_drh_server
        PUBLIC barista_api barista_drh_encoder drc_host drc_ipc
    )
    target_compile_features(barista_drh_server PUBLIC cxx_std_20)

    add_library(drcctl_core STATIC api/legacy_control.cpp)
    target_include_directories(drcctl_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(drcctl_core PRIVATE drc_host)
    target_compile_features(drcctl_core PUBLIC cxx_std_20)
else()
    add_library(barista_drh_encoder INTERFACE)
    add_library(barista::drh_encoder ALIAS barista_drh_encoder)
    target_link_libraries(barista_drh_encoder INTERFACE barista_api)
    target_include_directories(barista_drh_encoder INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

    add_library(barista_drh_server INTERFACE)
    add_library(barista::drh_server ALIAS barista_drh_server)
    target_link_libraries(barista_drh_server INTERFACE barista_api barista_drh_encoder)
    target_include_directories(barista_drh_server INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
endif()

if(BUILD_TESTING)
    add_executable(barista_touch_mouse_tests tests/touch_mouse_tests.cpp)
    target_link_libraries(barista_touch_mouse_tests PRIVATE barista_core)
    add_test(NAME barista_touch_mouse_tests COMMAND barista_touch_mouse_tests)
    add_executable(barista_motion_calibration_tests tests/motion_calibration_tests.cpp)
    target_link_libraries(barista_motion_calibration_tests PRIVATE barista_api)
    add_test(NAME barista_motion_calibration_tests COMMAND barista_motion_calibration_tests)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(barista_subnet_conflict_tests tests/subnet_conflict_tests.cpp)
        target_link_libraries(barista_subnet_conflict_tests PRIVATE barista_gamepad_network)
        add_test(NAME barista_subnet_conflict_tests COMMAND barista_subnet_conflict_tests)
    endif()
    if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(barista_apphook_pixels_tests tests/app_hook_pixels_tests.cpp)
        target_link_libraries(barista_apphook_pixels_tests PRIVATE drc_ipc)
        add_test(NAME barista_apphook_pixels_tests COMMAND barista_apphook_pixels_tests)
    endif()
    if(WIN32)
        # Only endpoint discovery is replaced by a private test listener.
        add_executable(barista_windows_apphook_stream_test tests/windows_apphook_stream_test.cpp
            api/app_hook_windows.cpp api/app_hook_pixels.cpp)
        target_include_directories(barista_windows_apphook_stream_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_features(barista_windows_apphook_stream_test PRIVATE cxx_std_20)
        target_link_libraries(barista_windows_apphook_stream_test PRIVATE Threads::Threads ws2_32 bcrypt windowsapp)
        add_test(NAME barista_windows_apphook_stream COMMAND barista_windows_apphook_stream_test)
        set_tests_properties(barista_windows_apphook_stream PROPERTIES TIMEOUT 15)
    endif()
    add_executable(barista_desktop_input_tests tests/desktop_input_tests.cpp)
    target_link_libraries(barista_desktop_input_tests PRIVATE barista_core)
    add_test(NAME barista_desktop_input_tests COMMAND barista_desktop_input_tests)
    add_executable(barista_core_tests tests/core_tests.cpp)
    target_link_libraries(barista_core_tests PRIVATE barista_core barista_drh_server barista_drh_encoder)
    add_test(NAME barista_core_tests COMMAND barista_core_tests)

    if(BARISTA_BUILD_ENGINE)
        add_executable(drc_host_tests tests/pairing_tests.cpp)
        target_link_libraries(drc_host_tests PRIVATE drc_host)
        add_test(NAME drc_host_tests COMMAND drc_host_tests)

        add_executable(drc_nfc_tests tests/nfc_tests.cpp)
        target_link_libraries(drc_nfc_tests PRIVATE drc_host)
        add_test(NAME drc_nfc_tests COMMAND drc_nfc_tests)
        set_tests_properties(drc_nfc_tests PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)

        add_executable(drc_gamepad_media_tests tests/gamepad_media_tests.cpp)
        target_link_libraries(drc_gamepad_media_tests PRIVATE drc_host)
        add_test(NAME drc_gamepad_media_tests COMMAND drc_gamepad_media_tests)

        add_executable(ap_tsf_clock_tests tests/ap_tsf_clock_tests.cpp)
        target_include_directories(ap_tsf_clock_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_features(ap_tsf_clock_tests PRIVATE cxx_std_20)
        add_test(NAME ap_tsf_clock_tests COMMAND ap_tsf_clock_tests)
        add_executable(monitor_tsf_estimator_tests tests/monitor_tsf_estimator_tests.cpp)
        target_include_directories(monitor_tsf_estimator_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_features(monitor_tsf_estimator_tests PRIVATE cxx_std_20)
        add_test(NAME monitor_tsf_estimator_tests COMMAND monitor_tsf_estimator_tests)

        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_executable(drc_keyboard_ipc_tests tests/keyboard_ipc_tests.cpp)
            target_link_libraries(drc_keyboard_ipc_tests PRIVATE drc_ipc)
            add_test(NAME drc_keyboard_ipc_tests COMMAND drc_keyboard_ipc_tests)
            add_executable(drc_ipc_tests tests/app_hook_tests.cpp tests/app_hook_nfc_tests.cpp)
            target_link_libraries(drc_ipc_tests PRIVATE drc_ipc)
            add_test(NAME drc_ipc_tests COMMAND drc_ipc_tests)
        endif()

        add_executable(drcd_encoder_recon_probe tests/native_encoder_recon_probe.cpp)
        target_link_libraries(drcd_encoder_recon_probe PRIVATE barista_drh_encoder)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        find_program(DRCD_TEST_FFMPEG ffmpeg)
        if(Python3_Interpreter_FOUND)
            add_test(NAME drcd_replay_preparation_tests
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/prepare-real-replay-tests.py)
        endif()
        if(Python3_Interpreter_FOUND AND DRCD_TEST_FFMPEG)
            add_test(NAME drcd_encoder_reconstruction_tests
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/test-encoder-reconstruction.py
                    --probe $<TARGET_FILE:drcd_encoder_recon_probe>
                    --encoder $<TARGET_FILE:drcd_reencode_replay> --ffmpeg ${DRCD_TEST_FFMPEG})
            set_tests_properties(drcd_encoder_reconstruction_tests PROPERTIES TIMEOUT 60)
        endif()

        add_executable(drcd_packet_schedule_tests tests/video_packet_schedule_tests.cpp)
        target_link_libraries(drcd_packet_schedule_tests PRIVATE barista_drh_encoder)
        add_test(NAME drcd_packet_schedule_tests COMMAND drcd_packet_schedule_tests)

        add_executable(drcd_video_backpressure_tests tests/video_backpressure_tests.cpp)
        target_link_libraries(drcd_video_backpressure_tests PRIVATE barista_drh_encoder)
        target_link_options(drcd_video_backpressure_tests PRIVATE "LINKER:--wrap=sendto")
        add_test(NAME drcd_video_backpressure_tests COMMAND drcd_video_backpressure_tests)
        set_tests_properties(drcd_video_backpressure_tests PROPERTIES TIMEOUT 15)

        add_executable(drcd_keyboard_stream_tests tests/keyboard_stream_tests.cpp)
        target_link_libraries(drcd_keyboard_stream_tests PRIVATE barista_drh_encoder)
        add_test(NAME drcd_keyboard_stream_tests COMMAND drcd_keyboard_stream_tests)
        add_executable(drcd_software_keyboard_tests tests/software_keyboard_tests.cpp)
        target_link_libraries(drcd_software_keyboard_tests PRIVATE barista_drh_encoder)
        add_test(NAME drcd_software_keyboard_tests COMMAND drcd_software_keyboard_tests)
        add_executable(drcd_home_menu_tests tests/gamepad_home_menu_tests.cpp)
        target_link_libraries(drcd_home_menu_tests PRIVATE barista_drh_encoder)
        add_test(NAME drcd_home_menu_tests COMMAND drcd_home_menu_tests)

        add_executable(drcd_x264_encoder_tests tests/x264_encoder_tests.cpp)
        target_link_libraries(drcd_x264_encoder_tests PRIVATE barista_drh_encoder)
        add_test(NAME drcd_x264_encoder_tests COMMAND drcd_x264_encoder_tests)

        add_executable(drcd_h264_bit_writer_tests tests/h264_bit_writer_tests.cpp)
        target_link_libraries(drcd_h264_bit_writer_tests PRIVATE barista_drh_encoder)
        add_test(NAME drcd_h264_bit_writer_tests COMMAND drcd_h264_bit_writer_tests)

        add_executable(drcd_h264_cabac_tests tests/h264_cabac_tests.cpp)
        target_link_libraries(drcd_h264_cabac_tests PRIVATE barista_drh_encoder)
        add_test(NAME drcd_h264_cabac_tests COMMAND drcd_h264_cabac_tests)

        add_executable(drcd_h264_contexts_tests tests/h264_contexts_tests.cpp)
        target_link_libraries(drcd_h264_contexts_tests PRIVATE barista_drh_encoder)
        add_test(NAME drcd_h264_contexts_tests COMMAND drcd_h264_contexts_tests)

        add_executable(drcd_minih264_tests tests/minih264_tests.cpp)
        target_link_libraries(drcd_minih264_tests PRIVATE barista_drh_encoder)
        add_test(NAME drcd_minih264_tests COMMAND drcd_minih264_tests)

        add_executable(drcd_minih264_cabac_probe tests/minih264_cabac_probe.cpp)
        add_executable(drcd_h264_qp_skip_probe tests/h264_qp_skip_probe.cpp)
        target_link_libraries(drcd_h264_qp_skip_probe PRIVATE barista_drh_encoder)
        add_executable(drcd_native_encoder_benchmark tests/native_encoder_benchmark.cpp)
        target_link_libraries(drcd_native_encoder_benchmark PRIVATE barista_drh_encoder)
        target_link_libraries(drcd_minih264_cabac_probe PRIVATE barista_drh_encoder)
        if(Python3_Interpreter_FOUND AND DRCD_TEST_FFMPEG)
            add_test(NAME drcd_minih264_cabac_reconstruction
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/test-minih264-cabac.py
                    $<TARGET_FILE:drcd_minih264_cabac_probe> ${DRCD_TEST_FFMPEG})
            set_tests_properties(drcd_minih264_cabac_reconstruction PROPERTIES TIMEOUT 60)
            add_test(NAME drcd_minih264_planar_reconstruction
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/test-minih264-cabac.py
                    $<TARGET_FILE:drcd_minih264_cabac_probe> ${DRCD_TEST_FFMPEG} planar)
            set_tests_properties(drcd_minih264_planar_reconstruction PROPERTIES TIMEOUT 60)
            add_test(NAME drcd_minih264_fast_reconstruction
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/test-minih264-cabac.py
                    $<TARGET_FILE:drcd_minih264_cabac_probe> ${DRCD_TEST_FFMPEG} fast)
            set_tests_properties(drcd_minih264_fast_reconstruction PROPERTIES TIMEOUT 60)
            foreach(qp IN ITEMS 28 30)
                add_test(NAME drcd_minih264_qp${qp}_reconstruction
                    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/test-minih264-cabac.py
                        $<TARGET_FILE:drcd_minih264_cabac_probe> ${DRCD_TEST_FFMPEG} qp${qp})
                set_tests_properties(drcd_minih264_qp${qp}_reconstruction PROPERTIES TIMEOUT 60)
            endforeach()
            add_test(NAME drcd_h264_qp_after_skips
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/test-qp-after-skips.py
                    $<TARGET_FILE:drcd_h264_qp_skip_probe> ${DRCD_TEST_FFMPEG})
        endif()

        add_executable(drcd_format_slot_tests tests/format_slot_scheduler_tests.cpp)
        target_link_libraries(drcd_format_slot_tests PRIVATE barista_drh_encoder pthread)
        add_test(NAME drcd_format_slot_tests COMMAND drcd_format_slot_tests)
        set_tests_properties(drcd_format_slot_tests PROPERTIES TIMEOUT 10)

        add_executable(drcd_serial_sender_tests tests/serial_video_sender_tests.cpp)
        target_link_libraries(drcd_serial_sender_tests PRIVATE barista_drh_encoder pthread)
        add_test(NAME drcd_serial_sender_tests COMMAND drcd_serial_sender_tests)
        set_tests_properties(drcd_serial_sender_tests PROPERTIES TIMEOUT 10)

        add_executable(drcd_core_tests tests/server_core_tests.cpp)
        target_link_libraries(drcd_core_tests PRIVATE barista_drh_server)
        add_test(NAME drcd_core_tests COMMAND drcd_core_tests)

        add_executable(drcd_hostapd_output_tests tests/hostapd_output_tests.cpp)
        target_link_libraries(drcd_hostapd_output_tests PRIVATE barista_api)
        add_test(NAME drcd_hostapd_output_tests COMMAND drcd_hostapd_output_tests)

        add_executable(drcd_wifi_capability_tests tests/wifi_capability_tests.cpp)
        target_link_libraries(drcd_wifi_capability_tests PRIVATE barista_drh_server)
        add_test(NAME drcd_wifi_capability_tests COMMAND drcd_wifi_capability_tests)
        add_test(NAME drcd_fast_encode_tests COMMAND drcd_core_tests)
        set_tests_properties(drcd_fast_encode_tests PROPERTIES ENVIRONMENT "DRCD_FAST_ENCODE=1")
        add_test(NAME drcd_no_intra_refresh_tests COMMAND drcd_core_tests)
        set_tests_properties(drcd_no_intra_refresh_tests PROPERTIES ENVIRONMENT "DRCD_INTRA_REFRESH=0")

        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_executable(drcd_real_replay_tests tests/real_replay_tests.cpp)
            target_link_libraries(drcd_real_replay_tests PRIVATE barista_drh_server)

            add_executable(drcd_media_recovery_tests tests/media_recovery_tests.cpp)
            target_link_libraries(drcd_media_recovery_tests PRIVATE barista_drh_server)
            target_link_options(drcd_media_recovery_tests PRIVATE "-Wl,--wrap=sendto")
            add_test(NAME drcd_media_recovery_tests COMMAND drcd_media_recovery_tests)
            set_tests_properties(drcd_media_recovery_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 20)
            add_executable(drcd_app_hook_tests tests/app_hook_stream_tests.cpp)
            target_link_libraries(drcd_app_hook_tests PRIVATE barista_drh_server)
            add_test(NAME drcd_app_hook_tests COMMAND drcd_app_hook_tests)
            set_tests_properties(drcd_app_hook_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 15)
            add_test(NAME drcd_resumed_p_recovery_tests COMMAND drcd_app_hook_tests)
            set_tests_properties(drcd_resumed_p_recovery_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 15
                ENVIRONMENT "DRCD_TEST_RESUMED_P_REQUEST=1")
            add_test(NAME drcd_periodic_idr_tests COMMAND drcd_app_hook_tests)
            set_tests_properties(drcd_periodic_idr_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 15
                ENVIRONMENT "DRCD_TEST_PERIODIC_IDR=1")
            foreach(profile all_idr reference_audio combined)
                add_test(NAME drcd_${profile}_experiment_tests COMMAND drcd_app_hook_tests)
                set_tests_properties(drcd_${profile}_experiment_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 15)
            endforeach()
            set_tests_properties(drcd_all_idr_experiment_tests PROPERTIES ENVIRONMENT "DRCD_ALL_IDR=1")
            set_tests_properties(drcd_reference_audio_experiment_tests PROPERTIES ENVIRONMENT "DRCD_REFERENCE_AUDIO_TIME=1")
            set_tests_properties(drcd_combined_experiment_tests PROPERTIES ENVIRONMENT "DRCD_ALL_IDR=1;DRCD_REFERENCE_AUDIO_TIME=1")
            add_test(NAME drcd_no_intra_refresh_app_hook_tests COMMAND drcd_app_hook_tests)
            set_tests_properties(drcd_no_intra_refresh_app_hook_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 15
                ENVIRONMENT "DRCD_INTRA_REFRESH=0")
            add_test(NAME drcd_recovery_spacing_tests COMMAND drcd_app_hook_tests)
            set_tests_properties(drcd_recovery_spacing_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 15
                ENVIRONMENT "DRCD_IDR_PAUSE=1;DRCD_IDR_INIT=1;DRCD_SEND_TIME_VIDEO=1;DRCD_VIDEO_QP=32")
            add_test(NAME drcd_legacy_pacing_tests COMMAND drcd_app_hook_tests)
            set_tests_properties(drcd_legacy_pacing_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 15
                ENVIRONMENT "DRCD_CHUNK_PACING=0;DRCD_IDR_INIT=0;DRCD_SEND_TIME_VIDEO=0;DRCD_IDR_PAUSE=0;DRCD_VIDEO_QP=32")
        endif()

        add_executable(drcctl_core_tests tests/legacy_control_tests.cpp)
        target_link_libraries(drcctl_core_tests PRIVATE drcctl_core)
        add_test(NAME drcctl_core_tests COMMAND drcctl_core_tests)
    endif()
endif()
