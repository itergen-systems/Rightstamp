# Enforces camelCase filenames and directory names under src/ and tests/.
# Uppercase acronyms are allowed at the start (e.g. IOports.hpp, FAT32.hpp).

if(NOT DEFINED SOURCE_DIR)
	set(SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/..")
endif()

set(CAMEL_CASE_PATTERN "^([a-z][a-zA-Z0-9]*|[A-Z][A-Z0-9]+[a-zA-Z0-9]*)$")
set(CPP_EXT_PATTERN "\\.(c|cc|cpp|cxx|h|hh|hpp|hxx|ipp|tpp)$")
set(VIOLATIONS "")

foreach(rootDir IN ITEMS "src" "tests")
	set(fullRoot "${SOURCE_DIR}/${rootDir}")
	if(NOT EXISTS "${fullRoot}")
		continue()
	endif()

	file(GLOB_RECURSE entries RELATIVE "${fullRoot}" LIST_DIRECTORIES true "${fullRoot}/*")
	foreach(relPath IN LISTS entries)
		set(displayPath "${rootDir}/${relPath}")
		set(absPath "${fullRoot}/${relPath}")

		if(IS_DIRECTORY "${absPath}")
			get_filename_component(dirName "${relPath}" NAME)
			if(NOT dirName MATCHES "${CAMEL_CASE_PATTERN}")
				list(APPEND VIOLATIONS "directory '${displayPath}' must use camelCase")
			endif()
		elseif(relPath MATCHES "${CPP_EXT_PATTERN}")
			get_filename_component(stem "${relPath}" NAME_WLE)
			if(NOT stem MATCHES "${CAMEL_CASE_PATTERN}")
				list(APPEND VIOLATIONS "file '${displayPath}' must use camelCase")
			endif()
		endif()
	endforeach()
endforeach()

if(VIOLATIONS)
	string(JOIN "\n  - " violationList ${VIOLATIONS})
	message(FATAL_ERROR "Filename convention check failed:\n  - ${violationList}")
endif()
