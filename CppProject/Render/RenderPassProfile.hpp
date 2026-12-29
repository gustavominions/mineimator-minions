#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace CppProject
{
	class RenderPassProfile
	{
	public:
		enum Stage : std::size_t
		{
			Setup, Jitter, Prepasses, Gbuffers, Shadows, IndirectSsao, Lighting,
			Atmosphere, Effects, SampleOutput, ResolvePost, Count
		};

		static constexpr const char* names[Count] = {
			"setup", "jitter", "prepasses", "gbuffers", "shadows", "indirect_ssao",
			"lighting", "atmosphere", "effects", "sample_output", "resolve_post"
		};

		explicit RenderPassProfile(bool enabled) : previous(active)
		{
			active = enabled ? this : nullptr;
		}
		~RenderPassProfile() { Stop(); }
		void Stop()
		{
			if (capturing)
			{
				active = previous;
				capturing = false;
			}
		}
		RenderPassProfile(const RenderPassProfile&) = delete;
		RenderPassProfile& operator=(const RenderPassProfile&) = delete;

		double Milliseconds(Stage stage) const { return elapsed[stage] / 1000000.0; }

		static void PointShadowPass(bool multiview)
		{
			if (active)
			{
				active->pointShadowPasses++;
				if (multiview)
					active->pointMultiviewPasses++;
			}
		}
		std::uint64_t pointShadowPasses = 0, pointMultiviewPasses = 0;

		struct StorageStats
		{
			std::uint64_t updates = 0, requestedBytes = 0;
			std::int64_t nanoseconds = 0;

			void Add(const StorageStats& other)
			{
				updates += other.updates;
				requestedBytes += other.requestedBytes;
				nanoseconds += other.nanoseconds;
			}
		};

		const StorageStats& Storage(std::size_t stage) const { return storage[stage]; }

		struct DrawStats
		{
			std::int64_t calls = 0, triangles = 0, worldPasses = 0;
		};
		const DrawStats& Draws(Stage stage) const { return draws[stage]; }

		class StorageClock
		{
		public:
			StorageClock() : profile(active)
			{
				if (profile)
					start = std::chrono::steady_clock::now();
			}
			~StorageClock()
			{
				if (profile && requested)
				{
					auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
						std::chrono::steady_clock::now() - start).count();
					StorageStats event{1, bytes, elapsed};
					(profile->depth ? profile->pendingStorage : profile->storage[Count]).Add(event);
				}
			}
			StorageClock(const StorageClock&) = delete;
			StorageClock& operator=(const StorageClock&) = delete;

			bool Enabled() const { return profile != nullptr; }
			void Request(std::uint64_t size) { bytes = size; requested = true; }

		private:
			RenderPassProfile* profile;
			bool requested = false;
			std::uint64_t bytes = 0;
			std::chrono::steady_clock::time_point start;
		};

		class Clock
		{
		public:
			Clock() : profile(active)
			{
				if (profile && profile->depth++ == 0)
				{
					outer = true;
					last = std::chrono::steady_clock::now();
				}
			}
			~Clock()
			{
				if (profile && --profile->depth == 0)
					profile->FinishStorage(Count);
			}
			Clock(const Clock&) = delete;
			Clock& operator=(const Clock&) = delete;

			bool Enabled() const { return outer; }
			void DrawBaseline(std::int64_t calls, std::int64_t triangles, std::int64_t worldPasses)
			{
				lastDraws = { calls, triangles, worldPasses };
			}
			void MarkDraws(Stage stage, std::int64_t calls, std::int64_t triangles, std::int64_t worldPasses)
			{
				auto& stats = profile->draws[stage];
				stats.calls += calls - lastDraws.calls;
				stats.triangles += triangles - lastDraws.triangles;
				stats.worldPasses += worldPasses - lastDraws.worldPasses;
				DrawBaseline(calls, triangles, worldPasses);
			}

			void Mark(Stage stage)
			{
				if (!outer)
					return;
				auto now = std::chrono::steady_clock::now();
				profile->elapsed[stage] += std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count();
				profile->FinishStorage(stage);
				last = now;
			}

		private:
			RenderPassProfile* profile;
			bool outer = false;
			DrawStats lastDraws;
			std::chrono::steady_clock::time_point last;
		};

	private:
		void FinishStorage(std::size_t stage)
		{
			storage[stage].Add(pendingStorage);
			pendingStorage = {};
		}

		inline static thread_local RenderPassProfile* active = nullptr;
		RenderPassProfile* previous;
		bool capturing = true;
		std::array<std::int64_t, Count> elapsed{};
		std::array<DrawStats, Count> draws{};
		std::array<StorageStats, Count + 1> storage{};
		StorageStats pendingStorage;
		unsigned depth = 0;
	};
}
