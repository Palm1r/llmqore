# Release notes for the next LLMQore release

## Reporting progress from a JSON-RPC request handler

In 0.9.0, `Rpc::JsonRpcSession::currentProgressToken()` returned the client's
progress token as text. It now returns an opaque handle unique to the active
request. The return type remains `QString`.

Capture the handle inside the request handler and pass it unchanged to
`session->sendProgress(handle, progress, total, message)`. The session restores
the client's original string or numeric token and ignores late updates after
the request ends.

If you build `notifications/progress` by hand, switch to `sendProgress()`.
The client cannot match a handle in `params.progressToken` to its original
token, and the MCP HTTP server may drop the notification. Applications that
already pass the return value directly to `sendProgress()` need no changes.
