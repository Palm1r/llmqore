cmake_minimum_required(VERSION 3.21)
project(LLMQorePackageTest LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(LLMQore CONFIG REQUIRED)

add_executable(llmqore_consumer main.cpp)
target_link_libraries(llmqore_consumer PRIVATE LLMQore::LLMQore)
target_compile_definitions(llmqore_consumer PRIVATE PACKAGE_VERSION="${LLMQore_VERSION}")

enable_testing()
add_test(NAME llmqore_consumer COMMAND llmqore_consumer)
