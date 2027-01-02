#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>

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
			if(enabled)compactSerial=++compactSequence;
		}
		~RenderPassProfile() { Stop(); }
		void Stop()
		{
			if (capturing)
			{
				if(compactSerial)
				{
					std::fprintf(stderr,"SCENE_COMPACT serial=%llu candidate=%d cold=%d warmup=%d\n",static_cast<unsigned long long>(compactSerial),int(Candidate()),int(Cold()),int(Warmup()));
					for(std::size_t stage=0;stage<=Count;++stage)
					{
						std::fprintf(stderr,"SCENE_COMPACT_STAGE serial=%llu stage=%s",static_cast<unsigned long long>(compactSerial),stage==Count?"outside_render_high":names[stage]);
						for(std::size_t f=0;f<CompactCount;++f)std::fprintf(stderr," %s=%llu",compactNames[f],static_cast<unsigned long long>(compact[stage][f]));
						std::fprintf(stderr,"\n");
					}
				}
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

		enum CompactField : std::size_t { ResetCalls,ResetEvictedBatches,ResetEvictedBytes,ResetNs,ResetBad,ResetDeferredDeleted,ScratchReleased,DirectDraws,DirectIndices,InstancedDraws,InstancedIndices,MergedDraws,OriginalMergedIndices,ActualMergedIndices,MergedObjects,BendMergedDraws,CacheCreated,CacheReused,ProofAttempts,ProofIndices,PrepNs,ProofNs,StrictIndices,OmitMatchedIndices,StateRejectedIndices,CompactDraws,CompactIndices,CompactRemoved,AllOmittedFallback,InvalidSourceFallback,ScratchCreated,ScratchAllocNs,MapNs,PackNs,UnmapNs,BindVerifyNs,RestoreNs,ScratchFailures,BindingRestores,OpaqueCompact,AlphaCompact,StateVerifyNs,PlanNs,SpanRuns,MultiSpanBatches,MultiSpanPotential,SingleSpanBatches,NonzeroOffsetDraws,CompactCount };
		static constexpr const char* compactNames[CompactCount]={"reset_calls","reset_evicted_batches","reset_evicted_bytes","reset_ns","reset_bad","reset_deferred_deleted","scratch_released","direct_draws","direct_indices","instanced_draws","instanced_indices","merged_draws","original_merged_indices","actual_merged_indices","merged_objects","bend_merged_draws","cache_created","cache_reused","proof_attempts","proof_indices","prep_ns","proof_ns","strict_indices","omit_matched_indices","state_rejected_indices","compact_draws","compact_indices","compact_removed","all_omitted_fallback","invalid_source_fallback","scratch_created","scratch_alloc_ns","map_ns","pack_ns","unmap_ns","bind_verify_ns","restore_ns","scratch_failures","binding_restores","opaque_compact","alpha_compact","state_verify_ns","plan_ns","span_runs","multi_span_batches","multi_span_potential","single_span_batches","nonzero_offset_draws"};
		static std::uint64_t CompactSerial(){return active?active->compactSerial:0;}
		static bool CompactCandidate(){return active&&active->Candidate();}
		static bool CompactCold(){return active&&active->Cold();}
		static void CompactAdd(CompactField field,std::uint64_t amount=1)
		{
			if(active)(active->depth?active->pendingCompact:active->compact[Count])[field]+=amount;
		}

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
			for(std::size_t f=0;f<CompactCount;++f)compact[stage][f]+=pendingCompact[f];
			pendingCompact={};
		}

		using CompactValues=std::array<std::uint64_t,CompactCount>;
		inline static thread_local std::uint64_t compactSequence=0;
		std::uint64_t compactSerial=0;
		bool Candidate()const{if(!compactSerial)return false;const auto i=(compactSerial-1)%9;return i==1||i==2||i==4||i==6||i==7;}
		bool Cold()const{return compactSerial&&(compactSerial-1)%9<4;}
		bool Warmup()const{return compactSerial&&(compactSerial-1)%9==4;}
		std::array<CompactValues,Count+1> compact{};
		CompactValues pendingCompact{};
		inline static thread_local RenderPassProfile* active = nullptr;
		RenderPassProfile* previous;
		bool capturing = true;
		std::array<std::int64_t, Count> elapsed{};
		std::array<StorageStats, Count + 1> storage{};
		StorageStats pendingStorage;
		unsigned depth = 0;
	};
}
