add_library(rightstamp_templating STATIC
	templateContext.cpp
	templateContext.hpp
	templateEngine.cpp
	templateEngine.hpp
	templateValue.cpp
	templateValue.hpp
)
add_library(rightstamp::templating ALIAS rightstamp_templating)

target_link_libraries(rightstamp_templating
	PUBLIC
		rightstamp::util
	PRIVATE
		rightstamp_warnings
		re2::re2
)
