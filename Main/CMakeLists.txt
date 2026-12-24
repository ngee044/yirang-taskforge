cmake_minimum_required(VERSION 3.18)

set(PROGRAM_NAME TaskForgeWorker)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED TRUE)

project(${PROGRAM_NAME} VERSION 1.0.0.0)

set(HEADER_FILES
	CompletionStore.h
	Configurations.h
	JobDispatcher.h
	JobState.h
	JsonText.h
	MessageValidation.h
	StorageKeys.h
	TaskDLQ.h
	TaskExecutor.h
	TaskForgeWorker.h
)

set(SOURCE_FILES
	CompletionStore.cpp
	Configurations.cpp
	JobDispatcher.cpp
	JobState.cpp
	JsonText.cpp
	MessageValidation.cpp
	TaskDLQ.cpp
	TaskExecutor.cpp
	TaskForgeWorker.cpp
	main.cpp
)

add_executable(${PROGRAM_NAME} ${HEADER_FILES} ${SOURCE_FILES})

find_package(Boost REQUIRED COMPONENTS json filesystem system process)

target_link_libraries(${PROGRAM_NAME} PUBLIC Utilities Thread Redis AWSService Boost::json Boost::filesystem Boost::system Boost::process)
target_include_directories(${PROGRAM_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# 스크립트나 설정만 바뀐 경우에도 링크 없이 실행 디렉터리를 갱신합니다.
set(WORKER_RUNTIME_DIR "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
if(CMAKE_CONFIGURATION_TYPES)
	string(APPEND WORKER_RUNTIME_DIR "/$<CONFIG>")
endif()
add_custom_target(TaskForgeWorkerFiles
	COMMAND ${CMAKE_COMMAND} -E copy_directory
		"${CMAKE_CURRENT_SOURCE_DIR}/tasks"
		"${WORKER_RUNTIME_DIR}/tasks"
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		"${CMAKE_CURRENT_SOURCE_DIR}/task_forge_worker_configurations.json"
		"${WORKER_RUNTIME_DIR}/task_forge_worker_configurations.json"
	VERBATIM
)
add_dependencies(${PROGRAM_NAME} TaskForgeWorkerFiles)
