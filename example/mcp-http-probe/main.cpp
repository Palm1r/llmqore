// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QStringList>
#include <QTimer>
#include <QtDebug>

#include <LLMQore/Mcp>

using namespace LLMQore;
using namespace LLMQore::Mcp;

namespace {

McpClient *g_client = nullptr;
int g_exitCode = 0;

void finish(int code)
{
    g_exitCode = code;
    if (g_client)
        g_client->shutdown();
    QTimer::singleShot(0, qApp, &QCoreApplication::quit);
}

void die(const QString &msg, int code = 1)
{
    qCritical().noquote() << msg;
    finish(code);
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("mcp-http-probe");

    QCommandLineParser parser;
    parser.setApplicationDescription("Smoke-test LLMQore's MCP HTTP client transports.");
    parser.addHelpOption();
    QCommandLineOption specOpt(
        "spec",
        "MCP spec revision to speak. Supported: 2024-11-05, 2025-03-26, "
        "2025-06-18, 2025-11-25 (default, 'latest' alias).",
        "date",
        "2025-11-25");
    parser.addOption(specOpt);
    parser.addPositionalArgument("url", "MCP server URL");
    parser.addPositionalArgument("tool", "Optional tool name to call", "[tool]");
    parser.addPositionalArgument(
        "args",
        "Optional JSON object of tool arguments, or a path to a file containing it",
        "[args]");
    parser.process(app);

    const QStringList positional = parser.positionalArguments();
    if (positional.isEmpty())
        parser.showHelp(1);
    if (positional.size() > 3) {
        qCritical().noquote() << "Too many positional arguments.";
        return 1;
    }

    const QString specStr = parser.value(specOpt);
    static const QStringList knownSpecs{
        "2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25", "latest"};
    if (!knownSpecs.contains(specStr)) {
        qCritical().noquote() << "Unknown --spec value:" << specStr
                              << "\nSupported:" << knownSpecs.join(", ");
        return 1;
    }
    HttpTransportConfig cfg;
    cfg.endpoint = QUrl(positional.first());
    cfg.spec = Mcp::parseHttpSpec(specStr);

    const QString toolToCall = positional.size() > 1 ? positional.at(1) : QString();
    const QString argsArg =
        (positional.size() > 2 ? positional.at(2) : QStringLiteral("{}")).trimmed();
    QByteArray argsBytes;
    if (argsArg.startsWith('{') || argsArg.startsWith('[')) {
        argsBytes = argsArg.toUtf8();
    } else {
        const QFileInfo argsFile(argsArg);
        if (!argsFile.isFile()) {
            qCritical().noquote() << "Invalid tool arguments:" << argsArg
                                  << "is neither a JSON object nor an existing file";
            return 1;
        }
        QFile file(argsFile.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly)) {
            qCritical().noquote() << "Cannot open tool arguments file:"
                                  << argsFile.absoluteFilePath()
                                  << file.errorString();
            return 1;
        }
        argsBytes = file.readAll();
    }
    QJsonParseError argsError;
    const QJsonDocument argsDoc = QJsonDocument::fromJson(argsBytes, &argsError);
    if (argsError.error != QJsonParseError::NoError || !argsDoc.isObject()) {
        qCritical().noquote()
            << "Invalid tool arguments:" << QString::fromUtf8(argsBytes)
            << (argsError.error != QJsonParseError::NoError
                    ? argsError.errorString()
                    : QStringLiteral("expected a JSON object"));
        return 1;
    }
    const QJsonObject toolArgs = argsDoc.object();

    qInfo().noquote() << "Endpoint:" << cfg.endpoint.toString();
    qInfo().noquote() << "Spec:   " << specStr;

    Rpc::Transport *transport = makeHttpTransport(cfg, nullptr, &app);
    auto *client = new McpClient(transport, Implementation{"mcp-http-probe", "0.1.0"}, &app);
    g_client = client;

    QObject::connect(client, &McpClient::errorOccurred, &app, [](const QString &err) {
        die(QString("client error: %1").arg(err), 2);
    });
    QObject::connect(transport, &Rpc::Transport::errorOccurred, &app, [](const QString &err) {
        qWarning().noquote() << "transport error:" << err;
    });

    QTimer::singleShot(20000, &app, []() { die("timeout (20s)", 3); });

    auto initFuture = client->connectAndInitialize(std::chrono::seconds(10));
    auto *initWatcher = new QFutureWatcher<InitializeResult>(&app);
    QObject::connect(initWatcher, &QFutureWatcher<InitializeResult>::finished, &app, [=, &app]() {
        try {
            const InitializeResult result = initWatcher->result();
            qInfo().noquote() << "=== initialize ok ===";
            qInfo().noquote() << "  server:  " << result.serverInfo.name
                              << result.serverInfo.version;
            qInfo().noquote() << "  version: " << result.protocolVersion;
            if (result.capabilities.tools)
                qInfo().noquote() << "  tools.listChanged:"
                                  << result.capabilities.tools->listChanged;
            if (result.capabilities.resources)
                qInfo().noquote() << "  resources.subscribe:"
                                  << result.capabilities.resources->subscribe;
        } catch (const std::exception &e) {
            die(QString("initialize failed: %1").arg(e.what()));
            return;
        }
        initWatcher->deleteLater();

        auto listFuture = client->listTools();
        auto *listWatcher = new QFutureWatcher<QList<ToolInfo>>(&app);
        QObject::connect(
            listWatcher, &QFutureWatcher<QList<ToolInfo>>::finished, &app, [=, &app]() {
                try {
                    const QList<ToolInfo> tools = listWatcher->result();
                    qInfo().noquote() << "=== tools/list ok ===";
                    for (const ToolInfo &t : tools) {
                        qInfo().noquote()
                            << "  -" << t.name << ":" << t.description.left(70);
                    }
                } catch (const std::exception &e) {
                    die(QString("tools/list failed: %1").arg(e.what()));
                    return;
                }
                listWatcher->deleteLater();

                if (toolToCall.isEmpty()) {
                    finish(0);
                    return;
                }

                qInfo().noquote() << QString("=== calling %1 ===").arg(toolToCall);
                qInfo().noquote() << "  arguments:"
                                  << QString::fromUtf8(
                                         QJsonDocument(toolArgs).toJson(QJsonDocument::Compact));
                auto callFuture = client->callTool(toolToCall, toolArgs);
                auto *callWatcher = new QFutureWatcher<LLMQore::ToolResult>(&app);
                QObject::connect(
                    callWatcher,
                    &QFutureWatcher<LLMQore::ToolResult>::finished,
                    &app,
                    [=]() {
                        try {
                            const LLMQore::ToolResult r = callWatcher->result();
                            qInfo().noquote()
                                << "  isError:" << r.isError
                                << "content blocks:" << r.content.size();
                            qInfo().noquote() << "  raw envelope:"
                                              << QString::fromUtf8(
                                                     QJsonDocument(r.toJson())
                                                         .toJson(QJsonDocument::Indented));
                            qInfo().noquote() << "  asText:" << r.asText();
                        } catch (const std::exception &e) {
                            die(QString("tool call failed: %1").arg(e.what()));
                            return;
                        }
                        callWatcher->deleteLater();
                        finish(0);
                    });
                callWatcher->setFuture(callFuture);
            });
        listWatcher->setFuture(listFuture);
    });
    initWatcher->setFuture(initFuture);

    app.exec();
    return g_exitCode;
}
