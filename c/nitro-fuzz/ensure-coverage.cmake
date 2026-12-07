cmake_minimum_required(VERSION 4.4)
if(NOT DEFINED EXE)
	message(FATAL_ERROR "EXE must be set to the executable's path")
endif()
if(NOT DEFINED OBJ)
	message(FATAL_ERROR "OBJ must be set to the library's path")
endif()
if(NOT DEFINED LLVM_COV)
	message(FATAL_ERROR "LLVM_COV must be set to llvm-cov's path")
endif()
if(NOT DEFINED PROFDATA)
	message(FATAL_ERROR "PROFDATA must be set to the profile's path")
endif()
if(NOT DEFINED LINES_EXPECTED)
	set(LINES_EXPECTED 85)
endif()
if(NOT DEFINED BRANCH_EXPECTED)
	set(BRANCH_EXPECTED 79)
endif()

execute_process(
	COMMAND
		"${LLVM_COV}"
		export
		"${EXE}"
		-object "${OBJ}"
		--fatal-warnings
		--summary-only
		-instr-profile "${PROFDATA}"
	OUTPUT_VARIABLE
		COV_OUTPUT
	COMMAND_ERROR_IS_FATAL
		ANY)

string(JSON BRANCH_COV GET "${COV_OUTPUT}" "data" 0 "totals" "branches" "percent")
string(JSON LINES_COV GET "${COV_OUTPUT}" "data" 0 "totals" "lines" "percent")

if(LINES_COV LESS "${LINES_EXPECTED}")
	message(FATAL_ERROR "Only ${LINES_COV}% of lines are covered (minimum ${LINES_EXPECTED}%)")
endif()

if(BRANCH_COV LESS "${BRANCH_EXPECTED}")
	message(FATAL_ERROR "Only ${BRANCH_COV}% of branches are covered (minimum ${BRANCH_EXPECTED}%)")
endif()
