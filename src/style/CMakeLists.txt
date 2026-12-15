add_library(rightstamp_style STATIC
	commentStyle.cpp
	commentStyle.hpp
	styleRegistry.cpp
	styleRegistry.hpp
)
add_library(rightstamp::style ALIAS rightstamp_style)

target_link_libraries(rightstamp_style
	PUBLIC
		rightstamp::util
	PRIVATE
		rightstamp_warnings
)
