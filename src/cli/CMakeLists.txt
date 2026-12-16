add_library(rightstamp_cli STATIC
	cliOptions.hpp
	cliParser.cpp
	cliParser.hpp
)
add_library(rightstamp::cli ALIAS rightstamp_cli)

target_link_libraries(rightstamp_cli
	PUBLIC
		rightstamp::util
	PRIVATE
		rightstamp_warnings
)
