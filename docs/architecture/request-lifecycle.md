# Request lifecycle

```mermaid
sequenceDiagram
    participant App as Host app
    participant CC as Provider<br/>(ClaudeClient, ...)
    participant BC as BaseClient
    participant HC as HttpTransport<br/>(HttpClient by default)
    participant HS as HttpStreamHandle<br/>(HttpStream by default)
    participant SSE as SSEParser
    participant MSG as BaseMessage<br/>(e.g. ClaudeMessage)
    participant TM as ToolsManager
    participant TLR as BaseClient loop
    participant BT as BaseTool<br/>(local or McpRemoteTool)

    App->>CC: sendMessage(payload)
    CC->>BC: createRequest()<br/>→ RequestID
    CC->>BC: sendRequest(id, url, payload, Streaming)
    BC->>BC: storeRequestContext(id, url, payload)
    BC->>HC: openStream(request, "POST", body)
    HC->>HS: HttpStreamHandle *
    Note right of HS: signals: headersReceived,<br/>chunkReceived, finished,<br/>errorOccurred

    HS-->>BC: headersReceived
    alt status in 2xx
        BC->>BC: errorMode = false
    else status 4xx/5xx
        BC->>BC: errorMode = true<br/>(capture body)
    end

    loop chunks arrive
        HS-->>BC: chunkReceived(bytes)
        alt errorMode
            BC->>BC: append to errorBody
        else normal
            BC->>BC: processData(id, bytes)
            BC->>SSE: append(bytes)
            SSE-->>BC: QList<SSEEvent>
            loop each event
                BC->>CC: processSseEvent(id, event, json)
                CC->>MSG: handleEvent (provider-specific)
                alt text_delta
                    CC->>BC: addChunk(id, text)
                    BC-->>App: emit chunkReceived(id, text)
                else tool_use delta
                    MSG->>MSG: accumulate ToolUseContent
                else thinking_delta
                    MSG->>MSG: accumulate ThinkingContent
                end
            end
        end
    end

    HS-->>BC: finished
    BC->>BC: onStreamFinished(id, error?)

    alt transport / HTTP error
        BC->>BC: parseHttpError(response)
        BC->>BC: cleanupFullRequest
        BC->>BC: failRequest(id, error)
        BC-->>App: emit requestFailed(id, error)
    else message requires tool execution
        BC->>BC: executeToolsFromMessage(id)
        loop each ToolUseContent
            BC->>TM: executeToolCall(id, toolId, name, input)
            TM->>BT: executeAsync(input)
            BT-->>TM: QFuture<ToolResult>
        end
        TM-->>BC: toolExecutionComplete(id, QHash<String, ToolResult>)
        BC->>TLR: handleToolsCompleted(id, results)
        Note right of TLR: the client increments the<br/>round counter, checks maxRounds (= 10)
        TLR->>BC: buildReplayContinuation(id, results)
        BC->>CC: buildContinuationPayload(<br/>originalPayload, message, results)
        CC-->>TLR: new payload
        TLR->>BC: continueRequest(id, new payload)
        Note over BC: Loops back to openStream above<br/>for the continuation turn
    else stream finished cleanly
        BC->>MSG: stopReason() → captured in ActiveRequest
        BC->>CC: cleanupDerivedData(id)
        BC->>BC: completeRequest(id)
        BC-->>App: emit requestFinalized(id, CompletionInfo{fullText, model, stopReason})
        BC-->>App: emit requestCompleted(id, fullText)
    end
```

---

## Phases

1. **Setup.** The provider subclass constructs its message object, registers it, and hands off to `BaseClient`, which allocates a unique request ID and initiates the HTTP request. Callers observe progress by connecting to `BaseClient`'s signals before (or immediately after) invoking `sendMessage`.

2. **HTTP kickoff.** The base client chooses between a buffered one-shot request or a streaming connection depending on the requested mode. In streaming mode, the stream handle's signals are wired to internal handlers that look up the request context by ID.

3. **Header inspection.** A 2xx status means normal streaming proceeds. A 4xx or 5xx status switches the request into error mode, where incoming bytes are accumulated as an error body rather than being parsed as model output.

4. **Chunk loop.** In normal mode, each chunk of bytes is forwarded to the provider's stream parser, which pushes them through the appropriate framer (SSE or JSON-lines) to produce discrete events. Text deltas are re-emitted as `chunkReceived` / `accumulatedReceived` signals immediately. Tool-use and thinking deltas accumulate silently inside the message object.

5. **Stream end.** Three outcomes are possible: an error (transport or HTTP) triggers failure notification and cleanup; pending tool-use blocks trigger the tool execution phase; otherwise the request completes normally with the stop reason captured from the message.

6. **Tool execution.** `ToolsManager` queues all pending tool calls, runs them asynchronously, and collects their results. Each tool produces a `ToolResult` (or an [error result](tools.md#error-results)).

7. **Continuation.** After tool execution, the client increments the request's round counter and checks it against the limit (default 10). It builds the continuation body — the provider incorporates the assistant's response and the tool results into a new payload — and resends; the request re-enters the HTTP phase under the same request ID. On a missing body or an exceeded limit the request is aborted with a descriptive error. The tool ledger for the closing round is cleared before the loop is notified, so a model that reuses a tool-call id in the next round is executed again rather than deduplicated away.

8. **Final completion.** On clean completion, two signals fire in order: `requestFinalized` (carrying `CompletionInfo{fullText, model, stopReason}`), then `requestCompleted` (just `fullText`). The finalized-first order lets consumers resolving a `QPromise` on finalization run before any simple-text handler.

9. **Cancellation.** Aborting a request tears down the stream, cleans up derived data, and emits `requestFailed`. The destructor does the same for all pending requests.
