# Migrating to 0.9

0.9 breaks source and binary compatibility with 0.8. Rebuild everything that links LLMQore; `find_package(LLMQore 0.8)` will not accept 0.9. This page lists what you have to change, in the order you are likely to hit it.

## MCP over HTTP

`Mcp::McpHttpTransport` is split by wire revision:

| 0.8 | 0.9 |
|---|---|
| `McpHttpTransport` with `spec = V2025_03_26` | `McpStreamableHttpTransport` |
| `McpHttpTransport` with `spec = V2024_11_05` | `McpSseHttpTransport` |
| either, chosen at run time | `makeHttpTransport(config, transport, parent)` |

```cpp
// 0.8
auto *transport = new Mcp::McpHttpTransport(config);

// 0.9 — the factory reads config.spec
Rpc::Transport *transport = Mcp::makeHttpTransport(config);
```

Both classes live in `<LLMQore/McpHttpTransport.hpp>`, take the same `HttpTransportConfig`, and are plain `Rpc::Transport`s. Behaviour you may notice:

- A second `initialize` starts a new session. Calls still open in the old one fail, and the old session is ended with an HTTP `DELETE`.
- `stop()` and the destructor end the session with `DELETE` as well. A server that answers 405 is fine.
- Once `initialize` returns, the transport keeps a `GET` stream open for messages the server sends on its own. It holds one HTTP connection for the whole session.
- `HttpTransportConfig::headers` can no longer override `Accept`, `Content-Type`, `Mcp-Session-Id`, `MCP-Protocol-Version`, `Last-Event-ID` or `Cache-Control`. Such entries are dropped, and the transport logs one warning when it is created. Put credentials in `Authorization` or your own `X-` headers as before.

## Serving MCP over HTTP

`McpHttpServerTransport` now checks the `Origin` of every request with its default configuration. A client that sends no `Origin`, as non-browser clients do, and a page served from `localhost`, `127.0.0.0/8` or `[::1]` work as before. A browser page from any other origin gets 403 where 0.8 accepted it.

Set `allowedOrigins` to the origins your web client is served from; requests must then carry one of them:

```cpp
LLMQore::Mcp::HttpServerConfig config;
config.allowedOrigins = {"https://app.example"};
```

`config.allowAnyOrigin = true` restores the 0.8 behaviour and is meant for development only. Responses no longer carry `Access-Control-Allow-Origin: *`: the header names the allowed origin, and requests without `Origin` get none.

A request whose `MCP-Protocol-Version` is not a revision LLMQore knows is answered with 400.

## Your own `Rpc::Transport`

`Rpc::Transport` has three new members:

