if(NOT DEFINED INPUT OR NOT DEFINED OUTPUT OR NOT DEFINED SYMBOL)
    message(FATAL_ERROR "embed_font.cmake needs INPUT, OUTPUT and SYMBOL")
endif()

file(READ "${INPUT}" bytes HEX)
string(LENGTH "${bytes}" hex_length)
math(EXPR byte_count "${hex_length} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," formatted "${bytes}")
get_filename_component(output_dir "${OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${output_dir}")
file(WRITE "${OUTPUT}"
    "#pragma once\n"
    "#include <cstddef>\n"
    "namespace mote::fonts {\n"
    "inline constexpr unsigned char ${SYMBOL}[] = {${formatted}};\n"
    "inline constexpr std::size_t ${SYMBOL}Size = ${byte_count};\n"
    "}\n"
)
