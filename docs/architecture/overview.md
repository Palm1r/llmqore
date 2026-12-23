# Architecture overview

Two independent stacks meeting in `ToolRegistry` / `ToolsManager`:

1. **LLM provider stack** -- HTTP chat completion APIs, streaming, tool-call loops.
2. **MCP stack** -- Model Context Protocol over stdio / pipe / HTTP, client and server roles.

`McpRemoteTool` is a `BaseTool` subclass registered into `ToolRegistry` (or `ToolsManager`) via `McpToolBinder` -- provider clients see no difference between local and remote tools.

```mermaid
flowchart TD
    subgraph User["Host application"]
        APP["Your code"]
    end

    subgraph Public["Public API (provider clients)"]
        CC["ClaudeClient"]
        OC["OpenAIClient"]
        OR["OpenAIResponsesClient"]
        GC["GoogleAIClient"]
        OL["OllamaClient"]
        LC["LlamaCppClient"]
    end

    subgraph Core["Core infrastructure"]
        BC["BaseClient<br/><small>request lifecycle, signals</small>"]
        TM["ToolsManager<br/><small>tool registry + execution</small>"]
        BM["BaseMessage<br/><small>streaming response parser</small>"]
        BT["BaseTool<br/><small>tool interface</small>"]
    end

    subgraph Network["Network layer"]
        HT["HttpTransport<br/><small>injectable transport seam</small>"]
        HC["HttpClient<br/><small>async HTTP transport</small>"]
        HS["HttpStreamHandle / HttpStream<br/><small>streaming reply handle</small>"]
        SSE["SSEParser + Rpc::LineFramer<br/><small>event-stream framing</small>"]
    end

    subgraph MCP["MCP stack (optional)"]
        MC["McpClient / McpServer"]
        MCPS["JsonRpcSession<br/><small>JSON-RPC dispatcher</small>"]
        MT["Rpc::Transport<br/><small>stdio · pipe · http</small>"]
        MTB["McpToolBinder<br/>McpRemoteTool"]
    end

    APP --> Public
    Public --> BC
    BC --> BM
    BC --> TM
    BC --> HT
    HT --> HC
    HC --> HS
    HS --> SSE
    TM --> BT

    APP -.optional.-> MC
    MC --> MCPS
    MCPS --> MT
    MTB -.registers into.-> TM
    MTB -.uses.-> MC
```

---

## Source layout

```
include/LLMQore/
├── BaseClient.hpp               ← provider-stack base
├── BaseMessage.hpp              ← streaming parser base
├── BaseTool.hpp                 ← tool interface
├── ContentBlocks.hpp            ← model-output content shapes
├── HttpTransport.hpp            ← transport interface + stream handle
├── HttpClient.hpp               ← transport primitive
├── HttpStream.hpp               ← streaming reply handle
├── HttpResponse.hpp             ← buffered reply value
├── HttpTransportError.hpp       ← typed transport error
├── SSEParser.hpp                ← Server-Sent Events framer
├── RpcLineFramer.hpp            ← JSON-lines framer (Ollama, JSON-RPC stdio)
├── ToolRegistry.hpp             ← tool storage base class
├── ToolsManager.hpp             ← extends ToolRegistry + schema + exec queue
├── ToolResult.hpp               ← rich tool result envelope
├── ToolDialect.hpp              ← per-provider tool-schema seam
├── ClaudeClient.hpp, OpenAIClient.hpp, ...
├── Mcp*.hpp                     ← MCP stack public headers
├── BasePromptProvider.hpp, BaseResourceProvider.hpp,
│   BaseRootsProvider.hpp, BaseElicitationProvider.hpp
└── Clients, Core, Mcp, Network, Tools  ← umbrella headers

source/
├── core/          BaseClient.cpp, BaseMessage.cpp, Log.cpp
├── clients/       claude/, openai/, google/, ollama/, llamacpp/
├── network/       HttpTransport.cpp, HttpClient.cpp, HttpStream.cpp,
│                  SSEParser.cpp, HttpRequestParser.cpp,
│                  HttpResponse.cpp, HttpTransportError.cpp
├── tools/         BaseTool.cpp, ToolRegistry.cpp, ToolsManager.cpp, ToolResult.cpp,
│                  ToolHandler.{hpp,cpp}
└── mcp/           everything MCP-related
```

