# LLMQore

[![Build and Test](https://github.com/Palm1r/llmqore/actions/workflows/build_and_test.yml/badge.svg?branch=main)](https://github.com/Palm1r/llmqore/actions/workflows/build_and_test.yml)
[![GitHub Tag](https://img.shields.io/github/v/tag/Palm1r/llmqore)](https://github.com/Palm1r/llmqore/tags)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)](#installation)
[![Qt 5.15](https://img.shields.io/badge/Qt-5.15-41CD52?logo=qt)](#installation)
[![Qt 6.5+](https://img.shields.io/badge/Qt-6.5%2B-41CD52?logo=qt)](#installation)
[![MIT License](https://img.shields.io/github/license/Palm1r/llmqore)](LICENSE)

LLMQore is a Qt/C++ library for cloud and local language models, MCP clients
and servers, and ACP coding agents. It also includes **MCP Bridge**, a standalone
command-line tool that combines MCP servers and translates between HTTP and
stdio. You can use each part independently.

**[See the Qt Quick demo](#example-application)** · [Compare providers](#supported-providers) · [Install](#installation) · [Quick Start](docs/quick-start.md)

<p align="center">
  <a href="#example-application"><img width="720" src="docs/images/example-chat.png" alt="Qt Quick demo showing the calculator tool working out how many frames an animation needs" /></a>
</p>

## What it does

- **[LLM REST API](#llm-rest-api)** — Stream replies into a chat panel, send
  images, track token usage and cancel requests.
- **[Tool calling](#tool-calling)** — Let a model call your C++ functions to
  search a document or query a database. Ask for approval before a tool runs.
- **[MCP client and server](#mcp)** — Call tools in other apps or share your
  own tools, resources and prompts through the Model Context Protocol.
- **[MCP Bridge](#mcp-bridge)** — Combine tools from several servers behind one
  endpoint. HTTP-only clients can use local command-line servers (stdio), and
  stdio-only clients can reach HTTP servers.
- **[ACP host](#acp-host)** — Connect your editor to Claude Code, Codex or
  another coding agent through the Agent Client Protocol. Show tool calls,
  handle permissions and share unsaved edits.

## Designed for Qt applications

Use LLMQore with **Qt Widgets**, **Qt Quick** or in a **headless service**.
The library needs only Qt Core, Network and Concurrent.

Stream replies through Qt signals or get the complete answer as a `QFuture`.
Clients follow Qt's `QObject` ownership and [threading rules](docs/threading.md).
Switch providers without changing your UI or losing the [conversation](#conversation).
For offline tests, [supply your own HTTP transport](docs/architecture/networking.md#httptransport).

## Supported providers

| Provider | Client class | Streaming | Tools | Images in | Reasoning parsed | Reasoning replayed |
|---|---|---|---|---|---|---|
| Anthropic Claude | `ClaudeClient` | ✓ | ✓ | ✓ | ✓ | ✓ signature |
| OpenAI (Chat Completions) | `OpenAIClient` | ✓ | ✓ | ✓ | ✓ | ✓ when received |
| OpenAI (Responses API) | `OpenAIResponsesClient` | ✓ | ✓ | ✓ | ✓ | opt-in |
| Google AI | `GoogleAIClient` | ✓ | ✓ | ✓ | ✓ | ✓ thought signature |
| Ollama | `OllamaClient` | ✓ | ✓ | ✓ | ✓ | ✓ |
| Mistral | `OpenAIClient` + `mistralProfile()` | ✓ | ✓ | ✓ | ✓ | ✓ when received |
| llama.cpp | `LlamaCppClient` | ✓ | ✓ | ✓ | ✓ | ✓ when received |
| DeepSeek **(deprecated)** | `OpenAIClient` | — | — | — | — | — |
| Qwen (DashScope) **(deprecated)** | `OpenAIClient` | — | — | — | — | — |

**Reasoning parsed** means your app receives the model's thinking blocks through Qt signals.
**Reasoning replayed** means the client sends them back on the next turn.
For OpenAI Responses, [replay is opt-in](docs/llm-clients.md#thinking).

Alongside chat, Ollama, Mistral and llama.cpp support
[fill-in-the-middle (FIM)](docs/llm-clients.md#non-default-endpoints) with compatible models.
The model uses the code on both sides of the cursor to suggest a completion.

DeepSeek and Qwen (DashScope) may still work with `OpenAIClient`. We do not run integration
tests against either service, so feature support is unverified (—).

[List available models](docs/llm-clients.md#models) · [Try a local model without an API key](#first-request-with-ollama)

## Installation

You'll need a C++20 compiler, Git, CMake 3.21 or newer, and Qt 5.15 or Qt 6.5+
with Core, Network and Concurrent.

**Already have a Qt project?** [Add LLMQore to your project](docs/integration.md)
with FetchContent, [Conan 2 or vcpkg](docs/integration.md#package-managers),
or [upgrade from 0.8](docs/migration-0.9.md).

**Starting from scratch?** Create an empty folder and save the file below as
`CMakeLists.txt`. CMake downloads LLMQore v0.9.0 from GitHub. Choose a
`main.cpp` below to [chat with a model](#first-request-with-ollama) or
[start an agent session](#acp-host).

<details>
<summary>Copy into CMakeLists.txt</summary>

```cmake
cmake_minimum_required(VERSION 3.21)
project(hello-llm LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(
    LLMQore
    GIT_REPOSITORY https://github.com/Palm1r/llmqore.git
    GIT_TAG v0.9.0
)
FetchContent_MakeAvailable(LLMQore)

add_executable(hello-llm main.cpp)
target_compile_features(hello-llm PRIVATE cxx_std_20)
target_link_libraries(hello-llm PRIVATE LLMQore::LLMQore)
```

</details>

## LLM REST API

All provider clients use the same Qt signals. Use `chunkReceived` to append
new text, `accumulatedReceived` to replace the answer so far, or
[`askOnce()`](docs/quick-start.md#2-stream-an-answer) to get the full reply as a
future. Pass the request ID from `ask()` to `cancelRequest()` to stop a reply.

### First request with Ollama

This example asks “What is Qt?” and prints the reply as it arrives. It runs
locally without an API key.

Start [Ollama](https://ollama.com/) and run `ollama pull llama3.2` to download
the model. If you prefer a cloud model, you can [use Claude](#switch-to-claude)
with the same program and skip installing Ollama.

Save the program below as `main.cpp` next to `CMakeLists.txt`.

<details>
<summary>Copy the complete program into main.cpp</summary>

```cpp
#include <LLMQore/Clients>
#include <QCoreApplication>
#include <QTextStream>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    LLMQore::OllamaClient client("http://127.0.0.1:11434", {}, "llama3.2");

    QObject::connect(&client, &LLMQore::BaseClient::chunkReceived, &app,
                     [](const LLMQore::RequestID &, const QString &chunk) {
        QTextStream(stdout) << chunk << Qt::flush;
    });
    QObject::connect(&client, &LLMQore::BaseClient::requestCompleted, &app, [] {
        QTextStream(stdout) << '\n';
        QCoreApplication::quit();
    });
    QObject::connect(&client, &LLMQore::BaseClient::requestFailed, &app,
                     [](const LLMQore::RequestID &, const QString &error) {
        QTextStream(stderr) << error << Qt::endl;
        QCoreApplication::exit(1);
    });

    client.ask("What is Qt?");
    return app.exec();
}
```

</details>

### Build and run

Open `CMakeLists.txt` in Qt Creator, select your Qt kit and click **Run**.
You can also build and run the program from the project folder in a terminal.

```bash
cmake -S . -B build
cmake --build build
./build/hello-llm
```

With Visual Studio, run `build\Debug\hello-llm.exe` after building.
If CMake can't find Qt, add `-DCMAKE_PREFIX_PATH=/path/to/your/Qt/kit` to the
first command, using the path to your Qt installation.

<details>
<summary>Build with a local checkout of LLMQore</summary>

To try changes before a release, replace the first command with the one below.
Point it to the folder that contains LLMQore's top-level `CMakeLists.txt`.

```bash
cmake -S . -B build -DFETCHCONTENT_SOURCE_DIR_LLMQORE=/path/to/llmqore
```

</details>

### Switch to Claude

Start with the [Ollama example](#first-request-with-ollama). In your terminal
or Qt Creator's run settings, set `CLAUDE_API_KEY` to your Anthropic API key
and `CLAUDE_MODEL` to a model ID available to your account.

Replace the line containing `OllamaClient` in `main.cpp` with the following
lines, then rebuild and run.

```cpp
LLMQore::ClaudeClient client("https://api.anthropic.com",
                             qEnvironmentVariable("CLAUDE_API_KEY"),
                             qEnvironmentVariable("CLAUDE_MODEL"));
```

The question and the code that displays the reply stay the same. The
[Quick Start](docs/quick-start.md) includes the complete Claude example.

### Conversation

With either client, replace `client.ask("What is Qt?");` with a conversation.
The client translates the same history into each provider's request format.

```cpp
LLMQore::Conversation conversation;
conversation.setSystem("Summarize the following notes in one sentence.");
conversation.addUser("The design is ready. Testing starts Monday. We ship on Friday.");
client.ask(conversation);
```

To [continue the conversation](docs/quick-start.md#3-hold-a-conversation), keep
`CompletionInfo::conversation` from the `requestFinalized` signal. It includes
the reply and any tool calls. A turn can also combine text and an image.

```cpp
conversation.addUser({
    LLMQore::TextContent{"What does this chart show?"},
    LLMQore::ImageContent::fromBytes(png, "image/png")});
```

### Tool calling

Register a C++ function as a tool. For example, the
[Quick Start](docs/quick-start.md#4-let-the-model-call-your-code) defines a
`GetWeatherTool` that returns sample data.

```cpp
client.tools()->addTool(new GetWeatherTool(&client));
client.ask("What's the weather in Berlin?");
```

LLMQore runs the tool, sends the result back to the model and continues the
reply. Follow each call through `toolStarted` and `toolResultReady`. Use
[`setExecutionGate()`](docs/llm-clients.md#gating-tool-execution) to ask for
approval. The default limit is ten tool rounds per request.

## MCP

Use the **Model Context Protocol** to connect your app to an existing server
or turn your app into a server. Both sides support stdio and Streamable HTTP.
The client also supports legacy HTTP+SSE.

### Using external tools

An MCP client discovers a server's tools and makes them available to the model
alongside your C++ tools. For example, if a documentation server is running on
port 8080, include `<LLMQore/Tools>` and connect to it before the first request.

```cpp
client.tools()->addMcpServer({
    .name = "docs",
    .url = QUrl("http://127.0.0.1:8080/mcp")});
```

Discovery is asynchronous. Wait for `mcpToolsSynced` before asking a question
that needs those tools. You can also start a server over stdio or import a
Claude Desktop `mcpServers` configuration with `loadMcpServers()`.

### Serving your own tools

To build the other side of that connection, include `<LLMQore/Mcp>` and
`<LLMQore/Tools>`. An app that already has a document search tool can share
its registry with an HTTP server on `http://127.0.0.1:8080/mcp`.

```cpp
LLMQore::Mcp::McpHttpServerTransport transport({.port = 8080, .path = "/mcp"});
LLMQore::Mcp::McpServer server(&transport, {});
server.setToolRegistry(client.tools());
server.start();
```

Keep the transport, server and registry alive while the Qt event loop runs.
Clients receive a notification when the tool list changes. For a standalone
server, use a separate `ToolRegistry` without a model client.

MCP also supports resources and templates, prompts, completions, sampling,
elicitation and client roots.

[Connect to a server](docs/quick-start.md#5-borrow-someone-elses-tools) · [Publish tools](docs/quick-start.md#6-offer-your-tools-to-someone-else) · [Protocol coverage](docs/mcp/mcp_protocol_coverage.md)

### MCP Bridge

![MCP Bridge gives a client one list of tools from local stdio servers and HTTP servers. The client connects over HTTP or stdio.](docs/images/mcp-bridge.svg)

Download [MCP Bridge](https://github.com/Palm1r/llmqore/releases) with the Qt runtime
included. List your servers in [`bridge.json`](docs/mcp-bridge.md#configuration).
Your client sees their tools as one list.

**If your client only accepts a URL**, run the bridge yourself. It launches
local servers over standard input and output (stdio) and exposes their tools
at `http://127.0.0.1:8808/mcp` by default.

```bash
mcp-bridge bridge.json
```

**If your client can only launch a local command**, configure it to start
the bridge over stdio. The bridge connects to the HTTP servers in your config.

```bash
mcp-bridge --stdio bridge.json
```

The badges show downloads per platform across all releases.

[![mcp-bridge downloads for Windows](https://img.shields.io/github/downloads/Palm1r/llmqore/mcp-bridge-windows-x86_64.zip?label=Windows&displayAssetName=false)](https://github.com/Palm1r/llmqore/releases)
[![mcp-bridge downloads for Linux](https://img.shields.io/github/downloads/Palm1r/llmqore/mcp-bridge-linux-x86_64.tar.gz?label=Linux&displayAssetName=false)](https://github.com/Palm1r/llmqore/releases)
[![mcp-bridge downloads for macOS](https://img.shields.io/github/downloads/Palm1r/llmqore/mcp-bridge-macos-universal.tar.gz?label=macOS&displayAssetName=false)](https://github.com/Palm1r/llmqore/releases)

## ACP host

The **Agent Client Protocol** lets a Qt editor host a coding agent such as
Claude Code or Codex. The agent runs as a separate process over stdio. It
chooses the model and runs its tools. Your editor sends prompts, displays
streaming replies and tool activity, and handles permission requests.

![An editor sends a prompt to a coding agent over ACP. The agent streams updates and can request permission to use a tool. The editor sends back the user's decision.](docs/images/acp-session.svg)

For example, an agent can ask to read a file that has unsaved edits. Your
file system provider can return the text from the open editor buffer.
You can also supply a terminal provider and ask the user to approve actions
through a permission provider.

### Start an agent session

Use the [CMake project above](#installation) and save [agents.json](example/agents.json)
in the program's working directory. The sample registry uses `npx` to launch
the Claude Code or Codex adapter. [Sign in to the agent](docs/acp/authentication.md)
before running the example.

When you [build and run](#build-and-run) this program, it opens a session in
the current directory and prints the reply as it arrives. Change `"claude"`
to `"codex"` to switch agents.

<details>
<summary>Copy the ACP example into main.cpp</summary>

```cpp
#include <LLMQore/Acp>
#include <LLMQore/FutureUtils.hpp>
#include <QCoreApplication>
#include <QDir>
#include <QTextStream>

int main(int argc, char *argv[])
{
    using namespace LLMQore::Acp;
    QCoreApplication app(argc, argv);
    AcpAgentRegistry registry;
    if (!registry.loadFromFile("agents.json")) {
        QTextStream(stderr) << "Cannot load agents.json" << Qt::endl;
        return 1;
    }

    const auto config = registry.config("claude", QDir::currentPath());
    if (!config) {
        QTextStream(stderr) << "Agent not found in agents.json" << Qt::endl;
        return 1;
    }

    AcpClient agent(config->createTransport(&app));
    QObject::connect(&agent, &AcpClient::agentMessageChunk, &app,
                     [](const QString &, const ContentBlock &chunk) {
        QTextStream(stdout) << chunk.text << Qt::flush;
    });

    LLMQore::compat(agent.connectAndInitialize())
        .then(&agent, [&agent](const InitializeResult &) {
            return agent.newSession({.cwd = QDir::currentPath()});
        })
        .unwrap()
        .then(&agent, [&agent](const NewSessionResult &session) {
            const auto question = ContentBlock::makeText("How can I test a Qt signal?");
            return agent.prompt(session.sessionId, {question});
        })
        .unwrap()
        .then(&app, [](const PromptResult &) {
            QTextStream(stdout) << '\n';
            QCoreApplication::quit();
        })
        .onFailed(&app, [](const std::exception &error) {
            QTextStream(stderr) << error.what() << Qt::endl;
            QCoreApplication::exit(1);
        });

    const int result = app.exec();
    agent.shutdown();
    return result;
}
```

</details>

To integrate the agent into an editor, register your
[host providers](docs/acp/architecture/client-capabilities.md) before
`connectAndInitialize()`. You can pass MCP servers to the agent in
`NewSessionParams::mcpServers` when you open a session.

Keep the session ID for follow-up prompts. Use `toolCallStarted` and
`toolCallUpdated` to show progress and `cancel(sessionId)` to stop a turn.

[Session lifecycle](docs/acp/architecture/connection-and-session.md) · [Streaming and callbacks](docs/acp/architecture/prompt-turn.md) · [Qt Quick controller](example/AcpChatController.cpp)

## Example application

The [Qt Quick demo](example/Main.qml) lets you switch models, inspect tool
calls, connect to MCP servers and chat with an ACP agent in one window.

![The demo's tool drawer lists Calculator, Date & Time and System Info alongside a sample conversation.](docs/images/example-tools.png)

To build `example-chat` from a checkout, use Qt 6 with Qt Quick and run
these commands from the repository root.

```bash
cmake -S . -B build -DQT_VERSION_MAJOR=6 -DLLMQORE_BUILD_EXAMPLES=ON -DLLMQORE_BUILD_TESTS=OFF
cmake --build build --target example-chat
```

Run `example-chat` in Qt Creator or look under `build/example` for the
executable. To try a local model, select [Ollama](#first-request-with-ollama)
and choose a model you've downloaded.

## Documentation

- [LLM clients](docs/llm-clients.md) · [Quick Start](docs/quick-start.md) · [Migrating to 0.9](docs/migration-0.9.md)
- [MCP client and server](docs/mcp/architecture.md) · [MCP protocol coverage](docs/mcp/mcp_protocol_coverage.md)
- [ACP host](docs/acp/architecture.md) · [Authentication](docs/acp/authentication.md) · [Implementation notes](docs/acp/implementation-notes.md)
- [Integration](docs/integration.md) · [Threading](docs/threading.md) · [Architecture](docs/architecture.md)

## Support

- **Report Issues**: [open an issue](https://github.com/Palm1r/llmqore/issues) on GitHub
- **Contribute**: pull requests with bug fixes or new features are welcome
- **Spread the Word**: star the repository and share with fellow developers
- **Financial Support**:
   - Paypal: [paypal page](https://www.paypal.com/paypalme/palm1r)
   - Bitcoin (BTC): `bc1qndq7f0mpnlya48vk7kugvyqj5w89xrg4wzg68t`
   - Ethereum (ETH): `0xA5e8c37c94b24e25F9f1f292a01AF55F03099D8D`
   - Litecoin (LTC): `ltc1qlrxnk30s2pcjchzx4qrxvdjt5gzuervy5mv0vy`
   - USDT (TRC20): `THdZrE7d6epW6ry98GA3MLXRjha1DjKtUx`

## License

MIT — see [LICENSE](LICENSE).
