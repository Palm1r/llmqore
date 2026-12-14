cmake_minimum_required(VERSION 3.21)

project(LLMQoreConsumer LANGUAGES CXX)

if(LLMQORE_SHARED)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_DISABLE_FIND_PACKAGE_Qt5Concurrent ON)
    set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Concurrent ON)
else()
    set(BUILD_SHARED_LIBS ON)
endif()

find_package(LLMQore CONFIG REQUIRED NO_DEFAULT_PATH)

add_executable(llmqore-consumer main.cpp)
target_compile_features(llmqore-consumer PRIVATE cxx_std_17)
target_link_libraries(llmqore-consumer PRIVATE LLMQore::LLMQore)
