cmake_minimum_required(VERSION 3.16)
project(teaching_management LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)

add_library(teaching_core src/grade_book.cpp)
target_include_directories(teaching_core PUBLIC include)
target_compile_features(teaching_core PUBLIC cxx_std_17)

add_library(teaching_csv src/csv_store.cpp)
target_link_libraries(teaching_csv PUBLIC teaching_core)

add_executable(teaching src/main.cpp)
target_link_libraries(teaching PRIVATE teaching_csv)

option(TEACHING_BUILD_HTTP "Build the local HTTP server for the teaching workbench" OFF)
if(TEACHING_BUILD_HTTP)
    include(FetchContent)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF)
    set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF)
    set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF)
    set(HTTPLIB_USE_ZSTD_IF_AVAILABLE OFF)
    set(HTTPLIB_INSTALL OFF)
    FetchContent_Declare(httplib
        URL https://codeload.github.com/yhirose/cpp-httplib/tar.gz/refs/tags/v0.67.0
        URL_HASH SHA256=be711ddaf7a3655d8f23aa5655709250b24d247aedd4b2629989d18b6164e5be)
    FetchContent_Declare(nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
        URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa)
    FetchContent_MakeAvailable(httplib nlohmann_json)

    add_executable(teaching_http src/http_server.cpp)
    target_link_libraries(teaching_http PRIVATE teaching_csv httplib::httplib nlohmann_json::nlohmann_json)
    target_compile_definitions(teaching_http PRIVATE TEACHING_FRONTEND_PATH="${CMAKE_CURRENT_SOURCE_DIR}/frontend/teaching-management.html")
endif()
