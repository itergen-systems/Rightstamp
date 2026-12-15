cmake_minimum_required(VERSION 3.25)

option(RIGHTSTAMP_BUILD_TESTS "Build the Rightstamp test suite" ON)
option(RIGHTSTAMP_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

if(RIGHTSTAMP_BUILD_TESTS)
	list(APPEND VCPKG_MANIFEST_FEATURES "tests")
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

add_library(rightstamp_lib STATIC
	src/app.cpp
	src/app.hpp
	src/config/config.cpp
	src/config/config.hpp
	src/config/configDiscovery.cpp
	src/config/configDiscovery.hpp
	src/config/configLoader.cpp
	src/config/configLoader.hpp
	src/config/pathMatcher.cpp
	src/config/pathMatcher.hpp
	src/config/scopeResolver.cpp
	src/config/scopeResolver.hpp
	src/document/documentProcessor.cpp
	src/document/documentProcessor.hpp
	src/document/preamble.cpp
	src/document/preamble.hpp
	src/git/historyProvider.hpp
	src/style/commentStyle.cpp
	src/style/commentStyle.hpp
	src/style/styleRegistry.cpp
	src/style/styleRegistry.hpp
	src/templating/templateContext.cpp
	src/templating/templateContext.hpp
	src/templating/templateEngine.cpp
	src/templating/templateEngine.hpp
	src/templating/templateValue.cpp
	src/templating/templateValue.hpp
	src/util/result.hpp
)

target_compile_features(rightstamp_lib PUBLIC cxx_std_20)
target_include_directories(rightstamp_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(rightstamp_lib PUBLIC RIGHTSTAMP_VERSION="${PROJECT_VERSION}")
target_link_libraries(rightstamp_lib
	PRIVATE
		rightstamp_warnings
		re2::re2
		tomlplusplus::tomlplusplus
)

add_executable(rightstamp
	src/main.cpp
)

target_link_libraries(rightstamp
	PRIVATE
		rightstamp_lib
		rightstamp_warnings
)

include(CTest)
if(RIGHTSTAMP_BUILD_TESTS AND BUILD_TESTING)
	add_subdirectory(tests)
endif()
