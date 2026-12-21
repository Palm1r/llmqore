# `McpHttpServerTransport`

Server-side HTTP transport. Speaks 2025-03-26 Streamable HTTP on a `QTcpServer`-based HTTP/1.1 parser — no dependency on `Qt6::HttpServer`.

## Behaviour

- **Loopback by default.** `HttpServerConfig::address` = `LocalHost`, `port = 0` (ephemeral). Read via `serverPort()`.
- **Single path, single session.** Fixed `config.path` (default `/mcp`); anything else → 404. Methods other than POST and DELETE → 405 with `Allow: POST, DELETE`. One random `Mcp-Session-Id` at a time, generated at construction; mismatched inbound session ids → 400.
- **Session termination.** `DELETE` carrying the current `Mcp-Session-Id` → 200: the session ends, its pending requests are dropped with their sockets, queued server messages are discarded, server requests the client has not answered fail through `sendFailed`, and a fresh id is generated for whoever initializes next. Any later request carrying an ended id → 404, as the spec requires. `DELETE` without an id → 400. `McpServer` is not told; the transport keeps listening.
- **Origin guard.** Every POST and DELETE to `config.path` is checked against its `Origin` before its headers and body are looked at; a refused one → 403 and never reaches the session. By default a request without `Origin` (a non-browser client) and one from a loopback origin (`http` or `https` on `localhost`, `127.0.0.0/8` or `[::1]`, any port) pass, whatever address the server is bound to; any other origin, `null` included, is refused, so a page that reaches the server through DNS rebinding gets nothing. A non-empty `HttpServerConfig::allowedOrigins` replaces that rule: `Origin` must then equal one of its entries exactly, and a request without one is refused. `HttpServerConfig::allowAnyOrigin` turns the check off, for development only.
- **CORS.** `Access-Control-Allow-Origin` is sent only on answers to a request whose `Origin` passed the check, naming that origin, with `Vary: Origin`; under `allowAnyOrigin` it is `*`. A request without `Origin` gets no CORS headers. There is no `OPTIONS` preflight support.
- **Protocol version.** A request carrying an `MCP-Protocol-Version` that is not one of `knownProtocolVersions()` → 400, an empty value included. A request without the header is accepted, as the spec asks a server to assume 2025-03-26. The header is not compared with the version `initialize` negotiated.
- **Request → response routing.** Tracks `requestId → QTcpSocket`. `JsonRpcSession` calls `send()` with matching response id → single `application/json` body on that socket, unless the response has already become an event stream.
- **One response per connection.** The server closes the connection after every response and says so with `Connection: close`, so a client does not send its next POST into a connection that is going away.
- **Server messages during a request.** The first server request or notification sent while a client request is open turns that request's response into a `text/event-stream`: the message goes out at once, more follow as they are sent, and the answer ends the stream. That is how `createElicitation()` and `createSamplingMessage()` reach the client in the middle of a `tools/call`. A request nobody sends messages for keeps its plain JSON answer.
- **Which response carries a message.** `notifications/progress` follows the exact JSON token, so `7` and `"7"` identify different streams. Progress is dropped once the call ends. A cancellation follows the server request it withdraws. Messages sent directly during dispatch, for example in `BaseTool::executeAsync()`, belong to that call. After an asynchronous step the transport uses the oldest open stream. If several calls are open at that point, any of them may be waiting for the answer.
- **Client gone.** A dropped call fails its outstanding server requests through `sendFailed`. For an asynchronous request with several possible owners, this happens when the client has dropped all of them. A call that ended normally still allows the client to answer.
- **Response timeout.** `HttpServerConfig::pendingResponseTimeoutMs` pauses for the calls that may be waiting for a server request. It restarts when the last such request is answered or withdrawn. Calls opened later keep their own deadlines, even when they reuse an earlier ID. An expired request gets HTTP 504, or a JSON-RPC error with code -32603 on an event stream.
- **Server messages while no request is open.** They are queued, up to `HttpServerConfig::maxQueuedServerMessages`, and delivered as a `text/event-stream` body with the next POST. Withdrawing an unsent request removes it from the queue. Queued requests never pause the timers of later calls. There is no long-lived `GET /mcp` push channel.

## Client replies

`McpStreamableHttpTransport` sends JSON-RPC responses with `QNetworkRequest::HighPriority`. The built-in `HttpClient` uses a separate connection pool for these requests so replies can reach the server even when every ordinary HTTP/1.1 connection is waiting for a tool result. An injected HTTP implementation needs to keep capacity for replies while streams are open.

## Smoke test

`tst_McpHttpServer.HandshakeAndToolCallOverHttp` — pairs `McpStreamableHttpTransport` (client) against `McpHttpServerTransport` (server) over TCP: handshake + `tools/list` + `tools/call` round-trip.
