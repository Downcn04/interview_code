cmake_minimum_required(VERSION 3.19)
project(MeetingAI LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets Multimedia Network WebSockets)

set(SOURCES
    src/main.cpp
    src/mainwindow.cpp
    src/asrbackend.h
    src/aliyunasr.cpp
    src/turnassembler.cpp
    src/evalrunner.cpp
    src/sessionlogger.cpp
    src/episodearchiver.cpp
    src/loopbackaudio.cpp
    src/memorystore.cpp
    src/aiclient.cpp
    src/config.cpp
)

add_executable(MeetingAI WIN32 ${SOURCES})
add_executable(MeetingAI-cli ${SOURCES})

foreach(target MeetingAI MeetingAI-cli)
    target_link_libraries(${target} PRIVATE Qt6::Widgets Qt6::Multimedia Qt6::Network Qt6::WebSockets)
    if (WIN32)
        target_link_libraries(${target} PRIVATE ole32 uuid propsys)
    endif()
endforeach()

install(TARGETS MeetingAI MeetingAI-cli RUNTIME DESTINATION .)
