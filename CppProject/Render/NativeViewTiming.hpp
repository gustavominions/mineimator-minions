#pragma once

#include "RenderPassProfile.hpp"
#include "Diagnostics.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtGlobal>

namespace CppProject::NativeViewTiming
{
	using Profile = RenderPassProfile;
	inline bool Enabled()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_VIEW_TIMING") == 1;
		return enabled;
	}
	inline qint64 Now()
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	struct Event
	{
		qint64 begin = 0, end = 0;
		int kind = 0, role = 0, renderer = -1, width = 0, height = 0;
		std::uint64_t pointPasses = 0, multiviewPasses = 0;
		std::array<double, Profile::Count> stages{};
		std::array<Profile::StorageStats, Profile::Count + 1> storage{};
		std::array<Profile::StorageEntry, Profile::storageEntryLimit> storageEntries{};
		std::size_t storageEntryCount = 0;
		std::uint64_t storageEntriesLost = 0;
	};

	struct Ring
	{
		std::array<Event, 4096> events;
		std::size_t head = 0, count = 0;
		qint64 lost = 0;
	};
	inline Ring& Buffer()
	{
		static Ring ring;
		return ring;
	}

	inline void Push(const Event& event)
	{
		auto& ring = Buffer();
		ring.events[ring.head] = event;
		ring.head = (ring.head + 1) % ring.events.size();
		if (ring.count < ring.events.size()) ++ring.count;
		else ++ring.lost;
	}

	template <typename Draw>
	inline void View(int kind, int role, int renderer, int width, int height, Draw&& draw)
	{
		Event event;
		event.kind = kind;
		event.role = role;
		event.renderer = renderer;
		event.width = width;
		event.height = height;
		Profile profile(true, true);
		event.begin = Now();
		draw();
		event.end = Now();
		profile.Stop();
		event.pointPasses = profile.pointShadowPasses;
		event.multiviewPasses = profile.pointMultiviewPasses;
		for (std::size_t i = 0; i < Profile::Count; ++i)
			event.stages[i] = profile.Milliseconds(Profile::Stage(i));
		for (std::size_t i = 0; i <= Profile::Count; ++i)
			event.storage[i] = profile.Storage(i);
		event.storageEntryCount = profile.storageEntryCount;
		event.storageEntriesLost = profile.storageEntriesLost;
		for (std::size_t i = 0; i < event.storageEntryCount; ++i)
			event.storageEntries[i] = profile.storageEntries[i];
		Push(event);
	}

	template <typename Draw>
	inline void GuiDraw(Draw&& draw)
	{
		if (!Enabled())
		{
			draw();
			return;
		}
		Event event;
		event.begin = Now();
		draw();
		event.end = Now();
		Push(event);
	}

	inline void Drain()
	{
		if (!Enabled())
			return;
		auto& ring = Buffer();
		if (!ring.count)
			return;
		auto first = (ring.head + ring.events.size() - ring.count) % ring.events.size();
		QJsonArray batch;
		for (std::size_t i = 0; i < ring.count; ++i)
		{
			const auto& event = ring.events[(first + i) % ring.events.size()];
			QJsonObject item{{"begin_ns", event.begin}, {"end_ns", event.end},
				{"kind", event.kind}, {"role", event.role}, {"renderer", event.renderer},
				{"width", event.width}, {"height", event.height}};
			if (event.kind != 0)
			{
				QJsonObject stages;
				Profile::StorageStats total;
				for (std::size_t s = 0; s < Profile::Count; ++s)
					stages[Profile::names[s]] = event.stages[s];
				for (const auto& storage : event.storage) total.Add(storage);
				item["passes_ms"] = stages;
				item["storage_updates"] = qint64(total.updates);
				item["storage_bytes"] = qint64(total.requestedBytes);
				item["storage_cpu_ms"] = total.nanoseconds / 1000000.0;
				item["point_passes"] = qint64(event.pointPasses);
				item["multiview_passes"] = qint64(event.multiviewPasses);
				item["storage_entries_lost"] = qint64(event.storageEntriesLost);
				QJsonArray entries;
				for (std::size_t j = 0; j < event.storageEntryCount; ++j)
				{
					const auto& entry = event.storageEntries[j];
					entries.append(QJsonArray{entry.stage < Profile::Count ? Profile::names[entry.stage] : "outside",
						entry.width, entry.height, entry.format, entry.depthBuffer, entry.depthOnly,
						qint64(entry.stats.updates), qint64(entry.stats.requestedBytes), qint64(entry.stats.nanoseconds)});
				}
				item["storage_entries"] = entries;
			}
			batch.append(item);
			if (batch.size() == 128 || i + 1 == ring.count)
			{
				QJsonObject report{{"lost", ring.lost}, {"events", batch}};
				ring.lost = 0;
				Diagnostics::LogInfo("Native view timing: " + QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Compact)));
				batch = QJsonArray();
			}
		}
		ring.count = 0;
	}
}
