# MCP exception hierarchy

RPC errors derive from `Rpc::JsonRpcException`, which inherits `QException`.
The future returned by `connectAndInitialize()` preserves the concrete RPC error.
For example, when a peer rejects `initialize`, callers can catch `Rpc::RemoteError`
from `result()` and inspect its code, message and data. The `errorOccurred` signal
reports the error text.

```mermaid
classDiagram
    class QException {
        <<Qt base>>
    }

    class JsonRpcException["Rpc::JsonRpcException"] {
        // error message
    }

    class TransportError["Rpc::TransportError"]
    class ProtocolError["Rpc::ProtocolError"]
    class TimeoutError["Rpc::TimeoutError"]
    class CancelledError["Rpc::CancelledError"]
    class RemoteError["Rpc::RemoteError"] {
        // numeric code + remote message + data payload
    }

    QException <|-- JsonRpcException
    JsonRpcException <|-- TransportError
    JsonRpcException <|-- ProtocolError
    JsonRpcException <|-- TimeoutError
    JsonRpcException <|-- CancelledError
    JsonRpcException <|-- RemoteError
```

## Meanings

| Exception | When |
|---|---|
| `Rpc::TransportError` | Transport not open, network down, subprocess died, SSE stream broke |
| `Rpc::ProtocolError` | Invalid JSON-RPC envelope, unknown method, invalid state |
| `Rpc::TimeoutError` | Request exceeded `sendRequest` timeout |
| `Rpc::CancelledError` | Peer sent `notifications/cancelled`, or `cancelRequest` called |
| `Rpc::RemoteError` | Peer replied with JSON-RPC `error` object. Carries numeric `code`, remote `message`, `data` payload. Typically the one to catch separately in user code |

`LLMQore::compat(future).onFailed(...)` selects an RPC handler using
`const Rpc::JsonRpcException &`. A handler accepting only `const Rpc::RemoteError &`
does not match there. Use the base reference in the handler or catch the concrete
exception when reading the future.

An exception that does not derive from `std::exception`, such as a thrown `QString`,
reaches a handler that accepts `const std::exception &`, but its content is lost:
`what()` returns a generic text such as "unknown exception".
