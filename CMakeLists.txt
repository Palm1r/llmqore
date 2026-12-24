cmake_minimum_required(VERSION 3.21)

project(LLMQore
    VERSION 0.10.0
    LANGUAGES CXX
    DESCRIPTION "Qt/C++ library for LLM provider integration"
)

if(PROJECT_IS_TOP_LEVEL AND "${CMAKE_EXPORT_COMPILE_COMMANDS}" STREQUAL "")
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

if(NOT DEFINED QT_VERSION_MAJOR)
    find_package(QT NAMES Qt5 Qt6 REQUIRED COMPONENTS Core Network Concurrent)
endif()
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Network Concurrent)

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/include/LLMQore/Version.hpp.in
    ${CMAKE_CURRENT_BINARY_DIR}/include/LLMQore/Version.hpp
    @ONLY
)

add_library(LLMQore)

add_library(LLMQore::LLMQore ALIAS LLMQore)

set_target_properties(LLMQore PROPERTIES
    AUTOMOC ON
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
)

add_subdirectory(source)

target_include_directories(LLMQore
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/source
)

target_link_libraries(LLMQore
    PUBLIC
        Qt${QT_VERSION_MAJOR}::Core
        Qt${QT_VERSION_MAJOR}::Network
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Concurrent
)

target_compile_definitions(LLMQore PRIVATE LLMQORE_LIBRARY)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(LLMQore PUBLIC LLMQORE_STATIC_LIB)
endif()

target_compile_options(LLMQore PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>
    $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

# --- Installation ---
option(LLMQORE_INSTALL "Generate install targets" ${PROJECT_IS_TOP_LEVEL})

if(LLMQORE_INSTALL)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)

    install(TARGETS LLMQore
        EXPORT LLMQoreTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )

    install(DIRECTORY include/LLMQore
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        PATTERN "*.in" EXCLUDE
    )

    if(QT_VERSION_MAJOR EQUAL 5)
        install(FILES
            ${CMAKE_CURRENT_SOURCE_DIR}/include/QPromise
            ${CMAKE_CURRENT_SOURCE_DIR}/include/QByteArrayView
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        )
    endif()

    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/include/LLMQore/Version.hpp
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/LLMQore
    )

    install(EXPORT LLMQoreTargets
        FILE LLMQoreTargets.cmake
        NAMESPACE LLMQore::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/LLMQore
    )

    set(LLMQORE_PACKAGE_QT_COMPONENTS Core Network)
    get_target_property(llmqore_type LLMQore TYPE)
    if(llmqore_type STREQUAL "STATIC_LIBRARY")
        list(APPEND LLMQORE_PACKAGE_QT_COMPONENTS Concurrent)
    endif()

    configure_package_config_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/cmake/LLMQoreConfig.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/LLMQoreConfig.cmake
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/LLMQore
    )

    write_basic_package_version_file(
        ${CMAKE_CURRENT_BINARY_DIR}/LLMQoreConfigVersion.cmake
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMinorVersion
    )

    install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/LLMQoreConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/LLMQoreConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/LLMQore
    )
endif()

option(LLMQORE_BUILD_TESTS "Build LLMQore tests" ${PROJECT_IS_TOP_LEVEL})
if(LLMQORE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

option(LLMQORE_BUILD_EXAMPLES "Build LLMQore examples" ${PROJECT_IS_TOP_LEVEL})
if(LLMQORE_BUILD_EXAMPLES)
    add_subdirectory(example)
endif()

option(LLMQORE_BUILD_MCP_BRIDGE "Build MCP Bridge" ${PROJECT_IS_TOP_LEVEL})
if(LLMQORE_BUILD_MCP_BRIDGE)
    add_subdirectory(mcp-bridge)
endif()
