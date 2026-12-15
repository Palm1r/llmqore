# LLMQore

[![Build and Test](https://github.com/Palm1r/llmqore/actions/workflows/build_and_test.yml/badge.svg?branch=main)](https://github.com/Palm1r/llmqore/actions/workflows/build_and_test.yml)
[![GitHub Tag](https://img.shields.io/github/v/tag/Palm1r/llmqore)](https://github.com/Palm1r/llmqore/tags)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)](#installation)
[![Qt 5.15](https://img.shields.io/badge/Qt-5.15-41CD52?logo=qt)](#installation)
[![Qt 6.5+](https://img.shields.io/badge/Qt-6.5%2B-41CD52?logo=qt)](#installation)
[![MIT License](https://img.shields.io/github/license/Palm1r/llmqore)](LICENSE)

LLMQore is a C++ library for using language models in Qt apps and command-line tools.
You can offer users a choice of cloud and local models while keeping the same
chat interface. LLMQore handles each provider's API and delivers replies through
Qt signals.

## What you can build

- **A chat panel.** Keep the conversation history, show replies as
  they arrive and let the user stop a long answer.
- **Image analysis.** Send a chart or screenshot to a model that accepts images and
  ask it to explain what it sees.
- **An assistant for your app.** Let a model search the open document or look up a
  database record. You decide which actions need approval.
- **Shared tools.** Use the Model Context Protocol (MCP) to bring tools from other
  apps into yours or share your own. [MCP Bridge](#mcp-bridge) connects several servers.
- **A coding assistant in your editor.** Connect to Claude Code or Codex through the
  Agent Client Protocol (ACP). Your app controls access to files and the terminal.

## Supported providers

| Provider or local server | Example models | API |
|---|---|---|
| Anthropic | Claude Sonnet 4.6 | Messages |
| OpenAI | GPT-4.1 nano, GPT-5.4 | Chat Completions and Responses |
| Google AI | Gemini 3.1 Flash-Lite (preview) | Gemini API (generateContent) |
| Mistral AI | Mistral Small, Codestral | Chat Completions and Fill-in-the-Middle |
| Ollama (local) | Llama 3.2, Qwen 3.5 | Ollama Chat |
| llama.cpp (local) | The model you load | OpenAI-compatible Chat Completions |

Model availability depends on your account or local server. You can
[list available models](docs/llm-clients.md#models) or
[compare C++ clients and supported features](docs/llm-clients.md#supported-providers).
The hosted DeepSeek and Qwen (DashScope) integrations are deprecated.

**Want to try it without an API key?** Use the two files below to
[ask a local model your first question](#first-request-with-ollama).

## Installation

You'll need a C++20 compiler, Git, CMake 3.21 or newer, and Qt 5.15 or Qt 6.5+
with Core, Network and Concurrent.

**Already have a Qt project?** [Add LLMQore to your project](docs/integration.md)
or [upgrade from 0.8](docs/migration-0.9.md).

**Starting from scratch?** Create an empty folder and save the file below as
`CMakeLists.txt`. CMake downloads LLMQore v0.9.0 from GitHub. The first example
supplies the only other file you'll need, `main.cpp`.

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

## Examples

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

Start with the [two files above](#installation). Set `CLAUDE_API_KEY` to your
Anthropic API key and `CLAUDE_MODEL` to a model ID available to your account,
such as `claude-sonnet-4-6`. Set both as environment variables in your terminal
or Qt Creator's run settings.

Replace the line containing `OllamaClient` in `main.cpp` with the following
lines, then rebuild and run.

```cpp
LLMQore::ClaudeClient client("https://api.anthropic.com",
                             qEnvironmentVariable("CLAUDE_API_KEY"),
                             qEnvironmentVariable("CLAUDE_MODEL"));
```

The question and the code that displays the reply stay the same. The
[Quick Start](docs/quick-start.md) includes the complete Claude example.

### Summarize text

With either model, replace the `client.ask("What is Qt?");` line in `main.cpp`
to give the model instructions and a piece of text to summarize.

```cpp
LLMQore::Conversation conversation;
conversation.setSystem("Summarize the following notes in one sentence.");
conversation.addUser("The design is ready. Testing starts Monday. We ship on Friday.");
client.ask(conversation);
```

**More examples** · [Keep a conversation going](docs/quick-start.md#3-hold-a-conversation) · [Call a C++ function](docs/quick-start.md#4-let-the-model-call-your-code) · [Connect to an MCP server](docs/quick-start.md#5-borrow-someone-elses-tools)

## MCP Bridge

If your app can connect to only one MCP server, `mcp-bridge` lets it use tools
from several. The bridge can also connect an app that uses HTTP to a server
that uses standard input and output (stdio).

Download a [prebuilt binary](https://github.com/Palm1r/llmqore/releases) with the Qt
runtime included. Create `bridge.json` using the [configuration guide](docs/mcp-bridge.md#configuration)
and choose how clients connect.

```bash
mcp-bridge bridge.json
mcp-bridge --stdio bridge.json
```

The first command starts an HTTP endpoint. The second serves requests over stdio.
The badges show downloads per platform across all releases.

[![mcp-bridge downloads for Windows](https://img.shields.io/github/downloads/Palm1r/llmqore/mcp-bridge-windows-x86_64.zip?label=Windows&displayAssetName=false)](https://github.com/Palm1r/llmqore/releases)
[![mcp-bridge downloads for Linux](https://img.shields.io/github/downloads/Palm1r/llmqore/mcp-bridge-linux-x86_64.tar.gz?label=Linux&displayAssetName=false)](https://github.com/Palm1r/llmqore/releases)
[![mcp-bridge downloads for macOS](https://img.shields.io/github/downloads/Palm1r/llmqore/mcp-bridge-macos-universal.tar.gz?label=macOS&displayAssetName=false)](https://github.com/Palm1r/llmqore/releases)

## Example application

<img width="912" alt="example-chat" src="https://github.com/user-attachments/assets/2fb1ea83-1d2d-4016-9c87-56180dbf3301" />

[`example-chat`](example/Main.qml) shows how to switch models, use MCP tools and
work with a coding agent in one window. Build it with Qt 6, Qt Quick and
`-DLLMQORE_BUILD_EXAMPLES=ON`.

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
