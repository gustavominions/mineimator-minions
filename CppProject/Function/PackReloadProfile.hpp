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
		enabled = true;
		return true;
	}

	inline bool Stop()
	{
		if (!enabled || top)
			return false;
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
				parent = top;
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
				rootNs += ns;
		}

	private:
		Part part;
		bool active;
		Scope* parent = nullptr;
		qint64 childNs = 0;
		QElapsedTimer timer;
	};
}
