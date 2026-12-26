// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <optional>
#include <tuple>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QMetaType>
#include <QString>
#include <QStringList>

#include <LLMQore/LLMQore_global.h>

namespace LLMQore::Acp {

inline constexpr int kAcpProtocolVersion = 1;

inline QStringList knownProtocolVersions()
{
    return {QString::number(kAcpProtocolVersion)};
}

namespace StopReason {
inline constexpr const char *EndTurn         = "end_turn";
inline constexpr const char *MaxTokens       = "max_tokens";
inline constexpr const char *MaxTurnRequests = "max_turn_requests";
inline constexpr const char *Refusal         = "refusal";
inline constexpr const char *Cancelled       = "cancelled";
} // namespace StopReason

namespace PermissionOptionKind {
inline constexpr const char *AllowOnce   = "allow_once";
inline constexpr const char *AllowAlways = "allow_always";
inline constexpr const char *RejectOnce  = "reject_once";
inline constexpr const char *RejectAlways = "reject_always";
} // namespace PermissionOptionKind

namespace ContentBlockType {
inline constexpr const char *Text         = "text";
inline constexpr const char *Image        = "image";
inline constexpr const char *Audio        = "audio";
inline constexpr const char *ResourceLink = "resource_link";
inline constexpr const char *Resource     = "resource";
} // namespace ContentBlockType

namespace ToolCallStatus {
inline constexpr const char *Pending    = "pending";
inline constexpr const char *InProgress = "in_progress";
inline constexpr const char *Completed  = "completed";
inline constexpr const char *Failed     = "failed";
} // namespace ToolCallStatus

namespace ToolKind {
inline constexpr const char *Read       = "read";
inline constexpr const char *Edit       = "edit";
inline constexpr const char *Delete     = "delete";
inline constexpr const char *Move       = "move";
inline constexpr const char *Search     = "search";
inline constexpr const char *Execute    = "execute";
inline constexpr const char *Think      = "think";
inline constexpr const char *Fetch      = "fetch";
inline constexpr const char *SwitchMode = "switch_mode";
inline constexpr const char *Other      = "other";
} // namespace ToolKind

namespace ToolCallContentType {
inline constexpr const char *Content  = "content";
inline constexpr const char *Diff     = "diff";
inline constexpr const char *Terminal = "terminal";
} // namespace ToolCallContentType

namespace PlanEntryStatus {
inline constexpr const char *Pending    = "pending";
inline constexpr const char *InProgress = "in_progress";
inline constexpr const char *Completed  = "completed";
} // namespace PlanEntryStatus

namespace PlanEntryPriority {
inline constexpr const char *High   = "high";
inline constexpr const char *Medium = "medium";
inline constexpr const char *Low    = "low";
} // namespace PlanEntryPriority

namespace SessionConfigOptionType {
inline constexpr const char *Select  = "select";
inline constexpr const char *Boolean = "boolean";
} // namespace SessionConfigOptionType

namespace ElicitationMode {
inline constexpr const char *Form = "form";
inline constexpr const char *Url  = "url";
} // namespace ElicitationMode

namespace ElicitationAction {
inline constexpr const char *Accept  = "accept";
inline constexpr const char *Decline = "decline";
inline constexpr const char *Cancel  = "cancel";
} // namespace ElicitationAction

namespace ErrorCode {
inline constexpr int AuthRequired     = -32000;
inline constexpr int ResourceNotFound = -32002;
} // namespace ErrorCode

namespace Method {
inline constexpr const char *Initialize          = "initialize";
inline constexpr const char *Authenticate        = "authenticate";
inline constexpr const char *NewSession          = "session/new";
inline constexpr const char *LoadSession         = "session/load";
inline constexpr const char *ListSessions        = "session/list";
inline constexpr const char *DeleteSession       = "session/delete";
inline constexpr const char *ResumeSession       = "session/resume";
inline constexpr const char *CloseSession        = "session/close";
inline constexpr const char *Prompt              = "session/prompt";
inline constexpr const char *Cancel              = "session/cancel";
inline constexpr const char *SetMode             = "session/set_mode";
inline constexpr const char *SetConfigOption     = "session/set_config_option";
// agent -> client
inline constexpr const char *SessionUpdate       = "session/update";
inline constexpr const char *RequestPermission   = "session/request_permission";
inline constexpr const char *FsReadTextFile      = "fs/read_text_file";
inline constexpr const char *FsWriteTextFile     = "fs/write_text_file";
inline constexpr const char *TerminalCreate      = "terminal/create";
inline constexpr const char *TerminalOutput      = "terminal/output";
inline constexpr const char *TerminalWaitForExit = "terminal/wait_for_exit";
inline constexpr const char *TerminalKill        = "terminal/kill";
inline constexpr const char *TerminalRelease     = "terminal/release";
inline constexpr const char *ElicitationCreate   = "elicitation/create";
inline constexpr const char *ElicitationComplete = "elicitation/complete";
} // namespace Method

struct LLMQORE_EXPORT EnvVariable
{
    QString name;
    QString value;

