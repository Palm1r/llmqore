# MCP Protocol Coverage

Status of Model Context Protocol support in this library, cross-referenced with the
authoritative [MCP specification 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25).

**Legend**

- ✅ **Implemented** — working end-to-end, covered by tests or verified by live probe
- 🟡 **Partial** — usable but with documented gaps
- ❌ **Not implemented** — out of scope for the current MVP
- 🚫 **Will not implement** — not applicable to a client-library (e.g. server-side OAuth issuer)

Declared protocol version: `2025-11-25` (`include/LLMQore/McpTypes.hpp:30`).
Accepted during negotiation: `2025-11-25`, `2025-06-18`, `2025-03-26`, `2024-11-05`
(`include/LLMQore/McpTypes.hpp:35-40`).

---

## Summary by section

| Section                   | Coverage     |
|---------------------------|--------------|
| Base protocol & framing   | ✅ Full       |
| Lifecycle & negotiation   | ✅ Full       |
| Transport: stdio          | ✅ Full (client + server) |
| Transport: Streamable HTTP (2025-03-26+) | 🟡 Client + server (server: no long-lived GET push) |
| Transport: HTTP+SSE (2024-11-05 legacy)  | 🟡 Client only |
| Authorization             | ❌ Not implemented |
| Server → Tools            | ✅ Full (incl. rich content blocks, title, icons, outputSchema, _meta) |
| Server → Resources        | ✅ Full (incl. templates, title, icons, _meta) |
| Server → Prompts          | ✅ Full (list, get, list_changed) |
| Server → Logging method   | ✅ Full (setLevel + notifications/message) |
| Server → Completion       | ✅ Full (completion/complete for prompts + resource templates) |
| Client → Roots            | ✅ Full (list + list_changed, via BaseRootsProvider) |
| Client → Sampling         | ✅ Full (setSamplingClient wires any BaseClient; tool-calling-in-sampling works via existing ToolsManager loop) |
| Client → Elicitation      | 🟡 Plumbing only (BaseElicitationProvider + server-side createElicitation; host provides the UI) |
| Utility: Ping             | ✅ Both directions (client + server) |
| Utility: Cancellation     | ✅ Client-side cancel + server-side handler abort |
| Utility: Progress         | ✅ Progress tokens, `notifications/progress`, per-call callbacks |
| Utility: Tasks (experimental 2025-11-25) | ❌ Not implemented |
| Utility: `_meta` field    | ✅ Round-tripped on ToolInfo / ResourceInfo / ResourceTemplate / PromptInfo |
| Utility: `icons` (2025-11-25) | ✅ Round-tripped on Implementation / ToolInfo / ResourceInfo / ResourceTemplate / PromptInfo |
| JSON Schema 2020-12       | ✅ Compatible |

---

## 1. Base protocol

### Message format (JSON-RPC 2.0)

| Requirement | Status | Notes |
|---|---|---|
| Request with `id` (string or integer) | ✅ | `JsonRpcSession` allocates string ids from `QAtomicInteger` (`source/rpc/JsonRpcSession.cpp`). Strings, not integers, to avoid edge cases. |
| `id` MUST NOT be `null` in requests | ✅ | Enforced by the type of our counter. |
| `id` MUST be unique per session | ✅ | Monotonic `fetchAndAddRelaxed`. |
| Response echoes request `id` | ✅ | `JsonRpcSession::sendResponse`. |
| Error envelope `{ code, message, data? }` | ✅ | `JsonRpcSession::sendError`. |
| Notifications (no `id`) | ✅ | `JsonRpcSession::sendNotification`. |
| Standard error codes (-32700, -32600, -32601, -32602, -32603) | ✅ | Declared in `include/LLMQore/McpTypes.hpp`. Unknown methods auto-return `-32601`. |
| MCP-extension error codes (-32002, -32800, -32801) | ✅ | `-32800 RequestCancelled` actively returned by `dispatchRequest` when the handler's future throws `Rpc::CancelledError`. |
| Server throws `Rpc::RemoteError` → serialised to error envelope | ✅ | `source/rpc/JsonRpcSession.cpp`. |

### Lifecycle

| Method / notification | Client | Server | Tests |
|---|---|---|---|
| `initialize` request | ✅ `McpClient::connectAndInitialize` | ✅ `McpServer` handler | `tst_McpLoopback.FullHandshakeListAndCallTool`, manual probe against Qt Creator |
| `notifications/initialized` | ✅ emitted after init response | ✅ accepted no-op | Loopback |
| Protocol version negotiation | ✅ A version outside `knownProtocolVersions()` in the server's answer fails `connectAndInitialize()` with `Rpc::ProtocolError`, reports it on `errorOccurred` and closes the transport, without sending `notifications/initialized` | ✅ `McpServer.cpp` — list-based negotiation across all four known revisions | `tst_McpLoopback.AnUnsupportedVersionFromTheServerFailsInitializeAndCloses`, manual probe |
| Shutdown | n/a | n/a | MCP does not define an explicit `shutdown` RPC — sessions end by closing the transport. We do that in `McpClient::shutdown()` and `McpServer::stop()`. |

