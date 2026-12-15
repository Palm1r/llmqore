# LLMQore

[![Build and Test](https://github.com/Palm1r/llmqore/actions/workflows/build_and_test.yml/badge.svg?branch=main)](https://github.com/Palm1r/llmqore/actions/workflows/build_and_test.yml)
[![GitHub Tag](https://img.shields.io/github/v/tag/Palm1r/llmqore)](https://github.com/Palm1r/llmqore/tags)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)](#requirements)
[![Qt 5.15](https://img.shields.io/badge/Qt-5.15-41CD52?logo=qt)](#requirements)
[![Qt 6.5+](https://img.shields.io/badge/Qt-6.5%2B-41CD52?logo=qt)](#requirements)
[![MIT License](https://img.shields.io/github/license/Palm1r/llmqore)](LICENSE)

A C++ library for adding LLM providers, MCP tools and servers, or ACP agents to Qt applications.
It uses Qt signals for streaming, `QFuture` for asynchronous results, and `QObject` ownership.
The library does not require a GUI.

Use Claude, OpenAI Chat Completions or Responses, Google AI, Mistral, Ollama or llama.cpp.
See [provider support](docs/llm-clients.md#supported-providers) for tool calling, image
input and reasoning support.

## Start here

| I want to… | Start with |
|---|---|
| Call a cloud or local model from a Qt app | [Install and make the first request](#install-and-make-the-first-request) |
| Let a model call my C++ functions | [Register a tool](docs/quick-start.md#4-let-the-model-call-your-code) |
| Connect to an MCP server or expose my app's tools | [Use external tools](docs/quick-start.md#5-borrow-someone-elses-tools) or [serve your own](docs/quick-start.md#6-offer-your-tools-to-someone-else) |
| Embed an agent such as Claude Code or Codex | [ACP host](docs/acp/architecture.md) and [authentication](docs/acp/authentication.md) |
| Connect or aggregate MCP servers without writing C++ | [Download MCP Bridge](#mcp-bridge) |
| Upgrade an application from 0.8 | [Migrate to 0.9](docs/migration-0.9.md) and rebuild the application |

## Install and make the first request

Add LLMQore to an existing CMake project after `add_executable()`. Replace `YourApp`
with the name of your target.

```cmake
include(FetchContent)
FetchContent_Declare(
    LLMQore
    GIT_REPOSITORY https://github.com/Palm1r/llmqore.git
    GIT_TAG v0.9.0
)
FetchContent_MakeAvailable(LLMQore)
target_compile_features(YourApp PRIVATE cxx_std_20)
target_link_libraries(YourApp PRIVATE LLMQore::LLMQore)
```

Start Ollama locally and run `ollama pull llama3.2` if you need the model. This
`main.cpp` streams the answer to standard output.

```cpp
#include <LLMQore/OllamaClient.hpp>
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

The [Quick Start](docs/quick-start.md) includes a complete CMake project for a cloud
provider. For a system installation, see [Integration](docs/integration.md#installed).

## Requirements

- C++20 and CMake 3.21+
- Qt 5.15 or Qt 6.5+, with Core, Network and Concurrent
- The Qt Quick demo requires Qt 6

[CI](.github/workflows/build_and_test.yml) builds code changes with Qt 6.12.1 on Linux,
Windows and macOS, and with Qt 5.15.2 on Linux. Unit tests run on Linux. The extended
matrix also builds Qt 6.8.3 and 6.10.2.

## MCP Bridge

`mcp-bridge` connects to several upstream MCP servers and exposes their tools through
one HTTP/SSE endpoint or one stdio server. You can mix upstream transports.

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

[`example-chat`](example/Main.qml) is a Qt Quick application demonstrating LLM chat,
MCP servers and an ACP agent. Build with `-DLLMQORE_BUILD_EXAMPLES=ON`.

## Documentation

- [LLM clients](docs/llm-clients.md) · [Conversation history](docs/quick-start.md#3-hold-a-conversation) · [Tool calling](docs/quick-start.md#4-let-the-model-call-your-code)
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
