#pragma once

#include <QElapsedTimer>
#include <QtGlobal>
#include <array>
#include <cstddef>

namespace CppProject::PackReloadProfile
{
	enum class Part
	{
		Action, LoadStart, RenderTextures, Unzip, Model, Blocks, BlockJson, BlockModels,
		BlockDiffuse, BlockMaterial, BlockNormal, Items, ItemDiffuse, ItemMaterial, ItemNormal,
		Particles, Misc, CacheSnapshot, Done, Colors, Upload, Rebind, Next, Unknown, Count
	};
	enum class Counter { ModelEntries, ModelSources, ModelDefaults, BlockEntries, ItemEntries, Count };

	inline constexpr const char* partNames[] = {
		"action", "load_start", "render_textures", "unzip", "model", "blocks", "block_json", "block_models",
		"block_diffuse", "block_material", "block_normal", "items", "item_diffuse", "item_material", "item_normal",
		"particles", "misc", "cache_snapshot_enqueue", "done", "colors", "page_upload", "rebind", "next", "unknown"
	};
	inline constexpr const char* counterNames[] = {
		"model_entries", "model_sources", "model_defaults", "block_entries", "item_entries"
	};
	inline constexpr auto parts = static_cast<std::size_t>(Part::Count);
	inline constexpr auto counters = static_cast<std::size_t>(Counter::Count);
	static_assert(sizeof(partNames)/sizeof(*partNames)==parts);
	static_assert(sizeof(counterNames)/sizeof(*counterNames)==counters);

	struct Scope;
	inline Scope* top = nullptr;
	inline bool enabled = false;
	inline qint64 target = 0;
	inline qint64 rootNs = 0;
	inline std::array<qint64,parts> inclusive{}, exclusive{}, calls{};
	inline std::array<qint64,counters> inventory{};
	enum class Activity { Work, UiStep, UiDraw, Submit, Present, EndFrame, TimerGap, Count };
	inline constexpr const char* activityNames[] = {"work","ui_step","ui_draw","submit","present","end_frame","timer_gap"};
	inline constexpr std::size_t activities=static_cast<std::size_t>(Activity::Count);
	inline constexpr const char* intervalNames[]={"popup_enter","load_to_ready","ready_to_next","next_to_fixture"};
	inline QElapsedTimer episode;
	inline std::array<qint64,3> milestones{};
	inline std::array<std::array<qint64,activities>,4> durations{};
	inline std::array<qint64,activities> activityCalls{};
	inline qint64 timerStart=-1, requestedTimerNs=0, episodeWall=0;
	inline bool activityOpen=false, timingValid=true;

	inline void Record(Activity activity,qint64 begin,qint64 end)
	{
		if(begin<0 || end<begin){timingValid=false;return;}
		const auto col=static_cast<std::size_t>(activity);
		++activityCalls[col];
		qint64 at=begin;
		for(std::size_t k=0;k<milestones.size();++k)
		{
			const qint64 boundary=milestones[k];
			if(boundary<0 || boundary>=end){durations[k][col]+=end-at;return;}
			if(boundary>at){durations[k][col]+=boundary-at;at=boundary;}
		}
		durations.back()[col]+=end-at;
	}

	inline void Mark(std::size_t which,qint64 resource)
	{
		if(!enabled || resource!=target)return;
		if(milestones[which]>=0 || (which>0 && milestones[which-1]<0)){timingValid=false;return;}
		milestones[which]=episode.nsecsElapsed();
	}

	inline void TimerScheduled(int delay)
	{
		if(!enabled)return;
		if(timerStart>=0 || activityOpen || top){timingValid=false;return;}
		timerStart=episode.nsecsElapsed();
		requestedTimerNs+=qint64(delay)*1000000;
	}

	inline void TimerWake()
	{
		if(!enabled || timerStart<0)return;
		Record(Activity::TimerGap,timerStart,episode.nsecsElapsed());
		timerStart=-1;
	}

	struct ActivityScope
	{
		explicit ActivityScope(Activity activity):activity(activity)
		{
			if(!enabled)return;
			if(activityOpen || top || timerStart>=0){timingValid=false;return;}
			activityOpen=true;begin=episode.nsecsElapsed();
		}
		~ActivityScope()
		{
			if(begin<0)return;
			Record(activity,begin,episode.nsecsElapsed());activityOpen=false;
		}
		ActivityScope(const ActivityScope&)=delete;
		ActivityScope& operator=(const ActivityScope&)=delete;
	private:
		Activity activity;
		qint64 begin=-1;
	};

	inline bool Reset(qint64 resource)
	{
		if (enabled || top)
			return false;
		target = resource;
		rootNs = 0;
		inclusive.fill(0);
		exclusive.fill(0);
		calls.fill(0);
		inventory.fill(0);
		milestones.fill(-1);for(auto& row:durations)row.fill(0);
		activityCalls.fill(0);timerStart=-1;requestedTimerNs=0;episodeWall=0;
		activityOpen=false;timingValid=true;episode.start();
		enabled = true;
		return true;
	}

	inline bool Stop()
	{
		if (!enabled || top || activityOpen || timerStart>=0 || !timingValid)
			return false;
		episodeWall=episode.nsecsElapsed();
		enabled = false;
		return true;
	}

	inline void Add(qint64 resource, Counter counter, qint64 amount)
	{
		if (enabled && resource == target)
			inventory[static_cast<std::size_t>(counter)] += amount;
	}

	struct Scope
	{
		Scope(Part part, qint64 resource) : part(part), active(enabled && resource==target)
		{
			if (active)
			{
				if(activityOpen || timerStart>=0)timingValid=false;
				parent = top;
				if(part==Part::LoadStart)Mark(0,resource);
				begin=episode.nsecsElapsed();
				top = this;
				timer.start();
			}
		}

		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;

		~Scope()
		{
			if (!active)
				return;
			const qint64 ns = timer.nsecsElapsed();
			const auto index = static_cast<std::size_t>(part);
			inclusive[index] += ns;
			exclusive[index] += ns-childNs;
			++calls[index];
			top = parent;
			if (parent)
				parent->childNs += ns;
			else
			{
				if(part==Part::Next)Mark(2,target);
				Record(Activity::Work,begin,episode.nsecsElapsed());
				rootNs += ns;
			}
		}

	private:
		Part part;
		bool active;
		Scope* parent = nullptr;
		qint64 childNs = 0, begin = -1;
		QElapsedTimer timer;
	};
}