### Authorization

| Feature | Status |
|---|---|
| OAuth 2.1 / OIDC Discovery / Dynamic Client Registration / OAuth Client ID Metadata Documents / `WWW-Authenticate` scoped consent | ❌ Not implemented. Static HTTP headers via `HttpTransportConfig::headers` only; protocol headers in that map are ignored with a warning. |
| Stdio transport: retrieve credentials from environment | ✅ by convention — `StdioLaunchConfig::environment` is user-controlled. |

### JSON Schema dialect

| Requirement | Status |
|---|---|
| Default dialect JSON Schema 2020-12 | ✅ Our tool/resource schemas use plain `type`/`properties`/`required`/`enum`, valid in draft-7 through 2020-12 alike. We never set `$schema` explicitly. |
| Support at least 2020-12 | ✅ For the subset of features we use. |
| Validate schemas by declared or default dialect | 🟡 We forward schemas verbatim to the LLM provider. Per SEP-1303 guidance, input validation errors should become tool execution errors, not protocol errors, and we surface them via `isError: true`. |

### `_meta` field

| Requirement | Status |
|---|---|
| Round-trip unknown `_meta` values | ✅ Preserved verbatim on `ToolInfo`, `ResourceInfo`, `ResourceTemplate`, `PromptInfo`, and `ServerCapabilities::extras`. `McpTypes` tests cover the tool case end-to-end. |
| Respect reserved prefix rules (`modelcontextprotocol`/`mcp`) | 🟡 Documentation-only — we don't inject our own `_meta` entries anywhere, so there's nothing to collide. |

### `icons` (new in 2025-11-25)

✅ `IconInfo` struct in `include/LLMQore/McpTypes.hpp`, round-tripped on
`Implementation`, `ToolInfo`, `ResourceInfo`, `ResourceTemplate`, and `PromptInfo`.
`McpServer::tools/list` surfaces each tool's `BaseTool::displayName()` as `title`
when it differs from the id; loading icon binaries into `IconInfo::src` (as a
`data:` URI) is left to the host application.

---

## 2. Transports

### Stdio transport

| Feature | Client | Server |
|---|---|---|
| Newline-delimited JSON framing | ✅ `include/LLMQore/RpcLineFramer.hpp` | ✅ same |
| UTF-8, compact JSON, one object per line | ✅ | ✅ |
| Stderr reserved for logging | ✅ | ✅ |
| `QProcess` launch on client, with env + cwd + startup timeout | ✅ `Rpc::StdioClientTransport` | n/a |
| Windows `.cmd`/`.bat`/`npx` auto-wrap via `cmd.exe /c` | ✅ | n/a |
| Windows stdin reading without FILE* buffering stall (uses `_read` on fd) | n/a | ✅ |
| POSIX stdin reading via `::read(fileno(stdin))` | n/a | ✅ |
| Graceful child process shutdown (kill + wait) | ✅ | n/a |
| `LLMQORE_MCP_TRACE` env var → append-mode tracefile for debugging | n/a | ✅ |

### Streamable HTTP (2025-03-26, 2025-06-18, 2025-11-25)

