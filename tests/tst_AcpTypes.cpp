// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <QJsonArray>
#include <QJsonObject>

#include <LLMQore/AcpTypes.hpp>

#include "acp/AcpTypeSchema.hpp"

#include "JsonRoundTrip.hpp"

using namespace LLMQore::Acp;

namespace {

TEST(AcpTypes, InitializeParamsRoundTrip)
{
    InitializeParams p;
    p.protocolVersion = 1;
    p.clientCapabilities.fs.readTextFile = true;
    p.clientCapabilities.fs.writeTextFile = true;
    p.clientCapabilities.terminal = true;
    p.clientInfo = Implementation{"llmqore-host", "0.6.0", "LLMQore"};

    const InitializeParams back = InitializeParams::fromJson(p.toJson());
    EXPECT_EQ(back.protocolVersion, 1);
    EXPECT_TRUE(back.clientCapabilities.fs.readTextFile);
    EXPECT_TRUE(back.clientCapabilities.fs.writeTextFile);
    EXPECT_TRUE(back.clientCapabilities.terminal);
    ASSERT_TRUE(back.clientInfo.has_value());
    EXPECT_EQ(back.clientInfo->name, "llmqore-host");
    EXPECT_EQ(back.clientInfo->title, "LLMQore");
}

TEST(AcpTypes, ProtocolVersionIsJsonNumber)
{
    InitializeParams p;
    p.protocolVersion = 1;
    const QJsonObject obj = p.toJson();
    EXPECT_TRUE(obj.value("protocolVersion").isDouble());
    EXPECT_FALSE(obj.value("protocolVersion").isString());
    EXPECT_EQ(obj.value("protocolVersion").toInt(), 1);
}

TEST(AcpTypes, InitializeResultRoundTrip)
{
    InitializeResult r;
    r.protocolVersion = 1;
    r.agentCapabilities.loadSession = true;
    r.agentCapabilities.promptCapabilities.image = true;
    r.agentCapabilities.promptCapabilities.embeddedContext = true;
    r.authMethods.append(AuthMethod{"oauth", "OAuth", "Sign in"});

    const InitializeResult back = InitializeResult::fromJson(r.toJson());
    EXPECT_EQ(back.protocolVersion, 1);
    EXPECT_TRUE(back.agentCapabilities.loadSession);
    EXPECT_TRUE(back.agentCapabilities.promptCapabilities.image);
    EXPECT_FALSE(back.agentCapabilities.promptCapabilities.audio);
    ASSERT_EQ(back.authMethods.size(), 1);
    EXPECT_EQ(back.authMethods.first().id, "oauth");
}

TEST(AcpTypes, NewSessionParamsCarriesMcpServers)
{
    NewSessionParams p;
    p.cwd = "/home/user/project";
    McpServer s;
    s.name = "filesystem";
    s.command = "npx";
    s.args = QStringList{"-y", "@modelcontextprotocol/server-filesystem", "/home/user"};
    s.env.append(EnvVariable{"TOKEN", "abc"});
    p.mcpServers.append(s);
    p.additionalDirectories = QStringList{"/tmp"};

    const NewSessionParams back = NewSessionParams::fromJson(p.toJson());
    EXPECT_EQ(back.cwd, "/home/user/project");
    ASSERT_EQ(back.mcpServers.size(), 1);
    EXPECT_EQ(back.mcpServers.first().command, "npx");
    ASSERT_EQ(back.mcpServers.first().args.size(), 3);
    ASSERT_EQ(back.mcpServers.first().env.size(), 1);
    EXPECT_EQ(back.mcpServers.first().env.first().name, "TOKEN");
    ASSERT_EQ(back.additionalDirectories.size(), 1);
}

TEST(AcpTypes, NewSessionResultModesOptional)
{
    NewSessionResult r;
    r.sessionId = "sess-1";
    EXPECT_FALSE(NewSessionResult::fromJson(r.toJson()).modes.has_value());

    SessionModeState modes;
    modes.currentModeId = "ask";
    modes.availableModes.append(SessionMode{"ask", "Ask", ""});
    modes.availableModes.append(SessionMode{"code", "Code", "Edit freely"});
    r.modes = modes;

    const NewSessionResult back = NewSessionResult::fromJson(r.toJson());
    EXPECT_EQ(back.sessionId, "sess-1");
    ASSERT_TRUE(back.modes.has_value());
    EXPECT_EQ(back.modes->currentModeId, "ask");
    ASSERT_EQ(back.modes->availableModes.size(), 2);
}

TEST(AcpTypes, SessionConfigOptionSelectRoundTrip)
{
    SessionConfigOption o;
    o.id = "model";
    o.name = "Model";
    o.description = "AI model to use";
    o.category = "model";
    o.type = "select";
    o.value = "default";
    o.options.append(SessionConfigSelectOption{"default", "Default", "Opus 4.5"});
    o.options.append(SessionConfigSelectOption{"sonnet", "Sonnet", ""});

    const QJsonObject expected{
        {"id", "model"},
        {"name", "Model"},
        {"type", "select"},
        {"description", "AI model to use"},
        {"category", "model"},
        {"currentValue", "default"},
        {"options",
         QJsonArray{
             QJsonObject{{"value", "default"}, {"name", "Default"}, {"description", "Opus 4.5"}},
             QJsonObject{{"value", "sonnet"}, {"name", "Sonnet"}}}}};
    EXPECT_EQ(o.toJson(), expected);

    const SessionConfigOption back = SessionConfigOption::fromJson(expected);
    EXPECT_EQ(back.toJson(), expected);
    EXPECT_EQ(back.id, "model");
    EXPECT_EQ(back.category, "model");
    EXPECT_EQ(back.value, "default");
    ASSERT_EQ(back.options.size(), 2);
    EXPECT_EQ(back.options.first().description, "Opus 4.5");
    EXPECT_TRUE(back.groups.isEmpty());
}

TEST(AcpTypes, SessionConfigSelectGroupedRoundTrip)
{
    SessionConfigOption o;
    o.id = "model";
    o.name = "Model";
    o.type = "select";
    o.value = "opus";
    SessionConfigSelectGroup g;
    g.group = "anthropic";
    g.name = "Anthropic";
    g.options.append(SessionConfigSelectOption{"opus", "Opus", ""});
    g.options.append(SessionConfigSelectOption{"sonnet", "Sonnet", ""});
    o.groups.append(g);

    const QJsonObject expected{
        {"id", "model"},
        {"name", "Model"},
        {"type", "select"},
        {"currentValue", "opus"},
        {"options",
         QJsonArray{QJsonObject{
             {"group", "anthropic"},
             {"name", "Anthropic"},
             {"options",
              QJsonArray{
                  QJsonObject{{"value", "opus"}, {"name", "Opus"}},
                  QJsonObject{{"value", "sonnet"}, {"name", "Sonnet"}}}}}}}};
    EXPECT_EQ(o.toJson(), expected);

    const SessionConfigOption back = SessionConfigOption::fromJson(expected);
    EXPECT_EQ(back.toJson(), expected);
    EXPECT_TRUE(back.options.isEmpty());
    ASSERT_EQ(back.groups.size(), 1);
    EXPECT_EQ(back.groups.first().group, "anthropic");
    ASSERT_EQ(back.groups.first().options.size(), 2);
}

TEST(AcpTypes, SessionConfigOptionBooleanRoundTrip)
{
    SessionConfigOption o;
    o.id = "fast";
    o.name = "Fast mode";
    o.type = "boolean";
    o.enabled = true;

    const QJsonObject expected{
        {"id", "fast"}, {"name", "Fast mode"}, {"type", "boolean"}, {"currentValue", true}};
    EXPECT_EQ(o.toJson(), expected);

    const SessionConfigOption back = SessionConfigOption::fromJson(expected);
    EXPECT_EQ(back.toJson(), expected);
    EXPECT_TRUE(back.enabled);
}

TEST(AcpTypes, NewSessionResultCarriesConfigOptions)
{
    NewSessionResult r;
    r.sessionId = "sess-1";
    EXPECT_FALSE(r.toJson().contains("configOptions"));

    SessionConfigOption o;
    o.id = "effort";
    o.name = "Effort";
    o.type = "select";
    o.value = "high";
    o.options.append(SessionConfigSelectOption{"default", "Default", ""});
    o.options.append(SessionConfigSelectOption{"high", "High", ""});
    r.configOptions.append(o);

    // NewSessionResponse in the schema: sessionId plus the configOptions array.
    const QJsonObject expected{
        {"sessionId", "sess-1"},
        {"configOptions",
         QJsonArray{QJsonObject{
             {"id", "effort"},
             {"name", "Effort"},
             {"type", "select"},
             {"currentValue", "high"},
             {"options",
              QJsonArray{
                  QJsonObject{{"value", "default"}, {"name", "Default"}},
                  QJsonObject{{"value", "high"}, {"name", "High"}}}}}}}};
    EXPECT_EQ(r.toJson(), expected);

    const NewSessionResult back = NewSessionResult::fromJson(expected);
    EXPECT_EQ(back.toJson(), expected);
    ASSERT_EQ(back.configOptions.size(), 1);
    EXPECT_EQ(back.configOptions.first().id, "effort");
}

TEST(AcpTypes, SessionUpdateConfigOptionsRoundTrip)
{
    SessionUpdate u;
    u.sessionUpdate = SessionUpdateKind::ConfigOptionUpdate;
    SessionConfigOption o;
    o.id = "model";
    o.name = "Model";
    o.type = "select";
    o.value = "sonnet";
    o.options.append(SessionConfigSelectOption{"sonnet", "Sonnet", ""});
    u.configOptions.append(o);

    // ConfigOptionUpdate in the schema: the sessionUpdate tag plus configOptions.
    const QJsonObject expected{
        {"sessionUpdate", "config_option_update"},
        {"configOptions",
         QJsonArray{QJsonObject{
             {"id", "model"},
             {"name", "Model"},
             {"type", "select"},
             {"currentValue", "sonnet"},
             {"options", QJsonArray{QJsonObject{{"value", "sonnet"}, {"name", "Sonnet"}}}}}}}};
    EXPECT_EQ(u.toJson(), expected);

    const SessionUpdate back = SessionUpdate::fromJson(expected);
    EXPECT_EQ(back.toJson(), expected);
    ASSERT_EQ(back.configOptions.size(), 1);
    EXPECT_EQ(back.configOptions.first().id, "model");
}

TEST(AcpTypes, BooleanConfigOptionsCapabilityIsOffUnlessAdvertised)
{
    const QJsonObject configOptionsWithoutBoolean{
        {"session", QJsonObject{{"configOptions", QJsonObject{}}}}};
    EXPECT_FALSE(ClientCapabilities::fromJson(configOptionsWithoutBoolean)
                     .session.configOptions.boolean.has_value());

    const QJsonObject noSessionKey{
        {"fs", QJsonObject{{"readTextFile", true}, {"writeTextFile", false}}}, {"terminal", false}};
    EXPECT_FALSE(
        ClientCapabilities::fromJson(noSessionKey).session.configOptions.boolean.has_value());

    const QJsonObject booleanAdvertised{
        {"session", QJsonObject{{"configOptions", QJsonObject{{"boolean", QJsonObject{}}}}}}};
    EXPECT_TRUE(
        ClientCapabilities::fromJson(booleanAdvertised).session.configOptions.boolean.has_value());
}

TEST(AcpTypes, ResumeSessionParamsMatchTheSchema)
{
    ResumeSessionParams p;
    p.sessionId = "sess_789xyz";
    p.cwd = "/home/user/project";
    const QJsonObject requiredOnly{{"sessionId", "sess_789xyz"}, {"cwd", "/home/user/project"}};
    EXPECT_EQ(p.toJson(), requiredOnly);

    p.mcpServers.append(
        McpServer::stdio("filesystem", "/path/to/mcp-server", {"--mode", "filesystem"}));
    p.additionalDirectories = QStringList{"/home/user/shared"};
    const QJsonObject wire{
        {"sessionId", "sess_789xyz"},
        {"cwd", "/home/user/project"},
        {"mcpServers",
         QJsonArray{QJsonObject{
             {"name", "filesystem"},
             {"command", "/path/to/mcp-server"},
             {"args", QJsonArray{"--mode", "filesystem"}},
             {"env", QJsonArray{}}}}},
        {"additionalDirectories", QJsonArray{"/home/user/shared"}}};
    EXPECT_EQ(p.toJson(), wire);
}

TEST(AcpTypes, ListSessionsParamsMatchTheSchema)
{
    EXPECT_EQ(ListSessionsParams{}.toJson(), QJsonObject{});

    ListSessionsParams p;
    p.cwd = "/home/user/project";
    p.cursor = "eyJwYWdlIjogMn0=";
    const QJsonObject wire{{"cwd", "/home/user/project"}, {"cursor", "eyJwYWdlIjogMn0="}};
    EXPECT_EQ(p.toJson(), wire);
}

TEST(AcpTypes, ListSessionsResultMatchesTheSchema)
{
    const QJsonObject wire{
        {"sessions",
         QJsonArray{
             QJsonObject{
                 {"sessionId", "sess_abc123def456"},
                 {"cwd", "/home/user/project"},
                 {"additionalDirectories", QJsonArray{"/home/user/shared"}},
                 {"title", "Implement session list API"},
                 {"updatedAt", "2025-10-29T14:22:15Z"}},
             QJsonObject{{"sessionId", "sess_uvw345rst678"}, {"cwd", "/home/user/project"}}}},
        {"nextCursor", "eyJwYWdlIjogM30="},
        {"_meta", QJsonObject{{"total", 2}}}};

    const ListSessionsResult r = ListSessionsResult::fromJson(wire);
    ASSERT_EQ(r.sessions.size(), 2);
    EXPECT_EQ(r.sessions.first().sessionId, "sess_abc123def456");
    EXPECT_EQ(r.sessions.first().cwd, "/home/user/project");
    EXPECT_EQ(r.sessions.first().additionalDirectories, QStringList{"/home/user/shared"});
    EXPECT_EQ(r.sessions.first().title, "Implement session list API");
    EXPECT_EQ(r.sessions.first().updatedAt, "2025-10-29T14:22:15Z");
    EXPECT_EQ(r.sessions.last().sessionId, "sess_uvw345rst678");
    EXPECT_TRUE(r.sessions.last().title.isEmpty());
    EXPECT_EQ(r.nextCursor, "eyJwYWdlIjogM30=");
    EXPECT_TRUE(r.extras.contains("_meta"));
    EXPECT_EQ(r.toJson(), wire);
}

TEST(AcpTypes, ContentBlockTextRoundTrip)
{
    const ContentBlock b = ContentBlock::makeText("hello");
    const QJsonObject obj = b.toJson();
    EXPECT_EQ(obj.value("type").toString(), "text");
    EXPECT_EQ(obj.value("text").toString(), "hello");
    EXPECT_EQ(ContentBlock::fromJson(obj).text, "hello");
}

TEST(AcpTypes, ContentBlockImageAndResource)
{
    ContentBlock img;
    img.type = "image";
    img.data = "QUJD";
    img.mimeType = "image/png";
    const ContentBlock imgBack = ContentBlock::fromJson(img.toJson());
    EXPECT_EQ(imgBack.data, "QUJD");
    EXPECT_EQ(imgBack.mimeType, "image/png");

    ContentBlock res;
    res.type = "resource";
    EmbeddedResource er;
    er.uri = "file:///a.txt";
    er.mimeType = "text/plain";
    er.text = "body";
    res.resource = er;
    const ContentBlock resBack = ContentBlock::fromJson(res.toJson());
    ASSERT_TRUE(resBack.resource.has_value());
    EXPECT_EQ(resBack.resource->uri, "file:///a.txt");
    EXPECT_EQ(resBack.resource->text, "body");
}

TEST(AcpTypes, PromptParamsRoundTrip)
{
    PromptParams p;
    p.sessionId = "sess-9";
    p.prompt = {ContentBlock::makeText("do the thing")};
    const PromptParams back = PromptParams::fromJson(p.toJson());
    EXPECT_EQ(back.sessionId, "sess-9");
    ASSERT_EQ(back.prompt.size(), 1);
    EXPECT_EQ(back.prompt.first().text, "do the thing");
}

TEST(AcpTypes, ToolCallRoundTripWithContentAndLocations)
{
    ToolCall t;
    t.toolCallId = "call-1";
    t.title = "Edit main.cpp";
    t.kind = "edit";
    t.status = "in_progress";
    ToolCallContent c;
    c.type = "content";
    c.content = ContentBlock::makeText("patch");
    t.content.append(c);
    ToolCallLocation loc;
    loc.path = "/src/main.cpp";
    loc.line = 42;
    t.locations.append(loc);

    const ToolCall back = ToolCall::fromJson(t.toJson());
    EXPECT_EQ(back.toolCallId, "call-1");
    EXPECT_EQ(back.kind, "edit");
    EXPECT_EQ(back.status, "in_progress");
    ASSERT_EQ(back.content.size(), 1);
    ASSERT_TRUE(back.content.first().content.has_value());
    EXPECT_EQ(back.content.first().content->text, "patch");
    ASSERT_EQ(back.locations.size(), 1);
    ASSERT_TRUE(back.locations.first().line.has_value());
    EXPECT_EQ(*back.locations.first().line, 42);
}

TEST(AcpTypes, ToolCallNameMatchesTheSchema)
{
    const QJsonObject withName{
        {"toolCallId", "call_001"}, {"title", "Reading configuration file"}, {"name", "read_file"}};
    const ToolCall named = ToolCall::fromJson(withName);
    EXPECT_EQ(named.toolCallId, "call_001");
    EXPECT_EQ(named.title, "Reading configuration file");
    EXPECT_EQ(named.name, "read_file");
    EXPECT_EQ(named.toJson(), withName);

    const QJsonObject
        withoutName{{"toolCallId", "call_001"}, {"title", "Reading configuration file"}};
    const ToolCall omitted = ToolCall::fromJson(withoutName);
    EXPECT_TRUE(omitted.name.isEmpty());
    EXPECT_EQ(omitted.toJson(), withoutName);

    const QJsonObject withNullName{
        {"toolCallId", "call_001"}, {"title", "Reading configuration file"}, {"name", QJsonValue()}};
    const ToolCall nullNamed = ToolCall::fromJson(withNullName);
    EXPECT_TRUE(nullNamed.name.isEmpty());
    EXPECT_EQ(nullNamed.toJson(), withoutName);
}

TEST(AcpTypes, SessionUpdateAgentMessageChunk)
{
    SessionUpdate u;
    u.sessionUpdate = SessionUpdateKind::AgentMessageChunk;
    u.content = ContentBlock::makeText("partial answer");

    const QJsonObject obj = u.toJson();
    EXPECT_EQ(obj.value("sessionUpdate").toString(), "agent_message_chunk");

    const SessionUpdate back = SessionUpdate::fromJson(obj);
    ASSERT_TRUE(back.content.has_value());
    EXPECT_EQ(back.content->text, "partial answer");
}

TEST(AcpTypes, SessionUpdateMessageChunkMessageIdMatchesTheSchema)
{
    for (const char *kind : {
             SessionUpdateKind::UserMessageChunk,
             SessionUpdateKind::AgentMessageChunk,
             SessionUpdateKind::AgentThoughtChunk,
         }) {
        const QJsonObject literal{
            {"sessionUpdate", QString::fromLatin1(kind)},
            {"content", QJsonObject{{"type", "text"}, {"text", "hello"}}},
            {"messageId", "msg-1"},
        };

        const SessionUpdate parsed = SessionUpdate::fromJson(literal);
        EXPECT_EQ(parsed.sessionUpdate, QLatin1String(kind));
        ASSERT_TRUE(parsed.content.has_value());
        EXPECT_EQ(parsed.content->text, "hello");
        EXPECT_EQ(parsed.messageId, "msg-1");
        EXPECT_EQ(parsed.toJson(), literal);
    }

    const QJsonObject omitted{
        {"sessionUpdate", "agent_message_chunk"},
        {"content", QJsonObject{{"type", "text"}, {"text", "legacy"}}},
    };
    const SessionUpdate fromOmitted = SessionUpdate::fromJson(omitted);
    EXPECT_TRUE(fromOmitted.messageId.isEmpty());
    EXPECT_EQ(fromOmitted.toJson(), omitted);

    const QJsonObject nullId{
        {"sessionUpdate", "agent_thought_chunk"},
        {"content", QJsonObject{{"type", "text"}, {"text", "hmm"}}},
        {"messageId", QJsonValue::Null},
    };
    const SessionUpdate fromNull = SessionUpdate::fromJson(nullId);
    EXPECT_TRUE(fromNull.messageId.isEmpty());
    EXPECT_FALSE(fromNull.toJson().contains("messageId"));

    SessionUpdate nonChunk;
    nonChunk.sessionUpdate = SessionUpdateKind::CurrentModeUpdate;
    nonChunk.currentModeId = "plan";
    nonChunk.messageId = "ignored";
    EXPECT_FALSE(nonChunk.toJson().contains("messageId"));
}

TEST(AcpTypes, SessionUpdateToolCallAndPlan)
{
    SessionUpdate tc;
    tc.sessionUpdate = SessionUpdateKind::ToolCall;
    ToolCall t;
    t.toolCallId = "x";
    t.status = "pending";
    tc.toolCall = t;
    const SessionUpdate tcBack = SessionUpdate::fromJson(tc.toJson());
    ASSERT_TRUE(tcBack.toolCall.has_value());
    EXPECT_EQ(tcBack.toolCall->toolCallId, "x");

    SessionUpdate pl;
    pl.sessionUpdate = SessionUpdateKind::Plan;
    Plan plan;
    plan.entries.append(PlanEntry{"step 1", "high", "pending"});
    pl.plan = plan;
    const SessionUpdate plBack = SessionUpdate::fromJson(pl.toJson());
    ASSERT_TRUE(plBack.plan.has_value());
    ASSERT_EQ(plBack.plan->entries.size(), 1);
    EXPECT_EQ(plBack.plan->entries.first().priority, "high");
}

TEST(AcpTypes, SessionUpdateUsageRoundTrip)
{
    SessionUpdate u;
    u.sessionUpdate = SessionUpdateKind::UsageUpdate;
    u.usage = QJsonObject{{"inputTokens", 120}, {"outputTokens", 34}};

    const QJsonObject obj = u.toJson();
    EXPECT_EQ(obj.value("sessionUpdate").toString(), "usage_update");
    EXPECT_EQ(obj.value("inputTokens").toInt(), 120);
    EXPECT_EQ(obj.value("outputTokens").toInt(), 34);

    const SessionUpdate back = SessionUpdate::fromJson(obj);
    EXPECT_EQ(back.sessionUpdate, "usage_update");
    EXPECT_EQ(back.usage, u.usage)
        << "usage must come back exactly as written, without the envelope's own key";
}

TEST(AcpTypes, SessionInfoUpdateMatchesTheSchema)
{
    const QJsonObject full{
        {"sessionUpdate", "session_info_update"},
        {"title", "Refactor the parser"},
        {"updatedAt", "2026-06-05T12:00:00Z"},
        {"_meta", QJsonObject{{"source", "auto"}}},
    };
    const SessionUpdate parsedFull = SessionUpdate::fromJson(full);
    EXPECT_EQ(parsedFull.sessionUpdate, "session_info_update");
    ASSERT_TRUE(parsedFull.sessionInfo.has_value());
    ASSERT_TRUE(parsedFull.sessionInfo->title.has_value());
    EXPECT_FALSE(parsedFull.sessionInfo->title->isNull());
    EXPECT_EQ(*parsedFull.sessionInfo->title, "Refactor the parser");
    ASSERT_TRUE(parsedFull.sessionInfo->updatedAt.has_value());
    EXPECT_FALSE(parsedFull.sessionInfo->updatedAt->isNull());
    EXPECT_EQ(*parsedFull.sessionInfo->updatedAt, "2026-06-05T12:00:00Z");
    EXPECT_EQ(parsedFull.sessionInfo->meta, QJsonObject({{"source", "auto"}}));
    EXPECT_EQ(parsedFull.toJson(), full);

    const QJsonObject updatedAtOnly{
        {"sessionUpdate", "session_info_update"},
        {"updatedAt", "2026-06-05T12:05:00Z"},
    };
    const SessionUpdate parsedUpdatedAt = SessionUpdate::fromJson(updatedAtOnly);
    ASSERT_TRUE(parsedUpdatedAt.sessionInfo.has_value());
    EXPECT_FALSE(parsedUpdatedAt.sessionInfo->title.has_value());
    ASSERT_TRUE(parsedUpdatedAt.sessionInfo->updatedAt.has_value());
    EXPECT_EQ(*parsedUpdatedAt.sessionInfo->updatedAt, "2026-06-05T12:05:00Z");
    EXPECT_TRUE(parsedUpdatedAt.sessionInfo->meta.isEmpty());
    EXPECT_EQ(parsedUpdatedAt.toJson(), updatedAtOnly);

    const QJsonObject cleared{
        {"sessionUpdate", "session_info_update"},
        {"title", QJsonValue::Null},
        {"updatedAt", QJsonValue::Null},
    };
    const SessionUpdate parsedCleared = SessionUpdate::fromJson(cleared);
    ASSERT_TRUE(parsedCleared.sessionInfo.has_value());
    ASSERT_TRUE(parsedCleared.sessionInfo->title.has_value());
    EXPECT_TRUE(parsedCleared.sessionInfo->title->isNull());
    ASSERT_TRUE(parsedCleared.sessionInfo->updatedAt.has_value());
    EXPECT_TRUE(parsedCleared.sessionInfo->updatedAt->isNull());
    EXPECT_EQ(parsedCleared.toJson(), cleared);

    const QJsonObject emptyTitle{
        {"sessionUpdate", "session_info_update"},
        {"title", ""},
    };
    const SessionUpdate parsedEmpty = SessionUpdate::fromJson(emptyTitle);
    ASSERT_TRUE(parsedEmpty.sessionInfo.has_value());
    ASSERT_TRUE(parsedEmpty.sessionInfo->title.has_value());
    EXPECT_FALSE(parsedEmpty.sessionInfo->title->isNull());
    EXPECT_TRUE(parsedEmpty.sessionInfo->title->isEmpty());
    EXPECT_EQ(parsedEmpty.toJson(), emptyTitle);
}

TEST(AcpTypes, SessionUpdateUnknownKindKeepsItsPayloadOut)
{
    SessionUpdate u;
    u.sessionUpdate = SessionUpdateKind::CurrentModeUpdate;
    u.currentModeId = "plan";
    u.usage = QJsonObject{{"inputTokens", 5}};
    u.sessionInfo = SessionInfoUpdate{
        QStringLiteral("ignored"),
        QStringLiteral("2026-06-05T12:00:00Z"),
        QJsonObject{{"k", "v"}},
    };

    const QJsonObject obj = u.toJson();
    EXPECT_EQ(obj.value("currentModeId").toString(), "plan");
    EXPECT_FALSE(obj.contains("inputTokens"));
    EXPECT_FALSE(obj.contains("title"));
    EXPECT_FALSE(obj.contains("updatedAt"));
    EXPECT_FALSE(obj.contains("_meta"));
}

TEST(AcpTypes, SessionNotificationRoundTrip)
{
    SessionNotification n;
    n.sessionId = "sess-2";
    n.update.sessionUpdate = SessionUpdateKind::AgentThoughtChunk;
    n.update.content = ContentBlock::makeText("thinking...");

    const SessionNotification back = SessionNotification::fromJson(n.toJson());
    EXPECT_EQ(back.sessionId, "sess-2");
    EXPECT_EQ(back.update.sessionUpdate, "agent_thought_chunk");
    ASSERT_TRUE(back.update.content.has_value());
    EXPECT_EQ(back.update.content->text, "thinking...");
}

TEST(AcpTypes, RequestPermissionRoundTrip)
{
    RequestPermissionParams p;
    p.sessionId = "sess-3";
    p.toolCall.toolCallId = "c1";
    p.toolCall.title = "rm -rf";
    p.options.append(PermissionOption{"a", "Allow", PermissionOptionKind::AllowOnce});
    p.options.append(PermissionOption{"r", "Reject", PermissionOptionKind::RejectOnce});

    const RequestPermissionParams back = RequestPermissionParams::fromJson(p.toJson());
    EXPECT_EQ(back.sessionId, "sess-3");
    EXPECT_EQ(back.toolCall.toolCallId, "c1");
    ASSERT_EQ(back.options.size(), 2);
    EXPECT_EQ(back.options.first().kind, "allow_once");
}

TEST(AcpTypes, RequestPermissionParsesAToolCallNamedByIdAlone)
{
    const QJsonObject wire{
        {"sessionId", "sess_abc123def456"},
        {"toolCall", QJsonObject{{"toolCallId", "call_001"}}},
        {"options",
         QJsonArray{
             QJsonObject{{"optionId", "allow-once"}, {"name", "Allow once"}, {"kind", "allow_once"}},
             QJsonObject{{"optionId", "reject-once"}, {"name", "Reject"}, {"kind", "reject_once"}}}}};

    const RequestPermissionParams p = RequestPermissionParams::fromJson(wire);
    EXPECT_EQ(p.sessionId, "sess_abc123def456");
    EXPECT_EQ(p.toolCall.toolCallId, "call_001");
    EXPECT_TRUE(p.toolCall.title.isEmpty());
    EXPECT_TRUE(p.toolCall.name.isEmpty());
    EXPECT_TRUE(p.toolCall.kind.isEmpty());
    EXPECT_TRUE(p.toolCall.status.isEmpty());
    EXPECT_TRUE(p.toolCall.content.isEmpty());
    EXPECT_TRUE(p.toolCall.locations.isEmpty());
    EXPECT_TRUE(p.toolCall.rawInput.isEmpty());
    EXPECT_TRUE(p.toolCall.rawOutput.isEmpty());
    ASSERT_EQ(p.options.size(), 2);
    EXPECT_EQ(p.options.last().optionId, "reject-once");
    EXPECT_EQ(p.toJson(), wire);
}

TEST(AcpTypes, RequestPermissionResultSelectedAndCancelled)
{
    const RequestPermissionResult sel = RequestPermissionResult::selected("a");
    const QJsonObject selObj = sel.toJson();
    EXPECT_EQ(selObj.value("outcome").toObject().value("outcome").toString(), "selected");
    EXPECT_EQ(selObj.value("outcome").toObject().value("optionId").toString(), "a");
    const RequestPermissionResult selBack = RequestPermissionResult::fromJson(selObj);
    EXPECT_EQ(selBack.outcome, "selected");
    EXPECT_EQ(selBack.optionId, "a");

    const RequestPermissionResult can = RequestPermissionResult::cancelled();
    const RequestPermissionResult canBack = RequestPermissionResult::fromJson(can.toJson());
    EXPECT_EQ(canBack.outcome, "cancelled");
}

TEST(AcpTypes, ReadWriteFileParams)
{
    ReadTextFileParams r;
    r.sessionId = "s";
    r.path = "/a.txt";
    r.line = 10;
    r.limit = 50;
    const ReadTextFileParams rBack = ReadTextFileParams::fromJson(r.toJson());
    ASSERT_TRUE(rBack.line.has_value());
    EXPECT_EQ(*rBack.line, 10);
    ASSERT_TRUE(rBack.limit.has_value());
    EXPECT_EQ(*rBack.limit, 50);

    // line/limit omitted when unset.
    ReadTextFileParams r2;
    r2.sessionId = "s";
    r2.path = "/b.txt";
    const QJsonObject r2obj = r2.toJson();
    EXPECT_FALSE(r2obj.contains("line"));
    EXPECT_FALSE(r2obj.contains("limit"));

    WriteTextFileParams w;
    w.sessionId = "s";
    w.path = "/c.txt";
    w.content = "data";
    const WriteTextFileParams wBack = WriteTextFileParams::fromJson(w.toJson());
    EXPECT_EQ(wBack.content, "data");
}

TEST(AcpTypes, TerminalParamsAndExitStatus)
{
    CreateTerminalParams c;
    c.sessionId = "s";
    c.command = "ls";
    c.args = QStringList{"-la"};
    c.cwd = "/tmp";
    c.env.append(EnvVariable{"FOO", "bar"});
    c.outputByteLimit = 1024;
    const CreateTerminalParams cBack = CreateTerminalParams::fromJson(c.toJson());
    EXPECT_EQ(cBack.command, "ls");
    ASSERT_EQ(cBack.args.size(), 1);
    ASSERT_EQ(cBack.env.size(), 1);
    ASSERT_TRUE(cBack.outputByteLimit.has_value());
    EXPECT_EQ(*cBack.outputByteLimit, 1024);

    TerminalOutputResult o;
    o.output = "hello";
    o.truncated = true;
    ExitStatus es;
    es.exitCode = 0;
    o.exitStatus = es;
    const TerminalOutputResult oBack = TerminalOutputResult::fromJson(o.toJson());
    EXPECT_EQ(oBack.output, "hello");
    EXPECT_TRUE(oBack.truncated);
    ASSERT_TRUE(oBack.exitStatus.has_value());
    ASSERT_TRUE(oBack.exitStatus->exitCode.has_value());
    EXPECT_EQ(*oBack.exitStatus->exitCode, 0);
}

} // namespace


