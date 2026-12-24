# MCP class diagram

```mermaid
classDiagram
    class RpcTransport["Rpc::Transport"] {
        <<abstract>>
        // transport lifecycle + message I/O
    }

    class RpcPipeTransport["Rpc::PipeTransport"]
    class RpcStdioClientTransport["Rpc::StdioClientTransport"]
    class McpStdioServerTransport
    class McpStreamableHttpTransport
    class McpSseHttpTransport
    class McpHttpServerTransport

    RpcTransport <|-- RpcPipeTransport
    RpcTransport <|-- RpcStdioClientTransport
    RpcTransport <|-- McpStdioServerTransport
    RpcTransport <|-- McpStreamableHttpTransport
    RpcTransport <|-- McpSseHttpTransport
    RpcTransport <|-- McpHttpServerTransport

    class JsonRpcSession["Rpc::JsonRpcSession"] {
        // request dispatch + handler registration
        // cancellation + progress reporting
    }

    JsonRpcSession --> RpcTransport : uses

    class McpClient {
        // handshake + capability negotiation
        // tool, resource, prompt operations
        // provider registration (roots, sampling, elicitation)
        toolsChanged()
        initialized(InitializeResult)
    }

    class McpServer {
        // tool, resource, prompt registration
        // logging + sampling + elicitation
    }

    McpClient --> JsonRpcSession : owns
    McpServer --> JsonRpcSession : owns
    McpClient --> BaseRootsProvider : optional
    McpClient --> BaseClient : optional (sampling)
    McpClient --> BaseElicitationProvider : optional
    McpServer --> BasePromptProvider : 0..*
    McpServer --> BaseResourceProvider : 0..*
    McpServer --> ToolRegistry : optional

    class BaseTool {
        <<abstract>>
        // identity + schema + async execution
    }

    class McpRemoteTool {
        // delegates execution to McpClient
        // id prefixed with server name
    }

    BaseTool <|-- McpRemoteTool
    McpRemoteTool --> McpClient : uses

    class McpToolBinder {
        // connect, list, wrap, diff-resync
        // reconnect with backoff if autoReconnect is set
        addServer(ServerEndpoint) bool
        loadServers(QJsonObject) int
        addClient(McpClient*, serverName, autoReconnect)
        removeClient(McpClient*)
        serverInitialized(name, InitializeResult)
        serverInitFailed(name, error)
        toolsSynced(name, toolCount)
        serverDisconnected(name)
    }

    class McpToolCallRecovery {
        // internal, one per server with autoReconnect
        // repeats a refused tools/call once
    }

    McpToolBinder --> McpClient : owns or observes
    McpToolBinder --> ToolRegistry : registers McpRemoteTool into
    McpToolBinder --> McpToolCallRecovery : owns
    McpToolCallRecovery --> McpClient : uses

    class BasePromptProvider {
        <<abstract>>
        // list, get, complete prompts
        listChanged()
    }

    class BaseResourceProvider {
        <<abstract>>
        // list, read, complete resources
        listChanged()
        resourceUpdated(uri)
    }

    class BaseRootsProvider {
        <<abstract>>
        // list workspace roots
        listChanged()
    }

    class BaseElicitationProvider {
        <<abstract>>
        // collect structured input from user
    }
```

## Two HTTP client transports, one choice point

`McpStreamableHttpTransport` speaks `2025-03-26` (POST, `Mcp-Session-Id` echoed from the first response, and once `initialize` returns a `GET` stream for the requests the server starts on its own). `McpSseHttpTransport` speaks `2024-11-05` (a long-lived `GET` SSE stream that announces a POST endpoint, with sends queued until it arrives). They share the `Rpc::Transport` seam and nothing else -- the state each keeps is meaningless to the other, which is why holding both in one object meant a reader could not tell which half of the fields were live.

`Mcp::makeHttpTransport()` is the only place that reads `HttpTransportConfig::spec`; `Mcp::makeTransport()` builds that config from a `ServerEndpoint` and hands it over, and each transport's `config().spec` reports its own revision whatever it was given. Everything downstream -- `McpClient`, `McpToolBinder`, the bridge -- sees an `Rpc::Transport` and cannot tell the revisions apart. That is what lets a decorator be applied to one revision and not the other without a second switch appearing somewhere else.