| Feature | Client | Server |
|---|---|---|
| POST JSON-RPC to single endpoint | ✅ `McpStreamableHttpTransport` | ✅ `McpHttpServerTransport` (manual HTTP/1.1 over `QTcpServer`, no `Qt6::HttpServer` dep) |
| `Accept: application/json, text/event-stream` | ✅ | ✅ |
| Parse JSON response | ✅ | ✅ `application/json` for single responses |
| Parse SSE response (short-lived, per-POST) | ✅ Read as a stream: each event is dispatched as it arrives, so a server request sent before the response (e.g. `elicitation/create` during `tools/call`) is answered while the call is still open | ✅ Used when flushing queued server→client messages alongside the response |
| `MCP-Protocol-Version` header (2025-06-18) | ✅ Sent only after a supported revision is negotiated. If version negotiation fails, a cleanup `DELETE` carries the assigned session ID without the rejected version. | ✅ A value outside `knownProtocolVersions()` → HTTP 400; a request without the header is accepted. Not compared with the negotiated revision |
| `Mcp-Session-Id` header tracking | ✅ Echoed on every request. A new `initialize` goes without it and starts a new session; calls still open in the old one fail | ✅ Generated as a UUIDv4 at construction and again after a `DELETE`, echoed on every response; a mismatched id → HTTP 404, an ended one → 404 |
| Session termination via `DELETE` | ✅ `stop()`, a new `initialize` and destruction send `DELETE` with the session's `Mcp-Session-Id` and a 5 s timeout, without waiting for the answer; a 405 or a failure is ignored. Not sent after the server ended the session with a 404. From the destructor it is delivered only through an injected `HttpTransport`: the private `HttpClient` is destroyed with the transport and takes the request with it | ✅ 200 for the current session id, then 404 for that id; the next session gets a new id. No id → 400 |
| 202 Accepted with empty body | ✅ Treated as notification ack | ✅ Replied for inbound notifications when no queued server messages |
| Long-lived `GET /mcp` server-to-client push | ✅ Opened only when `initialize` returns a supported revision, carrying `Mcp-Session-Id` and `MCP-Protocol-Version`; requests and notifications on it reach the session like any other message, in the order they arrived, even when a handler spins a nested event loop. A dropped stream reconnects after 1 s, doubling to 30 s while attempts keep failing, and never sooner than the `retry` the server last sent; a stream that stayed up for a second or delivered a message restarts the backoff. Once the wait has grown to its maximum the transport says so once, as a warning and through `errorOccurred`, and logs when a stream works again. HTTP 408, 409, 425, 429 and 5xx other than 501 are retried the same way, and a 400 to a `GET` that carried `Last-Event-ID` is retried without it. A 404 once the stream has been accepted means the session is gone and ends it, as on POST. Any other answer that is not a 2xx event stream ends listening until the next session: quietly for HTTP 405, which means the server offers no such stream, with a warning otherwise. Reconnects stop once the injected `HttpTransport` is deleted. | ❌ Server replies HTTP 405 Method Not Allowed to `GET`. Spontaneous server→client traffic is instead **buffered and flushed on the next inbound POST's response** via SSE — workable for sampling round-trips, insufficient for purely spontaneous notifications while no client is polling. |
| Polling SSE / resumption via GET / event-id encoding (2025-11-25) | ✅ A reconnecting `GET` sends `Last-Event-ID`: the id in effect when the last event ended, including an id on an event without data (the 2025-11-25 priming event); an empty `id:` clears it. The cursor is dropped when the server answers 400, or when a resumed stream closes at once without sending anything. The `retry` field is honoured. A POST stream that ends or breaks before the answer arrives, after the server gave it an event id, is resumed the same way: a `GET` with that stream's `Last-Event-ID`, after the same backoff and never sooner than its `retry`, repeated for as long as the server keeps closing the stream without the answer. The request fails if the server answers the resumption with 400 or any other error that is not transient, and the session ends on 404. There is no attempt limit: the request's own timeout abandons it, and with it any resumption still pending. | ❌ No `GET` stream. |
| HTTP 403 Forbidden for invalid Origin headers (2025-11-25 requirement) | n/a | ✅ By default only requests without `Origin` and from loopback origins pass; a non-empty `HttpServerConfig::allowedOrigins` replaces that rule with an exact match, and `allowAnyOrigin` turns the check off for development. `Access-Control-Allow-Origin` names the allowed origin, never `*` unless `allowAnyOrigin` is set. |
| Tests | — | ✅ `tst_McpHttpServer.HandshakeAndToolCallOverHttp` — full initialize + tools/list + tools/call round-trip via `McpStreamableHttpTransport` → `McpHttpServerTransport` over TCP loopback. |

### Legacy HTTP+SSE (2024-11-05)

| Feature | Client | Server |
|---|---|---|
| Long-lived `GET /sse` event stream | ✅ `McpSseHttpTransport` | — |
| Parse `event: endpoint` | ✅ | — |
| Queue outbound messages until endpoint is resolved | ✅ | — |
| POST to announced endpoint | ✅ | — |
| Parse `event: message` back via SSE | ✅ | — |
| Verified against Qt Creator 19.0.0 MCP server | ✅ `example/mcp-http-probe` + manual run |

### In-process pipe transport

| Feature | Status |
|---|---|
| `Rpc::PipeTransport::createPair` for loopback tests and embedded server+client | ✅ |
| Queued signal/slot delivery (thread-safe via Qt event loop) | ✅ |

---

## 3. Server features

### Tools

