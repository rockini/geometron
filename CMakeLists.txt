# Build alternativa alla soluzione Visual Studio (Linux/macOS/CI).
# Il progetto principale resta geometron.sln (Visual Studio 2022).
cmake_minimum_required(VERSION 3.16)
project(geometron CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# GEOS: si usa SOLO l'API C (geos_c).
find_package(GEOS 3.11 CONFIG QUIET)
if(GEOS_FOUND)
  set(GEOS_C_TARGET GEOS::geos_c)
else()
  find_path(GEOS_INCLUDE_DIR geos_c.h REQUIRED)
  find_library(GEOS_C_LIBRARY NAMES geos_c REQUIRED)
  add_library(geos_c_imported UNKNOWN IMPORTED)
  set_target_properties(geos_c_imported PROPERTIES
    IMPORTED_LOCATION "${GEOS_C_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${GEOS_INCLUDE_DIR}")
  set(GEOS_C_TARGET geos_c_imported)
endif()

find_package(OpenMP)

add_library(geometron_lib STATIC
  src/core/args.cpp
  src/core/command.cpp
  src/core/geos_context.cpp
  src/io/file_util.cpp
  src/io/shp_file.cpp
  src/io/dbf_file.cpp
  src/io/shapefile_layer.cpp
  src/algo/line_snapper.cpp
  src/commands/common.cpp
  src/commands/info_command.cpp
  src/commands/snap_command.cpp
  src/commands/builtin_commands.cpp
)
target_include_directories(geometron_lib PUBLIC src)
# Solo funzioni rientranti (_r) di GEOS: le non rientranti non sono nemmeno dichiarate.
target_compile_definitions(geometron_lib PUBLIC GEOS_USE_ONLY_R_API)
target_link_libraries(geometron_lib PUBLIC ${GEOS_C_TARGET})
if(OpenMP_CXX_FOUND)
  target_link_libraries(geometron_lib PUBLIC OpenMP::OpenMP_CXX)
endif()
if(MSVC)
  target_compile_options(geometron_lib PUBLIC /W4 /utf-8 /permissive-)
  target_compile_definitions(geometron_lib PUBLIC _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(geometron_lib PRIVATE -Wall -Wextra)
endif()

add_executable(geometron src/app/main.cpp)
target_link_libraries(geometron PRIVATE geometron_lib)

add_executable(geometron_tests tests/test_main.cpp)
target_link_libraries(geometron_tests PRIVATE geometron_lib)

enable_testing()
add_test(NAME geometron_tests COMMAND geometron_tests)
