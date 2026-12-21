# Splits the corpus into CHUNKS chunks where CHUNKS defaults to the number of
# logical cores.
#
# libfuzzer's -fork (et al.) doesn't support -runs=0 so it cannot be used for
# parallelizing collecting code coverage information.
cmake_minimum_required(VERSION 4.4)

function(compare_file_size a b result)
	file(SIZE "${CMAKE_SOURCE_DIR}/${a}" size_a)
	file(SIZE "${CMAKE_SOURCE_DIR}/${b}" size_b)

	if(size_a LESS size_b)
		set(${result} TRUE PARENT_SCOPE)
	else()
		set(${result} FALSE PARENT_SCOPE)
	endif()
endfunction()

if(NOT DEFINED CHUNKS_DIR)
	message(FATAL_ERROR "CHUNKS_DIR must be defined")
endif()

if(NOT DEFINED CHUNKS)
	cmake_host_system_information(RESULT CHUNKS QUERY NUMBER_OF_LOGICAL_CORES)
endif()

if(NOT CHUNKS OR CHUNKS LESS 1)
	set(CHUNKS 1)
endif()

message(STATUS "Splitting fuzzing corpus into ${CHUNKS} chunk(s)")
file(GLOB_RECURSE CORPUS_FILES RELATIVE "${CMAKE_SOURCE_DIR}" "*")

if(CHUNKS GREATER 1)
	# Attempt to distribute the largest files somewhat evenly across threads.
	list(SORT CORPUS_FILES COMPARATOR compare_file_size ORDER DESCENDING)
endif()

math(EXPR CHUNKS_RANGE_END "${CHUNKS} - 1")

file(REMOVE_RECURSE "${CHUNKS_DIR}")
foreach(IDX RANGE 0 ${CHUNKS_RANGE_END})
	file(MAKE_DIRECTORY "${CHUNKS_DIR}/chunk-${IDX}")
	file(MAKE_DIRECTORY "${CHUNKS_DIR}/artifacts-${IDX}")
endforeach()

set(NEXT_CHUNK 0)
foreach(ITEM IN LISTS CORPUS_FILES)
	set(CHUNK_DIR "${CHUNKS_DIR}/chunk-${NEXT_CHUNK}")
	file(
		CREATE_LINK
		"${CMAKE_SOURCE_DIR}/${ITEM}"
		"${CHUNK_DIR}/${ITEM}"
		COPY_ON_ERROR
		SYMBOLIC)
	math(EXPR NEXT_CHUNK "(${NEXT_CHUNK} + 1) % ${CHUNKS}")
endforeach()

if(NOT DEFINED FUZZER)
	return()
endif()

set(FUZZ_COMMANDS)
foreach(IDX RANGE 0 ${CHUNKS_RANGE_END})
	# Because execute_process chains stdout to stdin, we close stdout in
	# each process to prevent pipe issues.
	list(
		APPEND
		FUZZ_COMMANDS
		COMMAND
		"${FUZZER}" -runs=0 -close_fd_mask=1 "-artifact_prefix=${CHUNKS_DIR}/artifacts-${IDX}/" "${CHUNKS_DIR}/chunk-${IDX}")
endforeach()

message(STATUS "It's fuzzing time!")
execute_process(
	${FUZZ_COMMANDS}
	OUTPUT_QUIET
	RESULTS_VARIABLE FUZZ_RESULTS
	COMMAND_ECHO STDERR)

set(FAILED FALSE)
set(IDX 0)
foreach(RESULT IN LISTS FUZZ_RESULTS)
	if(NOT RESULT EQUAL 0)
		message(SEND_ERROR "chunk-${IDX} failed: ${RESULT}")
		set(FAILED TRUE)
	endif()
	math(EXPR IDX "${IDX} + 1")
endforeach()

if(FAILED)
	message(FATAL_ERROR "One or more fuzzer chunks failed")
endif()