| Method / notification | Client | Server | Tests |
|---|---|---|---|
| `tools/list` | ✅ `McpClient::listTools`, every page (see Pagination) | ✅ `McpServer` handler | `tst_McpLoopback.FullHandshakeListAndCallTool`, `ListToolsFollowsNextCursorToTheLastPage`, `tst_McpToolBinder.BindsToolsFromEveryPageOfThePaginatedList` |
| `tools/call` | ✅ `McpClient::callTool` | ✅ An unknown tool name is answered with `-32602` (Invalid params), a tool that throws or whose future fails with an `isError` result that carries the error text | Same + end-to-end via `McpRemoteTool`, `tst_McpLoopback.CallingAnUnknownToolFailsWithInvalidParams`, `AToolThatThrowsAtOnceGivesAnErrorResultWithItsText`, `AToolThatThrowsNoStdExceptionGivesAnErrorResult` |
| `notifications/tools/list_changed` | ✅ Client emits `toolsChanged` signal | ✅ Server emits on `addTool`/`removeTool` | `tst_McpLoopback.ToolsChangedNotificationRefreshesBinding` |
| Server declares `tools.listChanged: true` capability | — | ✅ Unconditional | — |
| Tool `name`, `description`, `inputSchema` | ✅ `ToolInfo` struct | ✅ | tst_McpTypes round-trip |
| Tool `annotations` | 🟡 Preserved on `ToolInfo`, not actively read | 🟡 Preserved | |
| Tool `outputSchema` (2025-06-18+) | ✅ Field on `ToolInfo` (`outputSchema`). `BaseTool::executeAsync` returns `LLMQore::ToolResult` with an optional `structuredContent` payload; server-side serialises it; no schema-driven validation yet. | | |
| Tool `title` field (2025-11-25) | ✅ `ToolInfo::title`. `McpServer::tools/list` populates it from `BaseTool::displayName()` when it differs from `id`. | ✅ | `tst_McpTypes.ToolInfoRoundTripWithTitleIconsAndMeta` |
| Tool `icons` (2025-11-25) | ✅ `ToolInfo::icons` round-trips | ✅ | Same test |
| Tool `_meta` | ✅ Round-tripped on `ToolInfo::meta` | ✅ | Same test |
| `isError: true` content block | ✅ `BaseTool` returns `ToolResult::error(msg)`. Server preserves the flag; `ToolHandler` flattens errored results onto `toolFailed`. |
| Tool-call content types: text | ✅ `ToolContent::Text` |
| Tool-call content types: image | ✅ Base64 wire encoding; end-to-end for Claude, OpenAI Responses (via `input_image` blocks in `function_call_output.output`), and Google Gemini 3-series (via `functionResponse.parts[].inlineData`) |
| Tool-call content types: audio (2025-03-26+) | ✅ `ToolContent::Audio` — also flows through Gemini's `inlineData` parts when the ToolResult carries audio |
| Tool-call content types: resource | ✅ `makeResourceText` / `makeResourceBlob` |
| Tool-call content types: resource_link (2025-06-18+) | ✅ `makeResourceLink` |
| `structuredContent` payload (2025-06-18+) | ✅ `ToolResult::structuredContent` |

**BaseTool adapter pattern** — every `McpRemoteTool` is a drop-in `BaseTool`, so any
`LLMQore::BaseClient` (Claude, OpenAI, Ollama, Google, LlamaCpp) transparently consumes
MCP tools via the existing `ToolsManager` multi-turn loop. See
`include/LLMQore/McpRemoteTool.hpp` and the `McpToolBinder` helper.

**ToolResult** (`include/LLMQore/ToolResult.hpp`) is the canonical rich tool output
type for the whole library.

### Resources

