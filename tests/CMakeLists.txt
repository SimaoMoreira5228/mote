add_executable(mote_tests
    test_main.cpp
    test_audio.cpp
    test_playback.cpp
    test_metadata.cpp
    test_library.cpp
    test_app.cpp
    test_hardening.cpp
)
if(TARGET mote_network AND UNIX)
    target_sources(mote_tests PRIVATE test_remote.cpp test_remote_account.cpp test_oauth.cpp test_browser_signin.cpp)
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
        COMMAND ${DBUS_RUN_SESSION} -- sh ${CMAKE_CURRENT_SOURCE_DIR}/test_mpris.sh
            $<TARGET_FILE:mote> ${CMAKE_CURRENT_SOURCE_DIR}/fixtures
    )
    set_tests_properties(mpris_integration PROPERTIES TIMEOUT 30)
endif()
