add_library(rightstamp_config STATIC
	config.cpp
	config.hpp
	configDiscovery.cpp
	configDiscovery.hpp
	configLoader.cpp
	configLoader.hpp
	pathMatcher.cpp
	pathMatcher.hpp
	scopeResolver.cpp
	scopeResolver.hpp
)
add_library(rightstamp::config ALIAS rightstamp_config)

target_link_libraries(rightstamp_config
	PUBLIC
		rightstamp::style
		rightstamp::util
	PRIVATE
		rightstamp::templating
		rightstamp_warnings
		re2::re2
		tomlplusplus::tomlplusplus
)