    QJsonObject toJson() const;
    static EnvVariable fromJson(const QJsonObject &obj);
};

LLMQORE_EXPORT QJsonArray envToJson(const QList<EnvVariable> &env);
LLMQORE_EXPORT QList<EnvVariable> envFromJson(const QJsonArray &arr);

struct LLMQORE_EXPORT Implementation
{
    QString name;
    QString version;
    QString title;

    QJsonObject toJson() const;
    static Implementation fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT FileSystemCapability
{
    bool readTextFile = false;
    bool writeTextFile = false;

    QJsonObject toJson() const;
    static FileSystemCapability fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT BooleanConfigOptionCapabilities
{
    QJsonObject toJson() const;
    static BooleanConfigOptionCapabilities fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT SessionConfigOptionsCapabilities
{
    std::optional<BooleanConfigOptionCapabilities> boolean = std::nullopt;

    QJsonObject toJson() const;
    static SessionConfigOptionsCapabilities fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ClientSessionCapabilities
{
    SessionConfigOptionsCapabilities configOptions;

    QJsonObject toJson() const;
    static ClientSessionCapabilities fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ElicitationFormCapabilities
{
    QJsonObject toJson() const;
    static ElicitationFormCapabilities fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ElicitationUrlCapabilities
{
    QJsonObject toJson() const;
    static ElicitationUrlCapabilities fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ElicitationCapabilities
{
    std::optional<ElicitationFormCapabilities> form;
    std::optional<ElicitationUrlCapabilities> url;

    QJsonObject toJson() const;
    static ElicitationCapabilities fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ClientCapabilities
{
    FileSystemCapability fs;
    bool terminal = false;
    ClientSessionCapabilities session;
    std::optional<ElicitationCapabilities> elicitation;
    QJsonObject extras;

    QJsonObject toJson() const;
    static ClientCapabilities fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT PromptCapabilities
{
    bool image = false;
    bool audio = false;
    bool embeddedContext = false;

    QJsonObject toJson() const;
    static PromptCapabilities fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT McpCapabilities
{
    bool http = false;
    bool sse = false;

    QJsonObject toJson() const;
    static McpCapabilities fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT AgentCapabilities
{
    bool loadSession = false;
    PromptCapabilities promptCapabilities;
    McpCapabilities mcpCapabilities;
    QJsonObject extras;

    QJsonObject toJson() const;
    static AgentCapabilities fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT AuthMethod
{
    QString id;
    QString name;
    QString description;

    QJsonObject toJson() const;
    static AuthMethod fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT InitializeParams
{
    int protocolVersion = kAcpProtocolVersion;
    ClientCapabilities clientCapabilities;
    std::optional<Implementation> clientInfo;
    QJsonObject extras;

    QJsonObject toJson() const;
    static InitializeParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT InitializeResult
{
    int protocolVersion = kAcpProtocolVersion;
    AgentCapabilities agentCapabilities;
    QList<AuthMethod> authMethods;
    std::optional<Implementation> agentInfo;
    QJsonObject extras;

    QJsonObject toJson() const;
    static InitializeResult fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT McpServer
{
    QString type;
    QString name;
    QString command;
    QStringList args;
    QList<EnvVariable> env;
    QString url;
    QList<EnvVariable> headers;

    bool isStdio() const { return type.isEmpty() || type == QLatin1String("stdio"); }

    QJsonObject toJson() const;
    static McpServer fromJson(const QJsonObject &obj);

    static McpServer stdio(
        const QString &name,
        const QString &command,
        const QStringList &args = {},
        const QList<EnvVariable> &env = {});
    static McpServer http(
        const QString &name, const QString &url, const QList<EnvVariable> &headers = {});
    static McpServer sse(
        const QString &name, const QString &url, const QList<EnvVariable> &headers = {});
};

struct LLMQORE_EXPORT SessionMode
{
    QString id;
    QString name;
    QString description;

    QJsonObject toJson() const;
    static SessionMode fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT SessionModeState
{
    QString currentModeId;
    QList<SessionMode> availableModes;

    QJsonObject toJson() const;
    static SessionModeState fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT SessionConfigSelectOption
{
    QString value;
    QString name;
    QString description;

    QJsonObject toJson() const;
    static SessionConfigSelectOption fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT SessionConfigSelectGroup
{
    QString group;
    QString name;
    QList<SessionConfigSelectOption> options;

    QJsonObject toJson() const;
    static SessionConfigSelectGroup fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT SessionConfigOption
{
    QString id;
    QString name;
    QString description;
    QString category;
    QString type;
    QString value;
    bool enabled = false;
    QList<SessionConfigSelectOption> options;
    QList<SessionConfigSelectGroup> groups;

    QJsonObject toJson() const;
    static SessionConfigOption fromJson(const QJsonObject &obj);
};

LLMQORE_EXPORT QJsonArray configOptionsToJson(const QList<SessionConfigOption> &options);
LLMQORE_EXPORT QList<SessionConfigOption> configOptionsFromJson(const QJsonArray &arr);

struct LLMQORE_EXPORT NewSessionParams
{
    QString cwd;
    QList<McpServer> mcpServers;
    QStringList additionalDirectories;

    QJsonObject toJson() const;
    static NewSessionParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT NewSessionResult
{
    QString sessionId;
    std::optional<SessionModeState> modes;
    QList<SessionConfigOption> configOptions;
    QJsonObject extras;

    QJsonObject toJson() const;
    static NewSessionResult fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT LoadSessionParams
{
    QString sessionId;
    QString cwd;
    QList<McpServer> mcpServers;
    QStringList additionalDirectories;

    QJsonObject toJson() const;
    static LoadSessionParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ResumeSessionParams
{
    QString sessionId;
    QString cwd;
    QList<McpServer> mcpServers;
    QStringList additionalDirectories;

    QJsonObject toJson() const;
    static ResumeSessionParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ListSessionsParams
{
    QString cwd;
    QString cursor;

    QJsonObject toJson() const;
    static ListSessionsParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT SessionInfo
{
    QString sessionId;
    QString cwd;
    QStringList additionalDirectories;
    QString title;
    QString updatedAt;

    QJsonObject toJson() const;
    static SessionInfo fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ListSessionsResult
{
    QList<SessionInfo> sessions;
    QString nextCursor;
    QJsonObject extras;

    QJsonObject toJson() const;
    static ListSessionsResult fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT EmbeddedResource
{
    QString uri;
    QString mimeType;
    QString text;
    QString blob;

    QJsonObject toJson() const;
    static EmbeddedResource fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ContentBlock
{
    QString type;
    QString text;
    QString data;
    QString mimeType;
    QString uri;
    QString name;
    QString description;
    QString title;
    std::optional<int> size;
    std::optional<EmbeddedResource> resource;
    QJsonObject annotations;

    QJsonObject toJson() const;
    static ContentBlock fromJson(const QJsonObject &obj);

    static ContentBlock makeText(const QString &text);
};

LLMQORE_EXPORT QJsonArray contentBlocksToJson(const QList<ContentBlock> &blocks);
LLMQORE_EXPORT QList<ContentBlock> contentBlocksFromJson(const QJsonArray &arr);

struct LLMQORE_EXPORT PromptParams
{
    QString sessionId;
    QList<ContentBlock> prompt;

    QJsonObject toJson() const;
    static PromptParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT PromptResult
{
    QString stopReason = QString::fromLatin1(StopReason::EndTurn);
    QJsonObject usage;
    QJsonObject extras;

    QJsonObject toJson() const;
    static PromptResult fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ToolCallLocation
{
    QString path;
    std::optional<int> line;

    QJsonObject toJson() const;
    static ToolCallLocation fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ToolCallContent
{
    QString type = QString::fromLatin1(ToolCallContentType::Content);
    std::optional<ContentBlock> content;
    QString path;
    QString oldText;
    QString newText;
    QString terminalId;

    QJsonObject toJson() const;
    static ToolCallContent fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ToolCall
{
    QString toolCallId;
    QString title;
    QString kind;
    QString status;
    QList<ToolCallContent> content;
    QList<ToolCallLocation> locations;
    QJsonObject rawInput;
    QJsonObject rawOutput;

    QJsonObject toJson() const;
    static ToolCall fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT PlanEntry
{
    QString content;
    QString priority;
    QString status;

    QJsonObject toJson() const;
    static PlanEntry fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT Plan
{
    QList<PlanEntry> entries;

    QJsonObject toJson() const;
    static Plan fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT AvailableCommand
{
    QString name;
    QString description;
    QString inputHint;

    QJsonObject toJson() const;
    static AvailableCommand fromJson(const QJsonObject &obj);
};

namespace SessionUpdateKind {
inline constexpr const char *UserMessageChunk   = "user_message_chunk";
inline constexpr const char *AgentMessageChunk  = "agent_message_chunk";
inline constexpr const char *AgentThoughtChunk  = "agent_thought_chunk";
inline constexpr const char *ToolCall           = "tool_call";
inline constexpr const char *ToolCallUpdate     = "tool_call_update";
inline constexpr const char *Plan               = "plan";
inline constexpr const char *AvailableCommandsUpdate = "available_commands_update";
inline constexpr const char *CurrentModeUpdate  = "current_mode_update";
inline constexpr const char *ConfigOptionUpdate = "config_option_update";
inline constexpr const char *UsageUpdate        = "usage_update";
inline constexpr const char *SessionInfoUpdate  = "session_info_update";
} // namespace SessionUpdateKind

struct LLMQORE_EXPORT SessionUpdate
{
    QString sessionUpdate;
    std::optional<ContentBlock> content;
    std::optional<Acp::ToolCall> toolCall;
    std::optional<Acp::Plan> plan;
    QList<AvailableCommand> availableCommands;
    QString currentModeId;
    QList<SessionConfigOption> configOptions;
    QJsonObject usage;
    QString title;

    QJsonObject toJson() const;
    static SessionUpdate fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT SessionNotification
{
    QString sessionId;
    SessionUpdate update;

    QJsonObject toJson() const;
    static SessionNotification fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT PermissionOption
{
    QString optionId;
    QString name;
    QString kind;

    QJsonObject toJson() const;
    static PermissionOption fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT RequestPermissionParams
{
    QString sessionId;
    Acp::ToolCall toolCall;
    QList<PermissionOption> options;

    QJsonObject toJson() const;
    static RequestPermissionParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT RequestPermissionResult
{
    QString outcome;
    QString optionId;

    QJsonObject toJson() const;
    static RequestPermissionResult fromJson(const QJsonObject &obj);

    static RequestPermissionResult selected(const QString &optionId);
    static RequestPermissionResult cancelled();
};

struct LLMQORE_EXPORT ReadTextFileParams
{
    QString sessionId;
    QString path;
    std::optional<int> line;
    std::optional<int> limit;

    QJsonObject toJson() const;
    static ReadTextFileParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ReadTextFileResult
{
    QString content;

    QJsonObject toJson() const;
    static ReadTextFileResult fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT WriteTextFileParams
{
    QString sessionId;
    QString path;
    QString content;

    QJsonObject toJson() const;
    static WriteTextFileParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT CreateTerminalParams
{
    QString sessionId;
    QString command;
    QStringList args;
    QString cwd;
    QList<EnvVariable> env;
    std::optional<int> outputByteLimit;

    QJsonObject toJson() const;
    static CreateTerminalParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT CreateTerminalResult
{
    QString terminalId;

    QJsonObject toJson() const;
    static CreateTerminalResult fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT ExitStatus
{
    std::optional<int> exitCode;
    QString signal;

    QJsonObject toJson() const;
    static ExitStatus fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT TerminalOutputParams
{
    QString sessionId;
    QString terminalId;

    QJsonObject toJson() const;
    static TerminalOutputParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT TerminalOutputResult
{
    QString output;
    bool truncated = false;
    std::optional<ExitStatus> exitStatus;

    QJsonObject toJson() const;
    static TerminalOutputResult fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT TerminalRefParams
{
    QString sessionId;
    QString terminalId;

    QJsonObject toJson() const;
    static TerminalRefParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT WaitForTerminalExitResult
{
    std::optional<int> exitCode;
    QString signal;

    QJsonObject toJson() const;
    static WaitForTerminalExitResult fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT CreateElicitationParams
{
    QString mode;
    QString message;
    QString sessionId;
    QString toolCallId;
    QJsonValue requestId{QJsonValue::Undefined};
    QJsonObject requestedSchema;
    QString elicitationId;
    QString url;

    QJsonObject toJson() const;
    static CreateElicitationParams fromJson(const QJsonObject &obj);
};

struct LLMQORE_EXPORT CreateElicitationResult
{
    QString action;
    QJsonObject content;

    QJsonObject toJson() const;
    static CreateElicitationResult fromJson(const QJsonObject &obj);

    static CreateElicitationResult accepted(const QJsonObject &content = {});
    static CreateElicitationResult declined();
    static CreateElicitationResult cancelled();
};

using QueuedTypes = std::tuple<
    ContentBlock,
    ToolCall,
    Plan,
    AvailableCommand,
    QList<AvailableCommand>,
    SessionConfigOption,
    QList<SessionConfigOption>,
    PromptResult,
    InitializeResult,
    NewSessionResult,
    SessionUpdate>;

LLMQORE_EXPORT void registerMetatypes();

} // namespace LLMQore::Acp

Q_DECLARE_METATYPE(LLMQore::Acp::ContentBlock)
Q_DECLARE_METATYPE(LLMQore::Acp::ToolCall)
Q_DECLARE_METATYPE(LLMQore::Acp::Plan)
Q_DECLARE_METATYPE(LLMQore::Acp::AvailableCommand)
Q_DECLARE_METATYPE(LLMQore::Acp::SessionConfigOption)
Q_DECLARE_METATYPE(LLMQore::Acp::PromptResult)
Q_DECLARE_METATYPE(LLMQore::Acp::InitializeResult)
Q_DECLARE_METATYPE(LLMQore::Acp::NewSessionResult)
Q_DECLARE_METATYPE(LLMQore::Acp::SessionUpdate)
