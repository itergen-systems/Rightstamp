add_library(rightstamp_git INTERFACE)
add_library(rightstamp::git ALIAS rightstamp_git)

target_sources(rightstamp_git
	INTERFACE
		"${CMAKE_CURRENT_SOURCE_DIR}/historyProvider.hpp"
)

target_link_libraries(rightstamp_git
	INTERFACE
		rightstamp::util
)
