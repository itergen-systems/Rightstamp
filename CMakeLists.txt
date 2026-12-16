cmake_minimum_required(VERSION 3.25)

option(RIGHTSTAMP_BUILD_TESTS "Build the Rightstamp test suite" ON)
option(RIGHTSTAMP_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(RIGHTSTAMP_STATIC_STDLIB "Link libstdc++ and libgcc statically on Linux" OFF)
set(RIGHTSTAMP_VERSION_OVERRIDE "" CACHE STRING "Override embedded Rightstamp version (e.g. from release tag)")

if(RIGHTSTAMP_BUILD_TESTS)
	list(APPEND VCPKG_MANIFEST_FEATURES "tests")
endif()

if(VCPKG_TARGET_TRIPLET MATCHES "-static$" AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

project(Rightstamp
	VERSION 0.1.0
	DESCRIPTION "IDE-agnostic copyright header automation for git repositories"
	LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_library(rightstamp_warnings INTERFACE)
if(MSVC)
	target_compile_options(rightstamp_warnings INTERFACE
		/W4
		/permissive-
		/utf-8
		/Zc:__cplusplus
		$<$<BOOL:${RIGHTSTAMP_WARNINGS_AS_ERRORS}>:/WX>
	)
else()
	target_compile_options(rightstamp_warnings INTERFACE
		-Wall
		-Wextra
		-Wpedantic
		-Wconversion
		-Wsign-conversion
		-Wshadow
		-Wnon-virtual-dtor
		$<$<BOOL:${RIGHTSTAMP_WARNINGS_AS_ERRORS}>:-Werror>
	)
endif()

find_package(re2 CONFIG REQUIRED)
find_package(tomlplusplus CONFIG REQUIRED)

add_subdirectory(src)

include(CTest)
if(RIGHTSTAMP_BUILD_TESTS AND BUILD_TESTING)
	add_subdirectory(tests)
endif()
