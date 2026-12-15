find_package(Catch2 3 CONFIG REQUIRED)

add_executable(rightstamp_tests
	configDiscoveryTest.cpp
	configLoaderTest.cpp
	documentProcessorTest.cpp
	pathMatcherTest.cpp
	preambleTest.cpp
	scopeResolverTest.cpp
	smokeTest.cpp
	styleRegistryTest.cpp
	templateEngineTest.cpp
)

target_link_libraries(rightstamp_tests
	PRIVATE
		rightstamp_lib
		rightstamp_warnings
		Catch2::Catch2WithMain
)

include(Catch)
catch_discover_tests(rightstamp_tests)

add_test(
	NAME checkFilenames
	COMMAND "${CMAKE_COMMAND}"
		"-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
		-P "${CMAKE_SOURCE_DIR}/cmake/checkFilenames.cmake"
)