| Method / notification | Client | Server | Tests |
|---|---|---|---|
| `resources/list` | ✅ `McpClient::listResources`, every page (see Pagination) | ✅ Aggregates across every registered `BaseResourceProvider` | `tst_McpLoopback.ResourcesListAndRead`, `ListResourcesFollowsNextCursorToTheLastPage` |
| `resources/read` | ✅ `McpClient::readResource` returns every entry of `contents` as `QList<ResourceContents>` | ✅ Tries each provider in order; the first that returns at least one entry with a `uri` wins, and all such entries are sent; an entry without a `uri` is dropped; [Sequential try-each](architecture/async-patterns.md#patterns) says what happens when a provider fails or none wins | Same, plus `tst_McpLoopback.ReadResourceReturnsEveryEntryOfContents`, `ReadResourceSkipsAProviderThatReturnsNoEntries`, `ReadResourceSkipsAProviderThatFailsTheFuture`, `ReadResourceSkipsALaterProviderThatThrowsAtOnce`, `AnUnknownUriOfAStaticProviderIsAnsweredWithInvalidParams`, `ReadResourceSkipsAProviderWhoseEntriesHaveNoUri`, `ReadResourceDropsEntriesWithoutAUri`, `ReadResourceWithEmptyContentsYieldsAnEmptyList` |
| `resources/templates/list` (URI-templated resources) | ✅ `McpClient::listResourceTemplates`, every page (see Pagination) | ✅ `BaseResourceProvider::listResourceTemplates` virtual (default: empty list). Aggregates across all providers. | `tst_McpLoopback.ResourceTemplatesListRoundTrips`, `ListResourceTemplatesFollowsNextCursorToTheLastPage` |
| `resources/subscribe` | ✅ `McpClient::subscribeResource` | ✅ Delegated to providers that declare `supportsSubscription()` | — |
| `resources/unsubscribe` | ✅ `McpClient::unsubscribeResource` | ✅ | — |
| `notifications/resources/list_changed` | ✅ Client emits `resourcesChanged` signal | ✅ Server forwards from provider's `listChanged` signal, one notification per event-loop turn | `tst_McpLoopback.ResourceListChangesInOneTurnReachTheClientOnce` |
| `notifications/resources/updated` | ✅ Client emits `resourceUpdated(uri)` signal | ✅ Server forwards from provider's `resourceUpdated` signal | — |
| Server declares `resources.listChanged` / `resources.subscribe` capabilities | — | ✅ Conditional on provider presence + subscription support | — |
| Resource `title` / `icons` / `_meta` (2025-11-25) | ✅ Round-tripped on `ResourceInfo` and `ResourceTemplate` | ✅ | `tst_McpTypes.ResourceTemplateAndRootRoundTrip` |
| Resource content types: text | ✅ `ResourceContents::text` |
| Resource content types: blob (base64) | ✅ `ResourceContents::blob`, serialised as base64 on the wire |

### Prompts

✅ **Full CRUD coverage** via `BasePromptProvider`.

| Method / notification | Client | Server | Tests |
|---|---|---|---|
| `prompts/list` | ✅ `McpClient::listPrompts`, every page (see Pagination) | ✅ Aggregates across every registered `BasePromptProvider` | `tst_McpLoopback.PromptsListAndGet`, `ListPromptsFollowsNextCursorToTheLastPage`, `ListPromptsSkipsAProviderThatGivesNoResult`, `ListPromptsSkipsAProviderThatThrowsAtOnce` |
| `prompts/get` (with argument substitution) | ✅ `McpClient::getPrompt` | ✅ `BasePromptProvider::getPrompt` returns a `PromptGetResult` | Same, plus `tst_McpLoopback.TheFirstErrorOfAPromptProviderIsSentOnlyWhenNoneAnswers` |
| `notifications/prompts/list_changed` | ✅ Client emits `promptsChanged` signal | ✅ Server forwards from provider's `listChanged` signal | Direct type-test coverage |
| Server declares `prompts.listChanged` capability | — | ✅ Conditional on provider presence | `tst_McpTypes.ServerCapabilitiesPreservePromptsAndLogging` |
| Prompt arguments (name, description, required) | ✅ `PromptArgument` struct | ✅ | `tst_McpTypes.PromptInfoAndGetResultRoundTrip` |
| Prompt messages (role + content block) | ✅ `PromptMessage` struct | ✅ | Same |
| Prompt `title` / `icons` / `_meta` | ✅ Round-tripped | ✅ | Same |

`BasePromptProvider` lives in `include/LLMQore/BasePromptProvider.hpp`; subclass it,
override `listPrompts()` and `getPrompt()`, then register with
`McpServer::addPromptProvider()`. Report missing-prompt / bad-argument conditions by
throwing `Rpc::RemoteError(ErrorCode::InvalidParams, ...)`, from `getPrompt()` itself or
from inside the future. The client receives its code and text if no other provider answers
the request ([Sequential try-each](architecture/async-patterns.md#patterns)). The text of
any other exception is not sent to the client.

### Completion

✅ **Full coverage** for prompts and resource URI templates.

| Feature | Status |
|---|---|
| `completion/complete` request handler | ✅ `McpServer` dispatches by `ref.type` (`ref/prompt` / `ref/resource`) across every registered `BasePromptProvider` / `BaseResourceProvider` and merges their results. |
| `completions` capability advertised during `initialize` | ✅ Flagged whenever at least one prompt or resource provider is registered. |
| `BasePromptProvider::completeArgument(promptName, argumentName, partialValue, contextArguments)` virtual | ✅ Default returns empty list — advisory API, no errors. |
| `BaseResourceProvider::completeArgument(templateUri, placeholderName, partialValue, contextArguments)` virtual | ✅ Same default semantics. |
| Client helper `McpClient::complete(ref, argumentName, partialValue, contextArguments)` | ✅ Returns `CompletionResult { values, total?, hasMore }`. |
| `context.arguments` field for dependent-value completion (2025-06-18+) | ✅ Forwarded verbatim to providers. |
| Tests | ✅ `tst_McpTypes.CompletionTypesRoundTrip`, `ServerCapabilitiesCompletionsFlag`; `tst_McpLoopback.CompletionCapabilityAdvertisedWithProviders`, `CompletionForPromptArgumentReturnsFilteredSuggestions`, `CompletionForResourceTemplatePlaceholder`, `CompletionDefaultProviderReturnsEmptyList`, `CompletionSkipsAProviderThatGivesNoResult`, `CompletionSkipsAProviderThatThrowsAtOnce`. |

Note: completion is deliberately advisory — provider implementations that
cannot answer should return an empty `CompletionResult` rather than throw.
Errors from providers are swallowed by the server handler for the same reason,
so a broken completer never crashes the calling client's UI.

### Logging

✅ **Full coverage.**

| Feature | Status |
|---|---|
| Session default | ✅ Each `initialize` resets `McpServer::currentLogLevel()` to `info` before `clientInitialized`. If the previous level was different, the server emits `logLevelChanged("info")` first. |
| `logging/setLevel` request (client → server) | ✅ `McpServer` stores a valid level and emits `logLevelChanged(level)`. Invalid levels return `-32602` without changing the threshold or emitting the signal. |
| `notifications/message` (server → client) | ✅ `McpServer::sendLogMessage()` sends only known levels at or above `currentLogLevel()` in syslog order (debug < info < notice < warning < error < critical < alert < emergency). It drops unknown levels. The client emits `McpClient::logMessage(level, logger, data, message)` for each notification it receives. |
| `logging` capability advertised during `initialize` | ✅ Controlled by `McpServerConfig::advertiseLogging` (default true). |
| Standard log levels (debug/info/notice/warning/error/critical/alert/emergency) | ✅ Constants in `LLMQore::Mcp::LogLevel` namespace. |
| Tests | ✅ `McpLoopbackTest.SetLogLevelIsRecordedOnServer`, `LogMessageNotificationFromServerToClient`, `LogMessagesBelowTheRequestedLevelAreNotSent`, `LogMessagesWithUnknownLevelsAreDropped`, `SetLogLevelRejectsALevelOutsideTheSpecification`, `McpHttpServerTest.NewSessionRestoresTheDefaultLogLevel` |

Note: Qt's `QLoggingCategory` system remains the primary debug/diagnostic channel
for library internals; the MCP logging channel is for application-level logs that
the host wants to expose to the connected client. [Logging](../integration.md#logging)
describes the categories and how to see the messages themselves.

---

## 4. Client features

| Feature | Status | Notes |
|---|---|---|
| Roots — `roots/list`, `notifications/roots/list_changed` | ✅ | `BaseRootsProvider` (`include/LLMQore/BaseRootsProvider.hpp`): subclass, override `listRoots()`, emit `listChanged()` when the set changes. Register with `McpClient::setRootsProvider()`. Handler installed by default; returns an empty list when no provider is set or the provider fails. Declares `roots.listChanged: true` capability during `initialize` if a provider is present. Tests: `tst_McpLoopback.RootsListRoundTripsFromServerToClient`, `ARootsProviderThatThrowsAtOnceGivesAnEmptyList`. |
| Sampling — `sampling/createMessage` | ✅ | Full end-to-end. `McpClient::setSamplingClient(BaseClient*, SamplingPayloadBuilder)` wires a live `BaseClient` as the executor for incoming `sampling/createMessage` requests. The library drives `BaseClient::sendMessage()` through the host-supplied payload builder, collects the finalised result via the `BaseClient::requestFinalized` signal (`CompletionInfo{fullText, model, stopReason}`), and wraps it into `CreateMessageResult` automatically. The `sampling` capability is declared during `initialize` when a sampling client is wired. Without it, incoming `sampling/createMessage` requests reply with `MethodNotFound`. Host builder lambdas own all provider-specific JSON serialisation — LLMQore never chases per-provider API evolution. **Tool-calling-inside-sampling (2025-11-25) comes for free** via the existing `ToolsManager` continuation loop: whatever tools (local `BaseTool` + remote `McpRemoteTool` from other servers) are registered on the `BaseClient` are available to the sampling call, and `requestFinalized` fires only after the full multi-turn loop converges. `McpServer::createSamplingMessage()` is the server-side initiator, with a capability guard that short-circuits with `Rpc::ProtocolError` if the peer never advertised `sampling`. Types (`SamplingMessage`, `ModelHint`, `ModelPreferences`, `CreateMessageParams`, `CreateMessageResult`) round-trip in `tst_McpTypes`; end-to-end happy path, capability guard, and client error propagation are covered in `tst_McpLoopback.Sampling*` using a `FakeSamplingClient` (a minimal `BaseClient` stub with canned completion). |
| Elicitation — `elicitation/create` (new in 2025-06-18, URL mode added 2025-11-25) | 🟡 | Protocol plumbing complete, symmetric to Sampling: `BaseElicitationProvider` (`include/LLMQore/BaseElicitationProvider.hpp`) is the abstract host-implemented hook; `McpClient::setElicitationProvider()` installs it, declares the `elicitation` capability during `initialize`, and dispatches incoming `elicitation/create` requests (replies with `MethodNotFound` when no provider is set). `McpServer::createElicitation()` is the server-side initiator with the same capability-guarded short-circuit as sampling. Types (`ElicitRequestParams` with `mode`/`url` for 2025-11-25 URL mode, `ElicitResult`, `ElicitationCapability`, `ElicitAction` constants) round-trip in `tst_McpTypes`; end-to-end happy path, capability guard, and provider refusal are covered in `tst_McpLoopback.Elicitation*`. **No UI is bundled** — the host decides whether to render a modal, embed a chat form, open a URL (URL mode), validate user input against `requestedSchema`, and whether to return `accept` / `decline` / `cancel`. See `BaseElicitationProvider.hpp` for the expected shape. |
| Tool calling inside sampling (`tools`/`toolChoice` params, new in 2025-11-25) | 🟡 | **Execution side done**: the `BaseClient` + `ToolsManager` loop runs tools transparently during a sampled call (see Sampling row above). **Parameter side not plumbed**: the `tools` / `toolChoice` fields a server can send in `sampling/createMessage` are parked in `CreateMessageParams::metadata` verbatim and must be lifted into the provider payload by the host's `SamplingPayloadBuilder` lambda. Follow-up: surface them as typed fields on `CreateMessageParams`. |

---

## 5. Utilities

| Utility | Status | Details |
|---|---|---|
| **Ping** (`ping`) | ✅ | `McpClient::ping(timeout)` returns `QFuture<void>`. Server- and client-side handlers installed by default. Tests: `tst_McpLoopback.PingRoundTrips`. |
| **Cancellation** (`notifications/cancelled`) | ✅ | `McpClient::callToolWithProgress()` returns a `CancellableToolCall` struct with a `requestId`. Call `McpClient::cancel(requestId, reason)` (or `session()->cancelRequest()` directly) to send `notifications/cancelled { requestId, reason? }` to the peer and complete the local future with `Rpc::CancelledError`. A request that times out is cancelled the same way with reason `Request timed out`; `initialize` is never cancelled. Either way the transport is told to abandon the request (`Rpc::Transport::abandon`), which over Streamable HTTP closes its POST stream. On the server side, `JsonRpcSession` marks the in-flight incoming id on cancellation and suppresses the final response; request handlers can poll `session()->isRequestCancelled(id)` between expensive steps. Tests: `tst_McpLoopback.CancelRequestAbortsOutstandingCall`. |
| **Progress** (`notifications/progress`) | ✅ | Built on progress tokens carried in `params._meta.progressToken`. `JsonRpcSession::sendCancellableRequest()` tags outbound requests with a token equal to the request id and routes `notifications/progress` back to the caller's registered `ProgressHandler`. Server-side request handlers call `session()->sendProgress(token, progress, total, message)` using `session()->currentProgressToken()` captured inside the handler. `McpClient::callToolWithProgress(name, args, onProgress)` is a convenience wrapper that registers and clears the handler around the call. Tests: `tst_McpLoopback.ProgressNotificationsDeliveredToCallback`. |
| **Pagination** (`cursor` / `nextCursor`) | ✅ | `McpClient::listTools()`, `listResources()`, `listResourceTemplates()` and `listPrompts()` send the server's `nextCursor` back as `params.cursor` and keep asking until a page comes without one, then resolve with the items of every page in order. A `nextCursor` that is empty, `null` or not a string ends the listing. The pages are requested one after another, each with its own request timeout, and `cachedTools()` changes only once the last page has arrived. The listing fails, and none of its items are returned, when a page fails (for example with `-32602` for a cursor the server no longer accepts), when the server sends a cursor it already sent, and when it still sends a `nextCursor` after 1000 pages; the last two fail with `Rpc::ProtocolError`. `McpServer` answers each list request with the complete list and never sends `nextCursor`. Tests: `tst_McpLoopback.*FollowsNextCursorToTheLastPage`, `AnEmptyOrNullNextCursorEndsTheListing`, `ListingFailsWhenTheServerIgnoresTheCursor`, `ListingFailsWhenTheCursorsGoRoundInACircle`, `ListingFailsWhenTheServerNeverStopsPaging`, `AFailedPageFailsTheWholeListing`. |
| **Tasks** (experimental 2025-11-25) | ❌ | Durable / pollable / deferred tool invocations. Out of scope for MVP. |
| **Error reporting** | ✅ | JSON-RPC error envelopes; exceptions in handlers are caught and serialised. `Rpc::CancelledError` maps to `-32800 RequestCancelled`. A handler whose future ends without a result is answered with `-32603 InternalError`. |
| **Argument completion** | ❌ | See Completion above. |

---

## 6. Testing coverage

| Scope | Where |
|---|---|
| `Rpc::LineFramer` (partial reads, CRLF, UTF-8 boundaries, empty lines) | `tests/tst_RpcLineFramer.cpp` (7 cases) |
| `McpTypes` JSON round-trips | `tests/tst_McpTypes.cpp` — `Implementation`, `ToolInfo` (incl. title/icons/_meta), `InitializeResult`, `ResourceContents` text + blob, `ResourceTemplate`, `Root`, `PromptInfo`, `PromptGetResult`, `ServerCapabilities` (prompts + logging + completions), `ClientCapabilities` (roots + sampling + elicitation), `CompletionReference`/`CompletionArgument`/`CompletionResult`, `SamplingMessage`/`ModelHint`/`ModelPreferences`/`CreateMessageParams`/`CreateMessageResult`, `ElicitRequestParams` (form + url mode) / `ElicitResult` (accept + decline) — **20 cases** |
| `ToolResult` factories, `asText()` flattening, content block round-trips, full envelope round-trip with `structuredContent` and `isError` | `tests/tst_ToolResult.cpp` (18 cases) |
| End-to-end loopback: handshake, tools/list + call, tools/list_changed, `McpToolBinder`, resources/list + read, resources/templates/list, prompts/list + get, roots/list (server→client), ping, logging/setLevel + notifications/message, progress, cancellation, completion/complete (prompt, resource template, default empty, capability advertisement), sampling/createMessage (happy path, MethodNotFound guard, provider refusal), elicitation/create (happy path, capability guard, provider refusal) | `tests/tst_McpLoopback.cpp` — **22 cases** via `Rpc::PipeTransport` |
| Server-side HTTP hosting round-trip (handshake + tools/list + tools/call) | `tests/tst_McpHttpServer.cpp` — **1 case** pairing `McpStreamableHttpTransport` against `McpHttpServerTransport` over TCP loopback |
| Real stdio transport (Windows `QProcess` path) | Manual: `mcp_probe_*.jsonl` piped into `example-mcp-server.exe` |
| Real HTTP+SSE transport (`2024-11-05`) | Manual: `example-mcp-http-probe --spec 2024-11-05 http://127.0.0.1:3001/sse` against Qt Creator 19.0.0 MCP server |
| Chat example end-to-end (MCP tools appear alongside local tools in any provider's `ToolsManager`) | `example/example-chat.exe` + `example/mcp-servers.json` |
| Self-hosted MCP server under `claude mcp add` | Verified against Claude Code CLI in this repo during development |

**Integration tests** (`tests/integration/tst_ClaudeMcpIntegration.cpp`) — ✅
`ClaudeMcpIntegrationTest` runs a real `ClaudeClient` against an in-process
`McpServer` over `Rpc::PipeTransport`, covering tool discovery
(`ListsToolsFromMcpServerIntoToolsManager`), echo call-through
(`ClaudeCallsMcpEchoTool`), and a numeric calculator round-trip
(`ClaudeCallsMcpCalculatorTool`). Verified against `claude-sonnet-4-6` on
2026-04-11.

**Total**: 279 unit tests in the full suite, 43 of which are MCP-specific (20
`McpTypesTest` + 22 `McpLoopbackTest` + 1 `McpHttpServerTest`, post-refactor
rewrite moved the sampling loopback trio from `BaseSamplingProvider` subclass
mocks to a `FakeSamplingClient : BaseClient` stub driven through
`McpClient::setSamplingClient`) plus the 18 `ToolResultTest` cases, 31
`OpenAIResponsesMessage` cases (3 new: image/text/audio tool-result block
rendering), and 40 `GoogleMessage` cases (3 new:
image/audio/text-only tool-result parts). Integration tests gated on API
keys: 3 Claude+MCP (`CLAUDE_API_KEY`), 1 OpenAI Responses image-tool
(`OPENAI_API_KEY`), and 1 Google Gemini image-tool (`GOOGLE_API_KEY`).

*Last reviewed: 2026-04-12 against MCP specification 2025-11-25.*
