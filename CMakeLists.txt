cmake_minimum_required(VERSION 3.16)

project(mdx_range_tool LANGUAGES CXX)

add_executable(mdx-range mdx_range.cpp)
target_compile_features(mdx-range PRIVATE cxx_std_17)

if(WIN32)
    target_link_libraries(mdx-range PRIVATE windowscodecs ole32)
endif()

if(MSVC)
    target_compile_options(mdx-range PRIVATE /W4 /permissive-)
endif()

if(MINGW)
    # MinGW needs this switch when the program entry point is wmain.
    target_link_options(mdx-range PRIVATE -municode)
endif()
