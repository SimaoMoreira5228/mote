file(GLOB MOTE_MIGRATION_FILES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/library/migrations/*.sql
)
set(MOTE_GENERATED_MIGRATIONS "${CMAKE_CURRENT_BINARY_DIR}/generated/migrations_generated.hpp")
add_custom_command(
    OUTPUT "${MOTE_GENERATED_MIGRATIONS}"
    COMMAND ${CMAKE_COMMAND}
        -DMIGRATIONS_DIR=${CMAKE_CURRENT_SOURCE_DIR}/library/migrations
        -DOUTPUT=${MOTE_GENERATED_MIGRATIONS}
        -P ${CMAKE_SOURCE_DIR}/cmake/embed_migrations.cmake
    DEPENDS ${MOTE_MIGRATION_FILES} ${CMAKE_SOURCE_DIR}/cmake/embed_migrations.cmake
)
add_custom_target(mote_migrations DEPENDS "${MOTE_GENERATED_MIGRATIONS}")

set(MOTE_GENERATED_FONTS_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(MOTE_GEIST_REGULAR "${MOTE_GENERATED_FONTS_DIR}/geist_regular_generated.hpp")
set(MOTE_GEIST_SEMIBOLD "${MOTE_GENERATED_FONTS_DIR}/geist_semibold_generated.hpp")
add_custom_command(
    OUTPUT "${MOTE_GEIST_REGULAR}"
    COMMAND ${CMAKE_COMMAND}
        -DINPUT=${CMAKE_SOURCE_DIR}/third_party/geist/Geist-Regular.ttf
        -DOUTPUT=${MOTE_GEIST_REGULAR}
        -DSYMBOL=kGeistRegular
        -P ${CMAKE_SOURCE_DIR}/cmake/embed_font.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/third_party/geist/Geist-Regular.ttf
        ${CMAKE_SOURCE_DIR}/cmake/embed_font.cmake
)
add_custom_command(
    OUTPUT "${MOTE_GEIST_SEMIBOLD}"
    COMMAND ${CMAKE_COMMAND}
        -DINPUT=${CMAKE_SOURCE_DIR}/third_party/geist/Geist-SemiBold.ttf
        -DOUTPUT=${MOTE_GEIST_SEMIBOLD}
        -DSYMBOL=kGeistSemiBold
        -P ${CMAKE_SOURCE_DIR}/cmake/embed_font.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/third_party/geist/Geist-SemiBold.ttf
        ${CMAKE_SOURCE_DIR}/cmake/embed_font.cmake
)
add_custom_target(mote_fonts DEPENDS "${MOTE_GEIST_REGULAR}" "${MOTE_GEIST_SEMIBOLD}")

add_library(mote_lib STATIC
    core/clock.cpp
    core/environment.cpp
    core/file_stream.cpp
    core/hash.cpp
    core/path.cpp
    audio/decoder.cpp
    audio/playback_engine.cpp
    audio/webm_opus.cpp
    media/metadata.cpp
    media/ogg_opus_writer.cpp
    media/tags.cpp
    media/id3.cpp
    media/flac.cpp
    media/ogg.cpp
    media/wav.cpp
    media/artwork.cpp
    media/scanner.cpp
    library/database.cpp
    library/query_sql.cpp
    library/library_tracks.cpp
    library/library_collections.cpp
    app/app.cpp
    app/app_actions.cpp
    app/app_benchmark.cpp
    app/app_download.cpp
    app/app_events.cpp
    app/app_remote.cpp
    app/app_remote_browse.cpp
    app/app_remote_edit.cpp
    app/paths.cpp
    app/worker.cpp
    platform/mpris.cpp
    ui/renderer.cpp
    ui/text.cpp
    ui/ui.cpp
    ui/draw.cpp
    ui/artwork_cache.cpp
    ui/views_shell.cpp
    ui/views_library.cpp
    ui/views_search.cpp
    ui/views_remote.cpp
    ui/views_remote_edit.cpp
    ui/views_now_settings.cpp
)
target_include_directories(mote_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_include_directories(mote_lib SYSTEM PUBLIC
    ${CMAKE_SOURCE_DIR}/third_party/safe-cxx-std
)
target_include_directories(mote_lib PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
add_dependencies(mote_lib mote_migrations mote_fonts)
target_include_directories(mote_lib SYSTEM PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/curl/include
    ${CMAKE_SOURCE_DIR}/third_party/mbedtls/include
    ${CMAKE_SOURCE_DIR}/third_party/opus/include
    ${CMAKE_SOURCE_DIR}/third_party/ogg/include
    ${CMAKE_BINARY_DIR}/third_party/ogg/include
)
target_link_libraries(mote_lib PUBLIC
    SDL3::SDL3
    mote_miniaudio
    mote_opusfile
    mote_sqlite
    mote_yyjson
    Threads::Threads
)
target_link_libraries(mote_lib PRIVATE mbedcrypto)
if(TARGET mote_network)
    target_sources(mote_lib PRIVATE
        remote/http_client.cpp
        remote/range_source.cpp
        remote/credentials_platform.cpp
        remote/download.cpp
        remote/oauth.cpp
        ui/remote_artwork.cpp
        remote/browser_signin.cpp
        remote/ytmusic.cpp
        remote/ytmusic_catalog_response.cpp
        remote/ytmusic_player_response.cpp
        remote/ytmusic_response.cpp
        remote/json.cpp
        remote/account_service.cpp
        remote/account_operations.cpp
        remote/account_history.cpp
    )
    target_link_libraries(mote_lib PUBLIC mote_network)
endif()
if(TARGET dbus-1)
    target_link_libraries(mote_lib PUBLIC dbus-1)
    target_compile_definitions(mote_lib PUBLIC MOTE_HAVE_DBUS=1)
endif()

add_executable(mote main.cpp)
target_link_libraries(mote PRIVATE mote_lib)
