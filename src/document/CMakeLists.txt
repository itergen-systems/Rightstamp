add_library(rightstamp_document STATIC
	documentProcessor.cpp
	documentProcessor.hpp
	preamble.cpp
	preamble.hpp
)
add_library(rightstamp::document ALIAS rightstamp_document)

target_link_libraries(rightstamp_document
	PUBLIC
		rightstamp::style
		rightstamp::util
	PRIVATE
		rightstamp_warnings
		re2::re2
)
