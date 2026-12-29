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

		enum GbufferStage : std::size_t
		{
			GbufferRequire, GbufferClear, GbufferColor, GbufferMask, GbufferGeometry,
			GbufferAuxiliary, GbufferCacheStore, GbufferCacheRestore, GbufferCapture, GbufferCount
		};
		static constexpr const char* gbufferNames[GbufferCount] = {
			"require", "clear", "color", "scene_mask", "geometry_mrt", "auxiliary",
			"cache_store", "cache_restore", "capture"
		};
		enum GbufferDraw : std::size_t { ColorDraw, MaskDraw, GeometryDraw, AuxiliaryDraw, DrawCount };
		static constexpr const char* gbufferDrawNames[DrawCount] = {
			"color", "scene_mask", "geometry_mrt", "auxiliary"
		};
		std::array<std::int64_t, GbufferCount> gbufferElapsed{};
		std::array<std::uint64_t, DrawCount> gbufferDraws{};
		std::uint64_t gbufferCalls = 0, gbufferCacheHits = 0, gbufferExplicitClears = 0;

		enum EnvironmentStage : std::size_t { Environment, Ground, Clouds, Reset, CloudPreFlush, CloudPostFlush, EnvironmentCount };
		static constexpr const char* environmentNames[EnvironmentCount] = {"environment", "ground", "clouds", "reset", "cloud_pre_flush", "cloud_post_flush"};

		struct EnvironmentDrawStats
		{
			std::uint64_t requests = 0, rejected = 0, drawCalls = 0, triangles = 0;
			std::int64_t buffer = 0;
		};
		struct WorldStats
		{
			std::uint64_t lists = 0, scanned = 0, eligible = 0, replayed = 0, shapes = 0, groundDraws = 0, cloudDraws = 0;
			EnvironmentDrawStats ground, cloud;
			std::array<std::int64_t, EnvironmentCount> environmentNs{};
			std::array<std::uint64_t, EnvironmentCount> environmentCalls{};
			std::int64_t listNs = 0, timelineNs = 0, worldNs = 0;
		};
		std::array<WorldStats, DrawCount> worldStats{};

		class WorldClock
		{
		public:
			WorldClock() : profile(active && active->gbufferActive && !active->worldActive && active->worldDraw < DrawCount ? active : nullptr)
			{
				if (profile)
				{
					profile->worldActive = true;
					start = std::chrono::steady_clock::now();
				}
			}
			~WorldClock()
			{
				if (profile)
				{
					profile->worldStats[profile->worldDraw].worldNs += Elapsed(start);
					profile->worldActive = false;
					profile->worldDraw = DrawCount;
				}
			}
			WorldClock(const WorldClock&) = delete;
			WorldClock& operator=(const WorldClock&) = delete;
			static WorldStats* Current()
			{
				return active && active->worldActive ? &active->worldStats[active->worldDraw] : nullptr;
			}
			static std::int64_t Elapsed(std::chrono::steady_clock::time_point start)
			{
				return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
			}
			static void EnvironmentBuffers(std::int64_t ground, std::int64_t cloud)
			{
				if (auto* stats = Current())
				{
					stats->ground.buffer = ground;
					stats->cloud.buffer = cloud;
				}
			}
			static EnvironmentDrawStats* EnvironmentBuffer(std::int64_t id)
			{
				if (auto* stats = Current())
				{
					if (id > 0 && id == stats->ground.buffer) return &stats->ground;
					if (id > 0 && id == stats->cloud.buffer) return &stats->cloud;
				}
				return nullptr;
			}
			static void Shape()
			{
				if (auto* stats = Current())
					++stats->shapes;
			}
		private:
			RenderPassProfile* profile;
			std::chrono::steady_clock::time_point start;
		};

		class EnvironmentClock
		{
		public:
			explicit EnvironmentClock(EnvironmentStage stage) : stats(WorldClock::Current()), stage(stage)
			{
				if (stats)
				{
					++stats->environmentCalls[stage];
					start = std::chrono::steady_clock::now();
				}
			}
			~EnvironmentClock() { if (stats) stats->environmentNs[stage] += WorldClock::Elapsed(start); }
			EnvironmentClock(const EnvironmentClock&) = delete;
			EnvironmentClock& operator=(const EnvironmentClock&) = delete;
			static void GroundDraw() { if (auto* stats = WorldClock::Current()) ++stats->groundDraws; }
			static void CloudDraw() { if (auto* stats = WorldClock::Current()) ++stats->cloudDraws; }
		private:
			WorldStats* stats;
			EnvironmentStage stage;
			std::chrono::steady_clock::time_point start;
		};

		class WorldListClock
		{
		public:
			WorldListClock() : stats(WorldClock::Current())
			{
				if (stats)
				{
					++stats->lists;
					start = std::chrono::steady_clock::now();
				}
			}
			~WorldListClock() { if (stats) stats->listNs += WorldClock::Elapsed(start); }
			WorldListClock(const WorldListClock&) = delete;
			WorldListClock& operator=(const WorldListClock&) = delete;
			void Scan() { if (stats) ++stats->scanned; }
			class TimelineClock
			{
			public:
				TimelineClock(WorldStats* stats, bool replay) : stats(stats)
				{
					if (stats)
					{
						++(replay ? stats->replayed : stats->eligible);
						start = std::chrono::steady_clock::now();
					}
				}
				~TimelineClock() { if (stats) stats->timelineNs += WorldClock::Elapsed(start); }
				TimelineClock(const TimelineClock&) = delete;
				TimelineClock& operator=(const TimelineClock&) = delete;
			private:
				WorldStats* stats;
				std::chrono::steady_clock::time_point start;
			};
			WorldStats* stats;
		private:
			std::chrono::steady_clock::time_point start;
		};

		class GbufferClock
		{
		public:
			GbufferClock() : profile(active && active->depth == 1 && !active->gbufferActive ? active : nullptr)
			{
				if (profile)
				{
					profile->gbufferActive = true;
					++profile->gbufferCalls;
					last = std::chrono::steady_clock::now();
				}
			}
			~GbufferClock()
			{
				if (profile)
				{
					Mark(GbufferCapture);
					profile->gbufferActive = false;
				}
			}
			GbufferClock(const GbufferClock&) = delete;
			GbufferClock& operator=(const GbufferClock&) = delete;

			void Mark(GbufferStage stage)
			{
				if (!profile)
					return;
				auto now = std::chrono::steady_clock::now();
				profile->gbufferElapsed[stage] += std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count();
				last = now;
			}
			void Draw(GbufferDraw draw)
			{
				if (profile)
				{
					++profile->gbufferDraws[draw];
					profile->worldDraw = draw;
				}
			}
			void CacheHit()
			{
				if (profile)
					++profile->gbufferCacheHits;
			}
			static void NoteClear()
			{
				if (active && active->depth == 1 && active->gbufferActive)
					++active->gbufferExplicitClears;
			}

		private:
			RenderPassProfile* profile;
			std::chrono::steady_clock::time_point last;
		};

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
		bool gbufferActive = false;
		bool worldActive = false;
		GbufferDraw worldDraw = DrawCount;
		std::array<std::int64_t, Count> elapsed{};
		std::array<StorageStats, Count + 1> storage{};
		StorageStats pendingStorage;
		unsigned depth = 0;
	};
}
