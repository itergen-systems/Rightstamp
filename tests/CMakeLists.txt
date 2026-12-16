find_package(Catch2 3 CONFIG REQUIRED)
include(Catch)

function(rightstamp_add_test_suite TARGET_NAME)
	cmake_parse_arguments(ARG "" "" "SOURCES;LIBS" ${ARGN})

	add_executable("${TARGET_NAME}" ${ARG_SOURCES})
	target_link_libraries("${TARGET_NAME}"
		PRIVATE
			${ARG_LIBS}
			rightstamp_warnings
			Catch2::Catch2WithMain
	)
	catch_discover_tests("${TARGET_NAME}")
endfunction()

rightstamp_add_test_suite(rightstamp_config_tests
	SOURCES
		configDiscoveryTest.cpp
		configLoaderTest.cpp
		pathMatcherTest.cpp
		scopeResolverTest.cpp
	LIBS
		rightstamp::config
)

rightstamp_add_test_suite(rightstamp_style_tests
	SOURCES
		styleRegistryTest.cpp
	LIBS
		rightstamp::style
)

rightstamp_add_test_suite(rightstamp_document_tests
	SOURCES
		documentProcessorTest.cpp
		preambleTest.cpp
	LIBS
		rightstamp::document
)

rightstamp_add_test_suite(rightstamp_templating_tests
	SOURCES
		templateEngineTest.cpp
	LIBS
		rightstamp::templating
)

rightstamp_add_test_suite(rightstamp_git_tests
	SOURCES
		gitHistoryTest.cpp
		yearResolverTest.cpp
	LIBS
		rightstamp::git
)

rightstamp_add_test_suite(rightstamp_cli_tests
	SOURCES
		cliParserTest.cpp
	LIBS
		rightstamp::cli
)

rightstamp_add_test_suite(rightstamp_engine_tests
	SOURCES
		pipelineTest.cpp
	LIBS
		rightstamp::engine
)

rightstamp_add_test_suite(rightstamp_app_tests
	SOURCES
		cliEndToEndTest.cpp
		smokeTest.cpp
	LIBS
		rightstamp::lib
)

add_test(
	NAME checkFilenames
	COMMAND "${CMAKE_COMMAND}"
		"-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
		-P "${CMAKE_SOURCE_DIR}/cmake/checkFilenames.cmake"
)