namespace LLMQoreTest {

template<>
QJsonObject sampleObject<ContentBlock>(int)
{
    return ContentBlock::makeText(QStringLiteral("hello")).toJson();
}

template<>
QJsonObject sampleObject<ToolCallContent>(int)
{
    ToolCallContent c;
    c.content = ContentBlock::makeText(QStringLiteral("hello"));
    return c.toJson();
}

template<>
QJsonObject sampleObject<McpServer>(int)
{
    return McpServer::stdio(
               QStringLiteral("fs"), QStringLiteral("npx"), {QStringLiteral("-y")})
        .toJson();
}

template<>
QJsonObject sampleObject<SessionUpdate>(int)
{
    SessionUpdate u;
    u.sessionUpdate = QLatin1String(SessionUpdateKind::AgentMessageChunk);
    u.content = ContentBlock::makeText(QStringLiteral("hi"));
    return u.toJson();
}

} // namespace LLMQoreTest

namespace {

TEST(AcpTypes, EveryTabledStructureHandsBackWhatItWasGiven)
{
    using LLMQoreTest::expectRoundTrip;

    expectRoundTrip<EnvVariable>("EnvVariable");
    expectRoundTrip<Implementation>("Implementation");
    expectRoundTrip<FileSystemCapability>("FileSystemCapability");
    expectRoundTrip<ClientCapabilities>("ClientCapabilities");
    expectRoundTrip<PromptCapabilities>("PromptCapabilities");
    expectRoundTrip<McpCapabilities>("McpCapabilities");
    expectRoundTrip<AgentCapabilities>("AgentCapabilities");
    expectRoundTrip<AuthMethod>("AuthMethod");
    expectRoundTrip<InitializeParams>("InitializeParams");
    expectRoundTrip<InitializeResult>("InitializeResult");
    expectRoundTrip<SessionMode>("SessionMode");
    expectRoundTrip<SessionModeState>("SessionModeState");
    expectRoundTrip<SessionConfigSelectOption>("SessionConfigSelectOption");
    expectRoundTrip<SessionConfigSelectGroup>("SessionConfigSelectGroup");
    expectRoundTrip<NewSessionParams>("NewSessionParams");
    expectRoundTrip<NewSessionResult>("NewSessionResult");
    expectRoundTrip<LoadSessionParams>("LoadSessionParams");
    expectRoundTrip<PromptParams>("PromptParams");
    expectRoundTrip<PromptResult>("PromptResult");
    expectRoundTrip<ToolCallLocation>("ToolCallLocation");
    expectRoundTrip<ToolCall>("ToolCall");
    expectRoundTrip<PlanEntry>("PlanEntry");
    expectRoundTrip<Plan>("Plan");
    expectRoundTrip<SessionNotification>("SessionNotification");
    expectRoundTrip<PermissionOption>("PermissionOption");
    expectRoundTrip<RequestPermissionParams>("RequestPermissionParams");
    expectRoundTrip<ReadTextFileParams>("ReadTextFileParams");
    expectRoundTrip<ReadTextFileResult>("ReadTextFileResult");
    expectRoundTrip<WriteTextFileParams>("WriteTextFileParams");
    expectRoundTrip<CreateTerminalParams>("CreateTerminalParams");
    expectRoundTrip<CreateTerminalResult>("CreateTerminalResult");
    expectRoundTrip<ExitStatus>("ExitStatus");
    expectRoundTrip<TerminalOutputParams>("TerminalOutputParams");
    expectRoundTrip<TerminalOutputResult>("TerminalOutputResult");
    expectRoundTrip<TerminalRefParams>("TerminalRefParams");
    expectRoundTrip<WaitForTerminalExitResult>("WaitForTerminalExitResult");
}

TEST(AcpTypes, PromptResultKeepsItsUsage)
{
    const QJsonObject wire{
        {"stopReason", QLatin1String(StopReason::EndTurn)},
        {"usage", QJsonObject{{"inputTokens", 12}, {"outputTokens", 34}}},
    };

    const PromptResult r = PromptResult::fromJson(wire);
    EXPECT_EQ(r.usage.value("inputTokens").toInt(), 12);
    EXPECT_EQ(r.toJson().value("usage").toObject(), wire.value("usage").toObject())
        << "a loopback agent reporting usage would have lost it silently";
}

TEST(AcpTypes, HandshakeStructuresCarryUnknownFieldsThrough)
{
    using LLMQoreTest::expectUnknownKeySurvives;

    expectUnknownKeySurvives<ClientCapabilities>("ClientCapabilities");
    expectUnknownKeySurvives<AgentCapabilities>("AgentCapabilities");
    expectUnknownKeySurvives<InitializeParams>("InitializeParams");
    expectUnknownKeySurvives<InitializeResult>("InitializeResult");
    expectUnknownKeySurvives<NewSessionResult>("NewSessionResult");
    expectUnknownKeySurvives<PromptResult>("PromptResult");
}

TEST(AcpTypes, ValueNamesMatchTheSchema)
{
    EXPECT_STREQ(ContentBlockType::Text, "text");
    EXPECT_STREQ(ContentBlockType::Image, "image");
    EXPECT_STREQ(ContentBlockType::Audio, "audio");
    EXPECT_STREQ(ContentBlockType::ResourceLink, "resource_link");
    EXPECT_STREQ(ContentBlockType::Resource, "resource");

    EXPECT_STREQ(ToolCallStatus::Pending, "pending");
    EXPECT_STREQ(ToolCallStatus::InProgress, "in_progress");
    EXPECT_STREQ(ToolCallStatus::Completed, "completed");
    EXPECT_STREQ(ToolCallStatus::Failed, "failed");

    EXPECT_STREQ(ToolKind::Read, "read");
    EXPECT_STREQ(ToolKind::Edit, "edit");
    EXPECT_STREQ(ToolKind::Delete, "delete");
    EXPECT_STREQ(ToolKind::Move, "move");
    EXPECT_STREQ(ToolKind::Search, "search");
    EXPECT_STREQ(ToolKind::Execute, "execute");
    EXPECT_STREQ(ToolKind::Think, "think");
    EXPECT_STREQ(ToolKind::Fetch, "fetch");
    EXPECT_STREQ(ToolKind::SwitchMode, "switch_mode");
    EXPECT_STREQ(ToolKind::Other, "other");

    EXPECT_STREQ(ToolCallContentType::Content, "content");
    EXPECT_STREQ(ToolCallContentType::Diff, "diff");
    EXPECT_STREQ(ToolCallContentType::Terminal, "terminal");

    EXPECT_STREQ(PlanEntryStatus::Pending, "pending");
    EXPECT_STREQ(PlanEntryStatus::InProgress, "in_progress");
    EXPECT_STREQ(PlanEntryStatus::Completed, "completed");

    EXPECT_STREQ(PlanEntryPriority::High, "high");
    EXPECT_STREQ(PlanEntryPriority::Medium, "medium");
    EXPECT_STREQ(PlanEntryPriority::Low, "low");

    EXPECT_STREQ(SessionConfigOptionType::Select, "select");
    EXPECT_STREQ(SessionConfigOptionType::Boolean, "boolean");

    EXPECT_EQ(ErrorCode::AuthRequired, -32000);
    EXPECT_EQ(ErrorCode::ResourceNotFound, -32002);
}

} // namespace
