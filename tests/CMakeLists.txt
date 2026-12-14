if(NOT DEFINED QT_VERSION_MAJOR)
    find_package(QT NAMES Qt5 Qt6 REQUIRED COMPONENTS Test Concurrent)
endif()
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Test Concurrent)

include(FetchContent)

FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.15.2
)
FetchContent_MakeAvailable(googletest)

enable_testing()

add_executable(LLMQoreUnitTests
    main.cpp
    tst_ContentBlocks.cpp
    tst_Conversation.cpp
    tst_TurnSerializerParity.cpp
    tst_SSEParser.cpp
    tst_ToolsManager.cpp
    tst_ToolHandler.cpp
    tst_ToolRounds.cpp
    tst_ClaudeMessage.cpp
    tst_OpenAIMessage.cpp
    tst_OpenAIResponsesMessage.cpp
    tst_GoogleMessage.cpp
    tst_OllamaMessage.cpp
    tst_ClientConstructors.cpp
    tst_RpcLineFramer.cpp
    tst_JsonRpcSession.cpp
    tst_RpcNdJsonCodec.cpp
    tst_McpTypes.cpp
    tst_McpLoopback.cpp
    tst_McpProviders.cpp
    tst_McpProviderThreads.cpp
    tst_McpToolBinder.cpp
    tst_McpStdioServerTransport.cpp
    tst_AcpTypes.cpp
    tst_AcpLoopback.cpp
    tst_AcpProviders.cpp
    tst_AcpAgentConfig.cpp
    tst_AcpAgentRegistry.cpp
    tst_McpHttpServer.cpp
    tst_ToolResult.cpp
    tst_HttpClient.cpp
    tst_HttpRequestParser.cpp
    tst_TokenUsage.cpp
    FakeHttpTransport.hpp
    JsonRoundTrip.hpp
    LoopbackHarness.hpp
    tst_ClientLifecycle.cpp
    tst_ClientTransport.cpp
    tst_RequestHeaders.cpp
    tst_ThinkingBlocks.cpp
    tst_ReviewRegressions.cpp
)

set_target_properties(LLMQoreUnitTests PROPERTIES
    AUTOMOC ON
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

if(QT_VERSION_MAJOR EQUAL 5)
    set_property(TARGET LLMQoreUnitTests PROPERTY CXX_STANDARD 17)
endif()

target_include_directories(LLMQoreUnitTests PRIVATE
    ${PROJECT_SOURCE_DIR}/source
)

target_link_libraries(LLMQoreUnitTests PRIVATE
    LLMQore::LLMQore
    Qt${QT_VERSION_MAJOR}::Test
    Qt${QT_VERSION_MAJOR}::Concurrent
    GTest::gtest
)

add_test(NAME LLMQoreUnitTests COMMAND LLMQoreUnitTests)

if(LLMQORE_INSTALL
    AND NOT IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}"
    AND NOT IS_ABSOLUTE "${CMAKE_INSTALL_BINDIR}"
    AND NOT IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
    set(package_prefix "${CMAKE_CURRENT_BINARY_DIR}/installed/$<CONFIG>")
    add_test(NAME LLMQoreInstall
        COMMAND "${CMAKE_COMMAND}" --install "${PROJECT_BINARY_DIR}"
            --config "$<CONFIG>" --prefix "${package_prefix}"
            --component "${CMAKE_INSTALL_DEFAULT_COMPONENT_NAME}"
    )
    set_tests_properties(LLMQoreInstall PROPERTIES FIXTURES_SETUP LLMQorePackage)

    add_test(NAME LLMQoreInstalledPackage
        COMMAND "${CMAKE_CTEST_COMMAND}" --build-and-test
            "${CMAKE_CURRENT_SOURCE_DIR}/consumer" "${CMAKE_CURRENT_BINARY_DIR}/consumer/$<CONFIG>"
            --build-generator "${CMAKE_GENERATOR}"
            --build-generator-platform "${CMAKE_GENERATOR_PLATFORM}"
            --build-generator-toolset "${CMAKE_GENERATOR_TOOLSET}"
            --build-config "$<CONFIG>"
            --build-options
                "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
                "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
                "-DLLMQore_DIR=${package_prefix}/${CMAKE_INSTALL_LIBDIR}/cmake/LLMQore"
                "-DQt${QT_VERSION_MAJOR}_DIR=${Qt${QT_VERSION_MAJOR}_DIR}"
                "-DLLMQORE_SHARED=$<BOOL:${BUILD_SHARED_LIBS}>"
    )
    set_tests_properties(LLMQoreInstalledPackage PROPERTIES FIXTURES_REQUIRED LLMQorePackage)
endif()

option(LLMQORE_BUILD_INTEGRATION_TESTS "Build LLMQore integration tests (require API keys)" OFF)
if(LLMQORE_BUILD_INTEGRATION_TESTS)
    add_subdirectory(integration)
endif()
