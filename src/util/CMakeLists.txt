add_library(rightstamp_util STATIC
	pathUtil.cpp
	pathUtil.hpp
	propertyValue.hpp
	regexPattern.cpp
	regexPattern.hpp
	result.hpp
)
add_library(rightstamp::util ALIAS rightstamp_util)

target_compile_features(rightstamp_util PUBLIC cxx_std_20)
target_include_directories(rightstamp_util PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(rightstamp_util
	PRIVATE
		rightstamp_warnings
		re2::re2
)