Timeouts travel on each request, not on the `HttpTransport`. POSTs carry `HttpTransportConfig::requestTimeoutMs`; both `GET` streams -- the 2024-11-05 session stream and the 2025-03-26 listen stream -- carry `sseIdleTimeoutMs` (five minutes by default), because they are quiet by design and the request timeout would cut them every two minutes. A transport the caller injects keeps its own timeout -- only the private `HttpClient` a transport creates for itself is set to `requestTimeoutMs`.

The 2025-03-26 listen stream holds one HTTP connection for as long as the session lives. Qt runs at most six HTTP/1.1 requests in parallel per host and port, so over plain `http://` -- where Qt does not negotiate HTTP/2 -- and on Qt 5.15, where HTTP/2 is off by default, five are left for POSTs. A sixth concurrent POST waits until one of them finishes. That only bites when five calls each hold their stream open waiting on the client, for instance on elicitation answers. Over `https://` with Qt 6 and a server that speaks HTTP/2, all requests share one connection and the limit does not apply.

A session the client is done with is ended with an HTTP `DELETE`: on `stop()`, when a new `initialize` supersedes it, and from the destructor. The request is fire-and-forget with a short timeout, so it never delays shutdown. From the destructor it only reaches the server through an injected `HttpTransport`; the private `HttpClient` is a child of the transport and aborts the request as it is destroyed. Keeping that client alive just to say goodbye is not worth it -- the spec makes the `DELETE` a SHOULD and the server reaps idle sessions anyway. A session the server ended with a 404 is not deleted.

If a slot deletes a `McpStreamableHttpTransport` during one of its network callbacks, the private `HttpClient` lives on until that callback has returned, because Qt does not allow a reply to be deleted inside its own `finished`. An injected `HttpTransport` belongs to the host and is never touched: a host that wants to delete it in such a slot uses `deleteLater()`.

A request whose POST stream ends before the answer is not lost when the server gave that stream an event id: the exchange stays open and continues on a `GET` with `Last-Event-ID`, the way the 2025-11-25 spec lets a server close a stream and have the client poll. Each exchange keeps its own cursor, `retry` and backoff, separate from the listen stream's.

A request the session stops waiting for -- cancelled by the caller or timed out -- is abandoned: `JsonRpcSession` calls `Rpc::Transport::abandon(requestId)`, and `McpStreamableHttpTransport` aborts that request's POST stream so it stops holding a connection. An abandoned request never produces `sendFailed`, and an answer that arrives on another stream afterwards is dropped by the session as an unknown id. The base implementation does nothing, which is right for transports whose replies do not occupy a per-request resource: stdio, pipes and the 2024-11-05 transport, where answers come over the shared `GET` stream.

## Retry after a stale session

A Streamable HTTP server that has restarted answers a request from the old session with 404. The transport closes, and a binder with automatic reconnect connects again. If the refused request was a `tools/call` from one of the binder's tools, the binder repeats it once in the new session, with the same arguments and a new request ID. The caller's future stays pending in the meantime and gets one result. This applies to servers from `addServer()` and `loadServers()`, and to clients added with `autoReconnect`. A direct `McpClient::callTool()` is not repeated.

