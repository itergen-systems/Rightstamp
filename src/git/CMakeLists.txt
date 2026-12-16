add_library(rightstamp_git STATIC
	gitCliHistoryProvider.cpp
	gitCliHistoryProvider.hpp
	historyProvider.hpp
	processRunner.cpp
	processRunner.hpp
	yearResolver.cpp
	yearResolver.hpp
)
add_library(rightstamp::git ALIAS rightstamp_git)

target_link_libraries(rightstamp_git
	PUBLIC
		rightstamp::util
	PRIVATE
		rightstamp_warnings
)
