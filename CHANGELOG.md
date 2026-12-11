# Changelog

While LLMQore is below 1.0, every minor release may break source and binary compatibility. The CMake package accepts only the same `major.minor` (`SameMinorVersion`), and the shared library's SOVERSION is `major.minor`, so an application built against 0.8 never loads 0.9 by accident. Patch releases within a minor stay compatible.

## 0.9.0 (unreleased)

### Breaking

Rebuild against 0.9 and follow [Migrating to 0.9](docs/migration-0.9.md). In short:

- `Mcp::McpHttpTransport` is now `Mcp::McpStreamableHttpTransport` (2025-03-26 and later) and `Mcp::McpSseHttpTransport` (2024-11-05); `Mcp::makeHttpTransport()` picks one from `HttpTransportConfig::spec`.
- `MistralClient` is gone; use `OpenAIClient` with `setProfile(mistralProfile())`.
- `McpClient::readResource()` and `BaseResourceProvider::readResource()` return `QList<ResourceContents>`: every entry of `contents`, where only the first one used to survive.
- Subclasses of `BaseClient` and `BaseMessage` move to a new extension surface: `processBufferedBody()`, `streamFraming()` / `processJsonLine()`, `errorAnnotations()`, `recordStopReason()`, `clearDerivedCaches()`.
- `Rpc::Transport` gains the virtual `abandon(requestId)`, and the layout of `HttpTransportConfig`, `HttpServerConfig`, `SSEParser`, `McpServer`, `BaseClient` and `BaseMessage` changed.
- `McpHttpServerTransport` refuses browser origins other than loopback ones by default; set `HttpServerConfig::allowedOrigins`, or `allowAnyOrigin` for development, to accept others.

### Changed

- `BaseClient::ask()` attaches the enabled tools from its `ToolsManager` when the registry is not empty; `ask(QString)` goes through a one-turn `Conversation`.
- Provider errors are parsed one way for every client, and an error inside a stream or a 2xx body fails the request.
- Text written before a tool call stays in the answer.
- A new `initialize` over Streamable HTTP starts a new session.
- `SSEEvent::id` carries over between events, as WHATWG specifies.
- `McpToolBinder` does not ask `tools/list` of a server without the tools capability.
- A request that times out sends `notifications/cancelled` (never for `initialize`).
- A `session/request_permission` updates the stored tool call as a `tool_call_update` does: `toolCallUpdated` is emitted, and the `AcpPermissionProvider` receives the merged call.

### Added

- Streamable HTTP: a listen stream for server-initiated messages, with `Last-Event-ID` resumption and the server's `retry`.
- Streamable HTTP: a POST stream that drops before its answer is resumed with `GET` and `Last-Event-ID`.
- Streamable HTTP: the client ends its session with `DELETE` on `stop()`, on a new `initialize` and on destruction.
- `McpHttpServerTransport` accepts `DELETE` and answers 404 for an ended session.
- Cancelling or timing out a request frees its HTTP connection (`Rpc::Transport::abandon`).
- `Rpc::Transport::sendFailed`, so a request whose message never left fails at once.
- `CallbackElicitationProvider`, `DirectoryRootsProvider`, `StaticResourceProvider`.
- `ProviderProfile` and a `*Profile()` function for every bundled client.
- `Acp::ContentBlockType`, `ToolCallStatus`, `ToolKind`, `ToolCallContentType`, `PlanEntryStatus`, `PlanEntryPriority`, `SessionConfigOptionType` and `ErrorCode` name ACP's values and its two error codes.
- `AcpClient::listSessions()`, `resumeSession()`, `closeSession()` and `deleteSession()` for ACP's `session/list`, `session/resume`, `session/close` and `session/delete`.
- `AcpClient::sessionRoots()` returns the root set of a session, its `cwd` plus `additionalDirectories`. `DefaultFileSystemProvider` and `TerminalManager` refuse paths and working directories outside it once `setSessionRootsLookup()` is set, and `Acp::isInsideSessionRoots()` makes the same check for other providers.

### Fixed

- `McpClient::listTools()`, `listResources()`, `listResourceTemplates()` and `listPrompts()` follow `nextCursor` and return the items of every page, so `McpToolBinder` registers all the tools of a server that paginates `tools/list` instead of the first page only. A listing fails with `Rpc::ProtocolError` when the server repeats a cursor or still has more pages after 1000.
- Protocol headers (`Accept`, `Content-Type`, `Mcp-Session-Id`, `MCP-Protocol-Version`, `Last-Event-ID`, `Cache-Control`) can no longer be overridden from `HttpTransportConfig::headers`; such entries are dropped with one warning.
- `McpHttpServerTransport` checks `Origin` with its default configuration, so a web page can no longer reach a local server through DNS rebinding, and it answers 400 to an unsupported `MCP-Protocol-Version`.
- `McpHttpServerTransport` names the allowed origin in `Access-Control-Allow-Origin` instead of sending `*` on every response.
- The 2024-11-05 transport survives a handler that stops, restarts or deletes it from inside one of its signals.
- Debug builds assert that a provider handed to `McpClient` or `McpServer` lives on its thread.
- `DefaultFileSystemProvider` answers `fs/read_text_file` for a file that does not exist with `-32002` (Resource not found), and `TerminalManager` answers every `terminal/*` call that names an unknown or released terminal the same way, instead of `-32602`. `terminal/kill` and `terminal/release` no longer succeed for such a terminal.
- `TerminalManager` cuts output over `outputByteLimit` at a UTF-8 character boundary, so `terminal/output` no longer starts with a replacement character.
- `Acp::SessionUpdate::toJson()` writes `tool_call`, `tool_call_update` and `plan` updates flat, as ACP sends them, instead of nesting the fields under `toolCall` or `plan`.
