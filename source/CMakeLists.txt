target_sources(LLMQore PRIVATE
    ${PROJECT_SOURCE_DIR}/include/LLMQore/ContentBlocks.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/BaseMessage.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/BaseMessage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/Conversation.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/Log.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/Log.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/BaseClient.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/BaseClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/ErrorEnvelope.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/UsageSchema.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/Usage.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/Usage.cpp

    ${PROJECT_SOURCE_DIR}/include/LLMQore/HttpResponse.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/network/HttpResponse.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/HttpTransportError.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/network/HttpTransportError.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/HttpTransport.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/network/HttpTransport.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/HttpStream.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/network/HttpStream.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/HttpClient.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/network/HttpClient.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/HttpRequestParser.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/network/HttpRequestParser.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/SSEEvent.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/SSEParser.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/network/SSEParser.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/RequestMode.hpp

    ${PROJECT_SOURCE_DIR}/include/LLMQore/ClaudeClient.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/claude/ClaudeClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/claude/ClaudeMessage.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/claude/ClaudeMessage.cpp

    ${PROJECT_SOURCE_DIR}/include/LLMQore/OpenAIClient.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/openai/OpenAIClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/openai/OpenAIErrorAnnotations.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/openai/OpenAIMessage.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/openai/OpenAIMessage.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/OpenAIResponsesClient.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/openai/OpenAIResponsesClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/openai/OpenAIResponsesMessage.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/openai/OpenAIResponsesMessage.cpp

    ${PROJECT_SOURCE_DIR}/include/LLMQore/LlamaCppClient.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/llamacpp/LlamaCppClient.cpp

    ${PROJECT_SOURCE_DIR}/include/LLMQore/OllamaClient.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/ollama/OllamaClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/ollama/OllamaMessage.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/ollama/OllamaMessage.cpp

    ${PROJECT_SOURCE_DIR}/include/LLMQore/GoogleAIClient.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/google/GoogleAIClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/google/GoogleMessage.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/clients/google/GoogleMessage.cpp

    ${PROJECT_SOURCE_DIR}/include/LLMQore/BaseTool.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/BaseTool.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/ToolResult.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/ToolResult.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/ToolExceptions.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/ToolHandler.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/ToolHandler.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/ToolRegistry.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/ToolRegistry.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/ToolsManager.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/ToolsManager.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/ToolDialect.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/ToolDialect.cpp

    # --- RPC (shared JSON-RPC layer: transport + session) ---
    ${PROJECT_SOURCE_DIR}/include/LLMQore/RpcExceptions.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/RpcTransport.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/JsonRpcSession.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/ProtocolPeer.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/rpc/ProtocolPeer.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/RpcStdioTransport.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/RpcPipeTransport.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/RpcLineFramer.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/RpcNdJsonCodec.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/rpc/RpcLineFramer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/rpc/RpcNdJsonCodec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/rpc/RpcTransport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/rpc/IncomingRequest.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/rpc/JsonRpcSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/rpc/RpcStdioClientTransport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/rpc/RpcPipeTransport.cpp

    # --- MCP (builds on Rpc) ---
    ${PROJECT_SOURCE_DIR}/include/LLMQore/Mcp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/McpTypes.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/McpClient.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/McpServer.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/McpRemoteTool.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/McpStdioServerTransport.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/McpHttpTransport.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/McpProvisioning.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/McpToolBinder.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/BaseResourceProvider.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/BasePromptProvider.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/BaseRootsProvider.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/BaseElicitationProvider.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/McpHttpServerTransport.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpTypes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpServer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpRemoteTool.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpStdioServerTransport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpHttpCommon.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpSseHttpTransport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpStreamableHttpTransport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpProvisioning.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpToolBinder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpToolCallRecovery.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpToolCallRecovery.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpHttpServerTransport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/BaseResourceProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/BasePromptProvider.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/CallbackElicitationProvider.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/DirectoryRootsProvider.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/DirectoryRootsProvider.cpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/StaticResourceProvider.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp/StaticResourceProvider.cpp

    # --- ACP (Agent Client Protocol, host side) ---
    ${PROJECT_SOURCE_DIR}/include/LLMQore/Acp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/AcpTypes.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/AcpPermissionProvider.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/AcpFileSystemProvider.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/AcpTerminalProvider.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/AcpClient.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/CallbackPermissionProvider.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/DefaultFileSystemProvider.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/TerminalManager.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/AcpAgentConfig.hpp
    ${PROJECT_SOURCE_DIR}/include/LLMQore/AcpAgentRegistry.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/acp/AcpTypes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/acp/AcpClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/acp/DefaultFileSystemProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/acp/TerminalManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/acp/AcpAgentConfig.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/acp/AcpAgentRegistry.cpp
)