**Which 404 counts.** The 404 has to show that the tool did not run. It must answer a POST that carried an `Mcp-Session-Id`, and its body must be empty or a JSON-RPC 2.0 error whose ID is missing or `null`. The check is strict: valid JSON, a whole number as `code`, a string as `message`, and no name twice in the reply or in its `error`. Any other body leaves open whether the tool ran, and so does a 404 to a `GET` that resumes a response stream. The call then ends with an error. For a 404 that counts, `McpStreamableHttpTransport` emits `errorOccurred`, [`requestRejected`](../../acp/architecture/transport-and-session.md#what-is-generic), then `sendFailed` or the error reply, then `closed`.

**When the call is sent again.** After the new handshake and tool list, when the tools are registered and `toolsSynced` and `serverInitialized` have been emitted. If a reconnect fails, the call waits for the next one. The 30 seconds a tool call may take cover both attempts and the wait.

**What ends the wait with an error:**

- The 30 seconds are over.
- The tool is no longer registered after the reconnect: the server no longer offers it, or the host has removed or replaced it.
- The server reports a changed tool list, even if the tool is still in it. The binder applies overlapping listings in the order their answers arrive, so it cannot tell which one is current.
- The server is removed, its client or the binder is destroyed, or `shutdown()` is called.

A second refusal ends the call too. Other calls that were open in the lost session may have run, so they are not repeated and end with an error. A changed tool list or `removeClient()` does not touch a call that is in flight.

**Cancellation.** If the caller cancels the future, the wait ends, and the server is asked to cancel a retry that is already in flight. The tool may still run to its end. Cancelling the first attempt does not reach the server; it only rules out the retry.

**Known limits.** A changed tool list and a `notifications/cancelled` take effect only when `JsonRpcSession` handles the message. The cancellation may come from the server, or from the client of an `McpServer` that offers the tool. Host code can delay that moment by running an event loop, for example with a modal dialog in a slot on `McpClient::logMessage`, or on `Rpc::Transport::messageReceived` connected before the client. The reconnect can then finish first, and the call is still sent again.

Once the binder has received `requestRejected`, cancelling the refused request by its ID no longer stops the retry, whether the server or `McpClient::cancel()` does it. Cancel the future instead. If a slot completes another handshake on the client while the binder is still finishing the reconnect, the call is sent in that newer session, although the binder has not listed its tools.

## What ships with each seam

An abstract class with no implementation is a shape nobody has confirmed. Three of the four provider seams now ship one, so the seam is answered by code rather than by a promise:

- **`BaseElicitationProvider`** → `CallbackElicitationProvider`. One virtual method, so the adapter is a `std::function` -- the same shape as `Acp::CallbackPermissionProvider`, which is the one provider seam in the tree that gets used. The interface stays: a Qt Creator plugin or a mobile host may want a real class with state, and elicitation is where a host puts its own dialog.
- **`BaseRootsProvider`** → `DirectoryRootsProvider`. A set of absolute directories turned into percent-encoded `file://` roots, emitting `listChanged` when the set actually moves; an empty or relative path is refused with a warning rather than quietly becoming the working directory. Six virtual methods would have been a callback; one method plus a signal is a small object, and every host that has roots at all has them as directories.
- **`BaseResourceProvider`** → `StaticResourceProvider`. An in-memory URI → contents map. Only two of its six virtuals are pure; a static provider fills those and inherits the rest, which is the cheapest possible proof that the optional half of the seam is optional in practice. Taking no subscriptions, it never sends `resourceUpdated`; it announces `listChanged` only when an entry of `resources/list` appears, disappears or changes its description.
- **`BasePromptProvider`** → nothing, deliberately. A prompt's value is `getPrompt(name, arguments)` rendering a template against those arguments; a static list that ignores the arguments would confirm nothing about the seam and would tempt hosts into shipping prompts that silently drop their inputs. The seam stays abstract until a real templating provider exists to shape it.

None of these are wired into `mcp-bridge`: what the bridge exposes is a product decision, not a consequence of a class existing.

## Ownership rules

- **`Rpc::JsonRpcSession`** — owned by `McpClient` or `McpServer`. Never outlives owner.
- **`Rpc::Transport`** — passed via constructor, NOT reparented. Caller owns lifetime.
- **`McpRemoteTool`** — parented to `ToolRegistry` (via `addTool`). Dies with registry or on `McpToolBinder` resync. Its id is `<server>_<tool>` when the binder knows the server name, so two servers exposing the same tool never collide.
- **`McpToolBinder`** — keeps an internal binding for each server, the context of all work for that server. Removing the server, destroying its client or deleting the binder ends that work, and the binder emits nothing more for the server, not even `serverInitFailed` for a handshake that was under way. `removeClient()` and deleting the binder are allowed in a slot on the binder's or the registry's signals. While a request is being sent, `removeClient()` is allowed too, but the binder may be deleted only if it owns neither the client nor the transport.
- **`McpToolCallRecovery`** — child of the binder. After `removeClient()` it stays until the calls in flight have ended. Deleting the binder ends them with an error.
- **Providers** (`BasePromptProvider`, `BaseResourceProvider`, `BaseRootsProvider`, `BaseElicitationProvider`) and sampling `BaseClient` — held as `QPointer`. Caller owns, must outlive server/client, and must keep them on the server's or client's thread: they are called from it and emit their signals on it, and installing one that lives elsewhere trips an assertion in Debug builds. The shipped implementations are ordinary `QObject`s and follow the same rule.
- **Ready answers** — a provider that already knows its answer returns `readyFuture(...)` from `FutureUtils.hpp`. No provider in the tree builds a `QPromise` by hand; the ones that still hold promises (`TerminalManager`'s exit waiters, the session request tables) are genuinely deferred, which is a different thing.
