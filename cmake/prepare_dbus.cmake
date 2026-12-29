if(NOT DEFINED SOURCE_DIR)
    message(FATAL_ERROR "prepare_dbus.cmake needs SOURCE_DIR")
endif()

function(replace_text path old new)
    file(READ "${path}" content)
    string(FIND "${content}" "${old}" position)
    if(position EQUAL -1)
        return()
    endif()
    string(REPLACE "${old}" "${new}" content "${content}")
    file(WRITE "${path}" "${content}")
endfunction()

set(root_cmake "${SOURCE_DIR}/CMakeLists.txt")
replace_text("${root_cmake}" "find_package(EXPAT)\n" "")
replace_text("${root_cmake}"
    "if(NOT EXPAT_FOUND)\n    message(FATAL_ERROR \"expat not found!\")\nendif()\n"
    ""
)
replace_text("${root_cmake}"
    "    if (NOT PKG_CONFIG_FOUND)\n        message(SEND_ERROR \"pkg-config not found, this is required on Linux systems\")\n    endif()\n"
    ""
)
replace_text("${root_cmake}" "add_subdirectory( bus )\n" "")
replace_text("${root_cmake}" "add_subdirectory( tools )\n" "")
replace_text("${root_cmake}" "add_subdirectory( doc )\n" "")
replace_text("${root_cmake}"
    "\${CMAKE_SOURCE_DIR}/tools/check-runstatedir.sh"
    "\${CMAKE_CURRENT_SOURCE_DIR}/tools/check-runstatedir.sh"
)
replace_text("${SOURCE_DIR}/dbus/CMakeLists.txt"
    "add_library(dbus-1 SHARED"
    "add_library(dbus-1 STATIC"
)
replace_text("${SOURCE_DIR}/dbus/CMakeLists.txt"
    "target_link_libraries(dbus-1 \${CMAKE_THREAD_LIBS_INIT} \${SYSTEMD_LIBRARIES})"
    "target_link_libraries(dbus-1 \${CMAKE_THREAD_LIBS_INIT})"
)
