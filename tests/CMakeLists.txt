add_executable(mote_tests
    main.cpp
    audio.cpp
    playback.cpp
    metadata.cpp
    library.cpp
    app.cpp
    hardening.cpp
)
if(TARGET mote_network AND UNIX)
    target_sources(mote_tests PRIVATE remote.cpp remote_account.cpp oauth.cpp browser_signin.cpp)
endif()
target_include_directories(mote_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(mote_tests SYSTEM PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/mbedtls/include
    ${CMAKE_SOURCE_DIR}/third_party/mbedtls/3rdparty/everest/include
    ${CMAKE_SOURCE_DIR}/third_party/mbedtls/3rdparty/p256-m
    ${CMAKE_SOURCE_DIR}/third_party/mbedtls/3rdparty/p256-m/p256-m
)
target_compile_definitions(mote_tests PRIVATE MOTE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
target_link_libraries(mote_tests PRIVATE mote_lib)
add_test(NAME mote_tests COMMAND mote_tests)
add_test(NAME mote_hardening COMMAND $<TARGET_FILE:mote_tests> hardening_)
set_tests_properties(mote_hardening PROPERTIES TIMEOUT 120)
find_program(DBUS_RUN_SESSION dbus-run-session)
find_program(BUSCTL busctl)
if(DBUS_RUN_SESSION AND BUSCTL)
    add_test(
        NAME mpris_integration
        COMMAND ${DBUS_RUN_SESSION} -- sh ${CMAKE_CURRENT_SOURCE_DIR}/mpris.sh
            $<TARGET_FILE:mote> ${CMAKE_CURRENT_SOURCE_DIR}/fixtures
    )
    set_tests_properties(mpris_integration PROPERTIES TIMEOUT 30)
endif()
find_program(XVFB_RUN xvfb-run)
find_program(XDOTOOL xdotool)
find_program(PYTHON3 python3)
if(XVFB_RUN AND XDOTOOL AND PYTHON3)
    add_test(
        NAME ui_smoke
        COMMAND ${XVFB_RUN} -a -s "-screen 0 1280x720x24"
            sh ${CMAKE_CURRENT_SOURCE_DIR}/ui_smoke.sh
            $<TARGET_FILE:mote>
            ${CMAKE_CURRENT_SOURCE_DIR}/fixtures
            ${CMAKE_CURRENT_SOURCE_DIR}/ui_smoke_seed.py
            ${PYTHON3}
    )
    set_tests_properties(ui_smoke PROPERTIES TIMEOUT 90)
endif()