- `sendFailed(message, reason)` — emit it when a request you were handed can never be answered (the connection refused it, the HTTP request failed). `JsonRpcSession` fails that request at once instead of waiting for its timeout.
- `virtual void abandon(const QString &requestId)` — the session calls it when it stops waiting for a request, after a cancel or a timeout. The default does nothing. Override it if each request holds a resource of its own, such as a connection, and release that resource without emitting `sendFailed`.
- `requestRejected(requestId)`, added after 0.9.0 — optional. Read [its contract](acp/architecture/transport-and-session.md#what-is-generic) before you emit it, because a tool call may be sent again on this signal.

## Reading MCP resources

`resources/read` answers with an array, and one URI may resolve to several entries: the files of a directory, or a text part next to a binary one. 0.8 kept the first entry and dropped the rest without notice; 0.9 hands over all of them, on both sides of the wire.

| 0.8 | 0.9 |
|---|---|
| `QFuture<ResourceContents> McpClient::readResource(uri)` | `QFuture<QList<ResourceContents>> McpClient::readResource(uri)` |
| `QFuture<ResourceContents> BaseResourceProvider::readResource(uri)` | `QFuture<QList<ResourceContents>> BaseResourceProvider::readResource(uri)` |

```cpp
// 0.8
client->readResource(uri).then(this, [](const Mcp::ResourceContents &contents) {
    show(contents.text);
});

// 0.9
client->readResource(uri).then(this, [](const QList<Mcp::ResourceContents> &contents) {
    for (const Mcp::ResourceContents &entry : contents)
        show(entry.text);
});
```

On the client, an empty `contents` array is now an empty list. It used to come back as one default-constructed `ResourceContents`, which looked like an empty resource.

A provider returns every entry the URI resolves to, in order. For a URI that is not its own it fails the future or returns an empty list, and `McpServer` asks the next provider.

Every entry needs a `uri`, as the protocol requires. `McpServer` drops an entry without one, and a provider none of whose entries has a `uri` counts as a miss. A provider ported from 0.8 that still answers a foreign URI with one default-constructed `ResourceContents` is therefore skipped, as before.

## Mistral

`MistralClient` is removed. Mistral speaks the OpenAI chat API, so use `OpenAIClient` with the Mistral profile:

```cpp
// 0.8
auto *client = new LLMQore::MistralClient(url, apiKey, model);

// 0.9
auto *client = new LLMQore::OpenAIClient(url, apiKey, model);
client->setProfile(LLMQore::mistralProfile());
```

The profile keeps the `/v1/chat/completions` and `/v1/models` paths and the `llmqore.mistral` log category. Other endpoints, such as FIM, are still passed to `sendMessage()` as a path.

`setProfile()` replaces the whole profile, including headers set earlier with `setHeader()`, so call it first.

## `ask()` attaches tools

`BaseClient::ask(Conversation, ...)` now adds a `tools` array built from the client's `ToolsManager` whenever it has enabled tools; `extra` is applied after it and wins. `ask(QString)` builds a one-turn `Conversation` and goes the same way. If a model rejects `tools`, pass `{"tools": ...}` yourself in `extra`, disable the tools, or call `sendMessage()`, which adds nothing.

## Subclassing `BaseClient`

The protected surface was rebuilt around a shared request pipeline. A subclass now describes its provider rather than driving the stream:

| 0.8 | 0.9 |
|---|---|
| override `processBufferedResponse(id, QByteArray)` | override `processBufferedBody(id, QJsonObject)`; the base has parsed the JSON and failed the request on an `error` field already |
| override `onStreamFinished()` / `flushStreamBuffers()` | gone; return `StreamFraming::JsonLines` from `streamFraming()` and override `processJsonLine()`, or keep `processSseEvent()` for SSE |
| override `parseHttpError()` | override `errorAnnotations()`; `errorMessageFrom()` and `describeError()` format the message |
| `setLogCategory()`, auth scheme and headers set one by one | `setProfile(ProviderProfile{...})` |
| `messageAs<T>()` | `messageForRequest()` |
| `m_url`, `m_apiKey`, `m_model` | `url()`, `apiKey()`, `model()` |
| post the request yourself | `postJson(payload, endpoint, mode)` |
| set message state with flags | `applyEffects(id, MessageEffects{...})` |

`ask(QString)` is no longer virtual; override `buildConversationPayload()` to shape what `ask()` sends.

## Subclassing `BaseMessage`

| 0.8 | 0.9 |
|---|---|
| override `stopReason()` | call `recordStopReason(reason, StopReasonMap{...})`; `stopReason()` reads it |
| override `startNewContinuation()` | override `clearDerivedCaches()` |
| `getOrCreateTextContentIndex()` | `ensureTextContentIndex()` |

`ToolCallAccumulator`, `completeToolCall()` and `completeAllToolCalls()` collect streamed tool arguments, so a message no longer needs its own buffers for them.

## Headers you included by accident

`BaseClient.hpp` and the client headers no longer include `SSEParser.hpp` or `RpcLineFramer.hpp`. `SSEEvent` moved to `<LLMQore/SSEEvent.hpp>`. Include what you use.

## Providers and threads

A provider handed to `McpClient` or `McpServer` must live on its thread; Debug builds now assert this. See [Thread contract](threading.md).

## Changes after 0.9.0

These need no change to build. Behaviour you may notice:

- `McpToolBinder::serverInitFailed` and `ToolsManager::mcpServerInitFailed` are no longer emitted for a server that is removed, or whose client is destroyed, during its handshake. If you count the servers that are still starting, count such a removal yourself. `serverInitialized` does not follow either when a slot on `toolsSynced` removes the server or closes its connection.
- With automatic reconnect, a `tools/call` that a restarted Streamable HTTP server refused is [sent once more](mcp/architecture/classes.md#retry-after-a-stale-session) instead of failing.
- With automatic reconnect, a tool call that is in flight ends with an error result when the connection closes or the client is destroyed, and with its own answer when the server is removed. In 0.9.0 its future was cancelled without a result on Qt 6 and never finished on Qt 5.
- When a client cancels a `tools/call`, `McpServer` cancels the future the tool returned. A tool must therefore not return the same future for several calls. If the cancellation comes first, the tool does not run.
- A `notifications/cancelled` must name the request ID in its original JSON type: `"1"` no longer cancels request `1`.
