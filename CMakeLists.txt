cmake_minimum_required(VERSION 3.20)
project(Qe5I1 C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

if(NOT WIN32)
    message(FATAL_ERROR "هذا المشروع لويندوز فقط (يُبنى على GitHub Actions)")
endif()
enable_language(RC)

set(QE5_VERSION "0.9.0" CACHE STRING "App version x.y.z")
string(REPLACE "." "," QE5_VERSION_RC "${QE5_VERSION},0")
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/src/version.h.in ${CMAKE_CURRENT_BINARY_DIR}/gen/version.h @ONLY)

# مصدر llama.cpp (يستنسخه ملف GitHub Actions إلى هنا)
set(LLAMA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/llama.cpp" CACHE PATH "llama.cpp source")
if(NOT EXISTS "${LLAMA_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "llama.cpp غير موجود في ${LLAMA_DIR}")
endif()

# مكتبات مشتركة + محركات CPU متعددة يختار منها البرنامج الأنسب لمعالج الجهاز وقت التشغيل
set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
set(GGML_BACKEND_DL ON CACHE BOOL "" FORCE)
set(GGML_CPU_ALL_VARIANTS ON CACHE BOOL "" FORCE)
set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_COMMON OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_APP OFF CACHE BOOL "" FORCE)
set(LLAMA_OPENSSL OFF CACHE BOOL "" FORCE)
set(LLAMA_CURL OFF CACHE BOOL "" FORCE)

# كل الـ exe والـ dll في مجلد واحد
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

add_subdirectory(${LLAMA_DIR} llama_build EXCLUDE_FROM_ALL)

add_executable(qe5i1 WIN32
    src/main.cpp
    src/engine.cpp
    src/app.rc
    src/app.manifest)
set_target_properties(qe5i1 PROPERTIES OUTPUT_NAME "Qe5I1")
set_source_files_properties(src/app.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ui/index.html")
target_include_directories(qe5i1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR}/gen)
target_compile_definitions(qe5i1 PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00)
target_compile_options(qe5i1 PRIVATE /utf-8 /W3)
target_link_libraries(qe5i1 PRIVATE llama ws2_32 shell32 ole32 comdlg32 advapi32 user32)
