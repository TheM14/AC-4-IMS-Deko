cmake_minimum_required(VERSION 3.20)
project(ac4ims_package_test LANGUAGES CXX)
enable_testing()

# Build a player against only the public headers and the installed static library.
if(NOT PACKAGE_DIR OR NOT TEST_DATA_DIR)
    message(FATAL_ERROR "Set PACKAGE_DIR and TEST_DATA_DIR to the installation and synthetic test data")
endif()
get_filename_component(root "${PACKAGE_DIR}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
get_filename_component(data "${TEST_DATA_DIR}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
set(cli "${root}/ac4ims${CMAKE_EXECUTABLE_SUFFIX}")
set(lib "${root}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}ac4ims${CMAKE_STATIC_LIBRARY_SUFFIX}")
foreach(path IN ITEMS "${cli}" "${lib}" "${root}/LICENSE" "${root}/include/ac4ims/decoder.h"
                      "${root}/include/ac4ims/version.h")
    file(SIZE "${path}" size)
    if(NOT size)
        message(FATAL_ERROR "Empty package file: ${path}")
    endif()
endforeach()

add_executable(seek_check ../seek_check.cpp)
target_compile_features(seek_check PRIVATE cxx_std_20)
target_include_directories(seek_check PRIVATE "${root}/include")
target_link_libraries(seek_check PRIVATE "${lib}")
if(MINGW)
    target_link_options(seek_check PRIVATE -municode)
endif()
add_test(NAME package_stereo COMMAND seek_check "${data}/synthetic.ac4")
add_test(NAME package_binaural COMMAND seek_check "${data}/fragment.mov" "${data}/synthetic.personalized_headphone")
add_test(NAME package_paired COMMAND seek_check "${data}/synthetic.ac4" "${data}/synthetic.personalized_headphone" --paired)

# Run the WAV and streaming checks in an isolated directory with the shipped CLI.
file(COPY "${data}/synthetic.ac4" "${data}/synthetic.personalized_headphone" DESTINATION "${CMAKE_BINARY_DIR}")
add_test(NAME package_cli COMMAND "${CMAKE_COMMAND}" "-DCLI=${cli}" -P "${CMAKE_CURRENT_SOURCE_DIR}/../cli.cmake")
