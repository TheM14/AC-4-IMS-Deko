cmake_minimum_required(VERSION 3.20)

# Read the public version at configure time and reconfigure when it changes.
set(ac4ims_version_header "${CMAKE_CURRENT_SOURCE_DIR}/include/ac4ims/version.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ac4ims_version_header}")
file(READ "${ac4ims_version_header}" ac4ims_version_text)
if(NOT ac4ims_version_text MATCHES [=[version\[\] *= *"([0-9]+\.[0-9]+\.[0-9]+)"]=])
    message(FATAL_ERROR "Expected a major.minor.patch version in include/ac4ims/version.h")
endif()
project(ac4ims VERSION "${CMAKE_MATCH_1}" LANGUAGES CXX)

add_library(ac4ims STATIC
    include/ac4ims/decoder.h include/ac4ims/version.h
    src/asf_tables.h src/aspx_tables.h src/ims_tables.h src/qmf_tables.h src/table_types.h
    src/bitstream/ac4_tables.h src/bitstream/asf_huffman_tables.h
    src/bitstream/aspx_huffman_tables.h src/bitstream/ims_huffman_tables.h
    src/bits.h src/aspx.h src/dsp.h src/media.h src/renderer.h src/foundation/mini_json.h
    src/bitstream.cpp src/asf.cpp src/transforms.cpp
    src/envelopes.cpp src/extension.cpp src/decoder.cpp
    src/foundation/mini_json.cpp src/room.cpp src/npz.cpp src/renderer.cpp
    src/media.cpp src/mp4.cpp
)
get_target_property(ac4ims_sources ac4ims SOURCES)
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${ac4ims_sources})
target_compile_features(ac4ims PUBLIC cxx_std_20)
target_include_directories(ac4ims PUBLIC include PRIVATE src)
set(ZLIB_USE_STATIC_LIBS ON)
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
    target_link_libraries(ac4ims PRIVATE ZLIB::ZLIB)
    target_compile_definitions(ac4ims PRIVATE AC4IMS_ZLIB)
endif()
if(MSVC)
    target_compile_options(ac4ims PRIVATE /W4 /permissive- /fp:precise /utf-8 /MP)
else()
    target_compile_options(ac4ims PRIVATE -Wall -Wextra -Wpedantic -ffp-contract=off)
endif()

add_executable(ac4ims_cli src/cli.cpp src/pcm_output.cpp src/pcm_output.h)
target_link_libraries(ac4ims_cli PRIVATE ac4ims)
# Keep the MSVC import library path distinct from the static decoder.
set_target_properties(ac4ims_cli PROPERTIES OUTPUT_NAME ac4ims ARCHIVE_OUTPUT_NAME ac4ims_cli)
if(MINGW)
    target_link_options(ac4ims_cli PRIVATE -municode)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    # The CLI stays at the archive root so it can also serve as the player backend.
    install(TARGETS ac4ims_cli RUNTIME DESTINATION .)
    install(TARGETS ac4ims ARCHIVE DESTINATION lib)
    install(FILES include/ac4ims/decoder.h include/ac4ims/version.h DESTINATION include/ac4ims)
    install(FILES LICENSE DESTINATION .)

    include(CTest)
    if(BUILD_TESTING)
        add_test(NAME cli_version COMMAND ac4ims_cli --version)
        set_tests_properties(cli_version PROPERTIES PASS_REGULAR_EXPRESSION "^ac4ims ${PROJECT_VERSION}[\r\n]*$")

        add_executable(native_tests tests/native_tests.cpp)
        target_link_libraries(native_tests PRIVATE ac4ims)
        add_test(NAME native_decoder COMMAND native_tests)

        add_executable(media_tests tests/media_tests.cpp tests/fixtures.h)
        target_link_libraries(media_tests PRIVATE ac4ims)
        set(test_dir "testdata/$<CONFIG>")
        add_test(NAME native_player COMMAND media_tests "${test_dir}")
        set_tests_properties(native_player PROPERTIES FIXTURES_SETUP synthetic_audio)
        add_test(NAME native_cli COMMAND "${CMAKE_COMMAND}"
            "-DCLI=$<TARGET_FILE:ac4ims_cli>" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli.cmake")
        set_tests_properties(native_cli PROPERTIES FIXTURES_REQUIRED synthetic_audio
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${test_dir}")

        add_executable(seek_check tests/seek_check.cpp)
        target_link_libraries(seek_check PRIVATE ac4ims)
        if(MINGW)
            target_link_options(seek_check PRIVATE -municode)
        endif()
    endif()
endif()