Each `source/clients/<vendor>/` holds the `*Client.cpp` + `*Message.{hpp,cpp}` pair. The `OpenAI` folder has two pairs: Chat Completions and Responses.

---

## Invariants

- **Provider clients never talk to `JsonRpcSession` directly.** MCP tools appear as ordinary `BaseTool` instances in `ToolRegistry`/`ToolsManager` via `McpRemoteTool`. The provider layer is unaware of their origin.
- **`HttpClient` knows nothing about LLMs, JSON, or MCP.** It is a pure HTTP transport. Only DNS, timeout, SSL, abort, and connection-refused failures surface as transport errors; all HTTP status codes are passed through as response values.
- **`HttpTransport` is the only way a provider client reaches the network.** `BaseClient` never touches `QNetworkAccessManager` or `QNetworkReply`; it holds an `HttpTransport *` supplied at construction (defaulting to a private `HttpClient`) and consumes streams through the abstract `HttpStreamHandle`. Substituting a transport is therefore enough to drive any provider client end to end without a socket.
- **`Rpc::Transport` is the only byte-level boundary** on the MCP side. Everything above it operates on parsed JSON objects. `Rpc::NdJsonCodec` is the only place that turns messages into newline-delimited JSON and back, including the single policy for a malformed line (warn and drop -- a peer's bad line is not a transport failure).
- **`Rpc::ProtocolPeer` owns the common MCP and ACP lifecycle.** It manages the session and transport, answers `ping` and rejects gated requests until initialization succeeds. `requestWithId()` sends a gated request like `request()` and also returns its JSON-RPC ID, which `JsonRpcSession::cancelRequest()` takes and `Rpc::Transport::requestRejected` reports; before initialization the ID is empty. The clients use `handshakeAs` to validate and decode their own replies before the peer sets `isInitialized()`. A new handshake or transport closure invalidates earlier replies. A stale reply fails its own future with `Rpc::TransportError` without changing the current connection. An unsupported version on the current connection stops the transport, reports the failure on `errorOccurred` and fails the future with `Rpc::ProtocolError`.
- **One continuation idiom.** Use `compat(...).then(...)` for successful results and `onFailed(...)` for recovery. The handshake uses `onFinished(...)` to handle a completed future in one callback, including failure and version rejection.
- **`McpServer` depends on `ToolRegistry`, not `ToolsManager`** -- no `ToolDialect` needed for MCP servers.
- **One `ToolsManager` holds tools from multiple sources** (local and MCP), and they are indistinguishable to the continuation payload builder.
- **The SSE parser is spec-compliant and shared** across all providers except Ollama, which uses a JSON-lines framer instead.
- **In-flight request state is centralized** in a single request map inside `BaseClient`. Each entry holds the stream, buffers, original payload for continuations, and the stop reason. Progress and completion reach the host via signals (`chunkReceived`, `requestCompleted`, `requestFinalized`, `requestFailed`, ...), not per-request callback structs.
- **The tool-continuation loop is the client's own ledger.** `BaseClient` counts rounds per request, enforces the limit, obtains the continuation body, and resends -- all behind private members. A caller sees only `setMaxToolContinuations()` and the read-only `toolRounds()`; the round itself is `ToolRound` inside `ToolsManager`. The client hands the round over whole -- `beginRound(requestId, calls)` -- so the round knows its own size and closes exactly once, whether a call resolves through the event loop or on the spot (an unregistered tool name is an ordinary round result, not an early exit).
- **Tool continuations are bounded** to a per-client maximum (`BaseClient::maxToolContinuations`, defaulting to `kDefaultMaxToolRounds` = 10, set through `setMaxToolContinuations`) to prevent runaway loops.
