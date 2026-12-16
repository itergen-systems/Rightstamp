add_subdirectory(util)
add_subdirectory(style)
add_subdirectory(templating)
add_subdirectory(document)
add_subdirectory(git)
add_subdirectory(config)
add_subdirectory(cli)
add_subdirectory(engine)

add_library(rightstamp_lib STATIC
	app.cpp
	app.hpp
)
add_library(rightstamp::lib ALIAS rightstamp_lib)

if(RIGHTSTAMP_VERSION_OVERRIDE STREQUAL "")
	set(RIGHTSTAMP_EFFECTIVE_VERSION "${PROJECT_VERSION}")
else()
	set(RIGHTSTAMP_EFFECTIVE_VERSION "${RIGHTSTAMP_VERSION_OVERRIDE}")
endif()
target_compile_definitions(rightstamp_lib PUBLIC RIGHTSTAMP_VERSION="${RIGHTSTAMP_EFFECTIVE_VERSION}")
target_link_libraries(rightstamp_lib
	PUBLIC
		rightstamp::cli
		rightstamp::engine
	PRIVATE
		rightstamp_warnings
)

add_executable(rightstamp
	main.cpp
)

target_link_libraries(rightstamp
	PRIVATE
		rightstamp::lib
		rightstamp_warnings
)

if(RIGHTSTAMP_STATIC_STDLIB AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
	target_link_options(rightstamp PRIVATE -static-libstdc++ -static-libgcc)
endif()
