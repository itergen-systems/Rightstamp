add_library(rightstamp_engine STATIC
	atomicFileWriter.cpp
	atomicFileWriter.hpp
	pipeline.cpp
	pipeline.hpp
)
add_library(rightstamp::engine ALIAS rightstamp_engine)

target_link_libraries(rightstamp_engine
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
