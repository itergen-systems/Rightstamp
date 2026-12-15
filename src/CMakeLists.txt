add_subdirectory(util)
add_subdirectory(style)
add_subdirectory(templating)
add_subdirectory(document)
add_subdirectory(git)
add_subdirectory(config)

add_library(rightstamp_lib STATIC
	app.cpp
	app.hpp
)
add_library(rightstamp::lib ALIAS rightstamp_lib)

target_compile_definitions(rightstamp_lib PUBLIC RIGHTSTAMP_VERSION="${PROJECT_VERSION}")
target_link_libraries(rightstamp_lib
	PUBLIC
		rightstamp::config
		rightstamp::document
		rightstamp::git
		rightstamp::style
		rightstamp::templating
		rightstamp::util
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
