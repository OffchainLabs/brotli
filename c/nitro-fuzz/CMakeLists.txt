cmake_minimum_required(VERSION 4.4)
project(brotli-investigation)
include(ExternalProject)
include(CheckLinkerFlag)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ENABLE_LIBFUZZING "Build fuzzing targets" ON)
option(ENABLE_COVERAGE "Track code coverage information" OFF)

if(NOT PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
	file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/.gitignore" CONTENT "*")
endif()

get_property(IS_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT IS_MULTI_CONFIG AND NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING "Choose the type of build." FORCE)
endif()

# Build types the external brotli projects will be built with. Each needs a
# postfix so the two brotli versions get distinct library names (and SONAMEs /
# install names), otherwise the loader may share one libbrotlicommon between
# them.
if(IS_MULTI_CONFIG)
	set(BROTLI_CONFIGS ${CMAKE_CONFIGURATION_TYPES})
else()
	set(BROTLI_CONFIGS ${CMAKE_BUILD_TYPE})
endif()

if(APPLE AND CMAKE_C_COMPILER_ID STREQUAL "Clang")
	# -fsanitize=address is broken with nix's llvm on macOS
	set(HAVE_SANITIZE_ADDRESS OFF)
else()
	check_linker_flag(C "-fsanitize=address" HAVE_SANITIZE_ADDRESS)
endif()
set(SANITIZE_ADDRESS "")
if(HAVE_SANITIZE_ADDRESS)
	set(SANITIZE_ADDRESS "address,")
endif()

set(FUZZED_LDFLAGS "")
set(FUZZED_CFLAGS "")
if(ENABLE_LIBFUZZING)
	set(
		FUZZED_CFLAGS
		"${FUZZED_CFLAGS} -fno-omit-frame-pointer -fsanitize=${SANITIZE_ADDRESS}fuzzer-no-link")
endif()

check_linker_flag(C "-Wl,-Bsymbolic" HAVE_BSYMBOLIC)
if(HAVE_BSYMBOLIC)
	set(FUZZED_LDFLAGS "${FUZZED_LDFLAGS} -Wl,-Bsymbolic")
endif()

set(_ENABLE_COVERAGE_TARGET OFF)
if(ENABLE_COVERAGE)
	if (NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "coverage with non-clang compiler not yet implemented")
	endif()
	find_program(LLVM_PROFDATA llvm-profdata)
	find_program(LLVM_COV llvm-cov)
	if(LLVM_PROFDATA AND LLVM_COV)
		set(_ENABLE_COVERAGE_TARGET ON)
	endif()
endif()
if(APPLE)
	set(FUZZED_RPATH "@loader_path")
else()
	set(FUZZED_RPATH "$ORIGIN")
endif()


function(external_brotli name src_dir)
	set(install_dir "${CMAKE_BINARY_DIR}/brotli-${name}")
	set(lib_path "${install_dir}/lib/${CMAKE_SHARED_LIBRARY_PREFIX}brotlienc_${name}${CMAKE_SHARED_LIBRARY_SUFFIX}")

	set(postfix_args "")
	foreach(config IN LISTS BROTLI_CONFIGS)
		string(TOUPPER "${config}" config_upper)
		list(APPEND postfix_args "-DCMAKE_${config_upper}_POSTFIX:STRING=_${name}")
	endforeach()

	set(cflags "${FUZZED_CFLAGS}")
	set(ldflags "${FUZZED_LDFLAGS}")
	if(ENABLE_COVERAGE AND name STREQUAL "new")
		# Only enable coverage on the new target. Doing it on both
		# causes symbol clashes in llvm-profdata/llvm-cov.
		set(cflags "${FUZZED_CFLAGS} -fprofile-instr-generate -fcoverage-mapping")
		set(ldflags "${FUZZED_LDFLAGS} -fprofile-instr-generate -fcoverage-mapping")
	endif()

	ExternalProject_add(
		brotli-${name}
		BUILD_ALWAYS
			ON
		SOURCE_DIR
			"${src_dir}"
		INSTALL_DIR
			"${install_dir}"
		BUILD_BYPRODUCTS
			"${lib_path}"
		CMAKE_CACHE_ARGS
			"-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}"
			"-DCMAKE_POLICY_VERSION_MINIMUM:STRING=3.5"
			"-DCMAKE_BUILD_TYPE:STRING=${CMAKE_BUILD_TYPE}"
			${postfix_args}
			"-DCMAKE_SHARED_LINKER_FLAGS:STRING=${ldflags}"
			"-DCMAKE_C_FLAGS:STRING=${cflags}"
			"-DCMAKE_CXX_FLAGS:STRING=${cflags}"
			"-DCMAKE_POSITION_INDEPENDENT_CODE:BOOL=ON"
			"-DBUILD_SHARED_LIBS:BOOL=ON"
			"-DCMAKE_INSTALL_PREFIX:PATH=${install_dir}"
			"-DCMAKE_INSTALL_LIBDIR:PATH=lib"
			"-DCMAKE_INSTALL_RPATH:STRING=${FUZZED_RPATH}"
	)

	# `clean` doesn't descend into external projects, so explicitly remove
	# their build trees, stamps, and install dirs.
	ExternalProject_Get_Property(brotli-${name} BINARY_DIR STAMP_DIR TMP_DIR)
	set_property(
		DIRECTORY
		APPEND
		PROPERTY ADDITIONAL_CLEAN_FILES
			"${BINARY_DIR}"
			"${STAMP_DIR}"
			"${TMP_DIR}"
			"${install_dir}")

	set(BROTLI_${name}_LIB "${lib_path}" PARENT_SCOPE)
endfunction()

external_brotli(pinned "${CMAKE_CURRENT_SOURCE_DIR}/pinned")
external_brotli(new "${CMAKE_CURRENT_SOURCE_DIR}/../../")

ExternalProject_add(
  nitro-corpus
  GIT_REPOSITORY
    "https://github.com/OffchainLabs/brotli.git"
  GIT_TAG
    "d518fe91f1e73e96637f0995554687b838b6c6ec"
  GIT_PROGRESS
    ON
  SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/corpus"
  CONFIGURE_COMMAND
    ""
  BUILD_COMMAND
    ""
  INSTALL_COMMAND
    "")

set(STYLUS_PROGRAM "${CMAKE_CURRENT_SOURCE_DIR}/stylus-program-11.lz")
set(STYLUS_PROGRAM_INC "${CMAKE_CURRENT_BINARY_DIR}/stylus-program-11.lz.inc")
add_custom_command(
	OUTPUT
		"${STYLUS_PROGRAM_INC}"
	COMMAND
		"${CMAKE_COMMAND}" -E bin2c "${STYLUS_PROGRAM}" "${STYLUS_PROGRAM_INC}"
	MAIN_DEPENDENCY
		"${STYLUS_PROGRAM}"
	VERBATIM)

add_executable(brotli-diff main.c "${STYLUS_PROGRAM_INC}")
add_dependencies(brotli-diff brotli-new brotli-pinned)
target_compile_definitions(
	brotli-diff
	PRIVATE
		BROTLI_NEW_LIB_PATH="${BROTLI_new_LIB}"
		BROTLI_PINNED_LIB_PATH="${BROTLI_pinned_LIB}")

target_include_directories(
	brotli-diff
	PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/pinned/c/include"
	"$<PATH:GET_PARENT_PATH,${STYLUS_PROGRAM_INC}>")

target_compile_features(brotli-diff PRIVATE c_std_11)

if(ENABLE_LIBFUZZING)
	target_compile_options(
		brotli-diff
		PRIVATE
			"-fsanitize=${SANITIZE_ADDRESS}fuzzer"
			"-fno-omit-frame-pointer")

	target_link_options(
		brotli-diff
		PRIVATE
			"-fsanitize=${SANITIZE_ADDRESS}fuzzer")
endif()
if(ENABLE_COVERAGE)
	target_compile_options(
		brotli-diff
		PRIVATE
			"-fprofile-instr-generate"
			"-fcoverage-mapping")

	target_link_options(
		brotli-diff
		PRIVATE
			"-fprofile-instr-generate"
			"-fcoverage-mapping")
endif()

target_link_libraries(
	brotli-diff
	PRIVATE
		${CMAKE_DL_LIBS})

if(_ENABLE_COVERAGE_TARGET)
	set(COVERAGE_DIR "${CMAKE_BINARY_DIR}/coverage")
	get_filename_component(HTML_INDEX "${COVERAGE_DIR}/html/index.html" ABSOLUTE)
	add_custom_target(
		coverage
			COMMAND
				"${CMAKE_COMMAND}"
				-E rm
				-rf "${COVERAGE_DIR}"
			COMMAND
				"${CMAKE_COMMAND}"
				-E make_directory
				"${COVERAGE_DIR}/raw"
			COMMAND
				"${CMAKE_COMMAND}"
				-E make_directory
				"${COVERAGE_DIR}/html"
			COMMAND
				"${CMAKE_COMMAND}"
				-E chdir
				"${CMAKE_SOURCE_DIR}/corpus/corpus"
				"${CMAKE_COMMAND}"
				-E env
				"LLVM_PROFILE_FILE=${COVERAGE_DIR}/raw/cov-%p-%m.profraw"
				"${CMAKE_COMMAND}"
				"-DFUZZER=$<TARGET_FILE:brotli-diff>"
				"-DCHUNKS_DIR=${CMAKE_BINARY_DIR}/corpus"
				"-P" "${CMAKE_SOURCE_DIR}/split-corpus.cmake"
			COMMAND
				"${LLVM_PROFDATA}"
				merge
				--fatal-warnings
				-o "${COVERAGE_DIR}/cov.profdata"
				"${COVERAGE_DIR}/raw"
			COMMAND
				"${LLVM_COV}"
				show "$<TARGET_FILE:brotli-diff>"
				--fatal-warnings
				--format=html
				"--output-dir=${COVERAGE_DIR}/html"
				-object "${BROTLI_new_LIB}"
				-instr-profile "${COVERAGE_DIR}/cov.profdata"
			COMMAND
				"${LLVM_COV}"
				report "$<TARGET_FILE:brotli-diff>"
				--fatal-warnings
				-object "${BROTLI_new_LIB}"
				-instr-profile "${COVERAGE_DIR}/cov.profdata"
			COMMAND
				"${CMAKE_COMMAND}"
				-E cmake_echo_color
				--green
				"HTML coverage report available at: ${HTML_INDEX}"
			COMMAND
				"${CMAKE_COMMAND}"
				"-DEXE=$<TARGET_FILE:brotli-diff>"
				"-DOBJ=${BROTLI_new_LIB}"
				"-DLLVM_COV=${LLVM_COV}"
				"-DPROFDATA=${COVERAGE_DIR}/cov.profdata"
				"-P" "${CMAKE_SOURCE_DIR}/ensure-coverage.cmake"
			VERBATIM
			USES_TERMINAL)
	add_dependencies(coverage brotli-diff nitro-corpus)
else()
	add_custom_target(
		coverage
			COMMAND
				"${CMAKE_COMMAND}"
				-E cmake_echo_color
				--red
				"Coverage disabled: set -DENABLE_COVERAGE=ON and ensure llvm-profdata is installed"
			COMMAND
				"${CMAKE_COMMAND}"
				-E false
			VERBATIM
			USES_TERMINAL)
endif()
