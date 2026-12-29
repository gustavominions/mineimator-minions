#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtGlobal>

namespace CppProject::McpTiming
{
	inline bool Enabled()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_MCP_TIMING_TRACE") == 1;
		return enabled;
	}

	inline std::int64_t Now()
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	enum Stage { Timer, Step, Draw, Present, Paint };
	inline constexpr const char* names[] = { "timer", "step", "draw", "present", "paint" };
	struct UiEvent
	{
		Stage stage;
		std::int64_t start, end;
	};
	inline std::array<UiEvent, 4096> uiEvents{};
	inline std::uint64_t nextEvent = 0, drainedEvent = 0;

	class Scope
	{
	public:
		explicit Scope(Stage stage) : stage(stage), start(Enabled() ? Now() : 0) {}
		~Scope()
		{
			if (start)
			{
				uiEvents[nextEvent % uiEvents.size()] = { stage, start, Now() };
				nextEvent++;
			}
		}
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;

	private:
		Stage stage;
		std::int64_t start;
	};

	struct Connection
	{
		std::int64_t accepted = 0, ready = 0, parsed = 0, jsonParsed = 0;
		std::int64_t dispatchBegin = 0, dispatchEnd = 0, dispatchNs = 0, serializeNs = 0;
		std::int64_t sendBegin = 0, enqueued = 0, firstWritten = 0, lastWritten = 0, closed = 0;
		std::int64_t firstId = -1, lastId = -1, rpcCount = 0;
		std::int64_t requestBytes = 0, responseBytes = 0, writtenBytes = 0, status = 0;
		std::int64_t queuedBytes = 0, immediateFlush = 0;
	};

	inline void Emit(const Connection& trace)
	{
		QJsonObject out;
		auto number = [&](const char* name, std::int64_t value) { out[name] = qint64(value); };
		number("accepted_ns", trace.accepted);
		number("ready_ns", trace.ready);
		number("parsed_ns", trace.parsed);
		number("json_parsed_ns", trace.jsonParsed);
		number("dispatch_begin_ns", trace.dispatchBegin);
		number("dispatch_end_ns", trace.dispatchEnd);
		number("dispatch_ns", trace.dispatchNs);
		number("serialize_ns", trace.serializeNs);
		number("send_begin_ns", trace.sendBegin);
		number("enqueued_ns", trace.enqueued);
		number("first_written_ns", trace.firstWritten);
		number("last_written_ns", trace.lastWritten);
		number("closed_ns", trace.closed);
		number("first_id", trace.firstId);
		number("last_id", trace.lastId);
		number("rpc_count", trace.rpcCount);
		number("request_bytes", trace.requestBytes);
		number("response_bytes", trace.responseBytes);
		number("written_bytes", trace.writtenBytes);
		number("status", trace.status);
		number("queued_bytes", trace.queuedBytes);
		number("immediate_flush", trace.immediateFlush);

		const auto oldest = nextEvent > uiEvents.size() ? nextEvent - uiEvents.size() : 0;
		number("lost_ui_events", oldest > drainedEvent ? oldest - drainedEvent : 0);
		QJsonArray events;
		for (auto i = std::max(oldest, drainedEvent); i < nextEvent; i++)
		{
			const auto& event = uiEvents[i % uiEvents.size()];
			events.append(QJsonArray{qint64(i), QString::fromLatin1(names[event.stage]), qint64(event.start), qint64(event.end)});
		}
		drainedEvent = nextEvent;
		out["ui"] = events;
		const QByteArray line = QJsonDocument(out).toJson(QJsonDocument::Compact);
		std::fprintf(stderr, "MCP_TIMING %s\n", line.constData());
	}
}
