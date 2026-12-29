add_library(mote_sqlite STATIC
    ${CMAKE_SOURCE_DIR}/third_party/sqlite/sqlite3.c
)
target_include_directories(mote_sqlite SYSTEM PUBLIC
    ${CMAKE_SOURCE_DIR}/third_party/sqlite
)
target_compile_definitions(mote_sqlite PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_DQS=0
    SQLITE_DEFAULT_MEMSTATUS=0
    SQLITE_DEFAULT_PCACHE_INITSZ=0
    SQLITE_MAX_MMAP_SIZE=0
    SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_OMIT_DEPRECATED
    SQLITE_OMIT_SHARED_CACHE
    SQLITE_LIKE_DOESNT_MATCH_BLOBS
    SQLITE_ENABLE_FTS5
)
target_compile_options(mote_sqlite PRIVATE -w)
set_target_properties(mote_sqlite PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(mote_yyjson STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../yyjson/src/yyjson.c
)
target_include_directories(mote_yyjson SYSTEM PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../yyjson/src
)
target_compile_options(mote_yyjson PRIVATE -w)

add_library(mote_opusfile STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../opusfile/src/info.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../opusfile/src/internal.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../opusfile/src/opusfile.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../opusfile/src/stream.c
)
target_include_directories(mote_opusfile SYSTEM PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../opusfile/include
)
target_include_directories(mote_opusfile SYSTEM PRIVATE
    ${CMAKE_BINARY_DIR}/third_party/ogg/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../ogg/include
)
target_link_libraries(mote_opusfile PUBLIC ogg opus)
target_compile_options(mote_opusfile PRIVATE -w)
set_target_properties(mote_opusfile PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(mote_miniaudio STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/miniaudio_impl.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../stb/stb_vorbis.c
)
target_include_directories(mote_miniaudio SYSTEM PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../miniaudio
    ${CMAKE_CURRENT_SOURCE_DIR}/../stb
)
target_link_libraries(mote_miniaudio PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m)
set_target_properties(mote_miniaudio PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(mote_opus INTERFACE)
target_link_libraries(mote_opus INTERFACE opus ogg)
