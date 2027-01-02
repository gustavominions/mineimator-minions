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
			if (enabled)
			{
				sceneSerial = ++sceneSequence;
				sceneProbe = true;
			}
		}
		~RenderPassProfile() { Stop(); }
		void Stop()
		{
			if (capturing)
			{
				if (sceneSerial)
				{
					std::fprintf(stderr,"SCENE_GEOMETRY_PROFILE serial=%llu diagnostic=%d vertex_size=%llu index_size=%llu bend_size=%llu\n",
						static_cast<unsigned long long>(sceneSerial),int(SceneCandidate()),
						static_cast<unsigned long long>(sceneVertexSize),static_cast<unsigned long long>(sceneIndexSize),
						static_cast<unsigned long long>(sceneBendSize));
					if(sceneProbe)
						for(std::size_t stage=0;stage<=Count;++stage)
						{
							std::fprintf(stderr,"SCENE_GEOMETRY_STAGE serial=%llu stage=%s",static_cast<unsigned long long>(sceneSerial),
								stage==Count?"outside_render_high":names[stage]);
							for(std::size_t k=0;k<SceneCount;++k)
								std::fprintf(stderr," %s=%llu",sceneNames[k],static_cast<unsigned long long>(scene[stage][k]));
							std::fputc('\n',stderr);
						}
					std::fflush(stderr);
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

		enum SceneField : std::size_t
		{
			DirectDraws,DirectObjects,DirectVertices,DirectIndices,DirectBendVertices,
			InstancedDraws,InstancedObjects,InstancedVertices,InstancedIndices,InstancedBendVertices,
			MergedDraws,MergedObjects,MergedVertices,MergedIndices,MergedBendVertices,
			RejectedObjects,RejectedVertices,RejectedIndices,RejectedBendVertices,RejectedDeformedObjects,RejectedDeformedIndices,
			UnmatchedMerged,UnionCulledObjects,UnionCulledVertices,UnionCulledIndices,
			InstanceCulledObjects,InstanceCulledVertices,InstanceCulledIndices,DirectNotSubmitted,
			ListCalls,ListRows,ListVisible,TransparentRows,
			ClassRigidIndices,ClassWindIndices,ClassBendIndices,ClassUnknownIndices,ClassWaveIndices,
			ClassRejectedRigidIndices,ClassRejectedWindIndices,ClassRejectedBendIndices,ClassRejectedUnknownIndices,ClassRejectedWaveIndices,
			MergedCreated,MergedCreateNs,MergedIdRuns,MergedSingletonRuns,HomogeneousDraws,HomogeneousObjects,HomogeneousDuplicateVertices,HomogeneousDuplicateIndices,HomogeneousEligibleDraws,HomogeneousEligibleObjects,HomogeneousEligibleDuplicateVertices,HomogeneousEligibleDuplicateIndices,HomogeneousEligibleCreated,HomogeneousProbeNs,
			ContentIdRuns,ContentSingletonRuns,ContentDistinctEqualAdjacent,ContentCompareCalls,ContentCompareRequestedBytes,ContentHomogeneousDraws,ContentHomogeneousObjects,ContentDuplicateVertices,ContentDuplicateIndices,ContentEligibleDraws,ContentEligibleObjects,ContentEligibleDuplicateVertices,ContentEligibleDuplicateIndices,ContentEligibleCreated,ContentProbeNs,ColdResetCalls,ColdResetBad,ColdResetBytes,ColdResetNs,NativeContentDraws,NativeContentObjects,NativeContentVertices,NativeContentIndices,SceneCount
		};
		static constexpr const char* sceneNames[SceneCount] = {
			"direct_draws","direct_objects","direct_vertices","direct_indices","direct_bend_vertices",
			"instanced_draws","instanced_objects","instanced_vertices","instanced_indices","instanced_bend_vertices",
			"merged_draws","merged_objects","merged_vertices","merged_indices","merged_bend_vertices",
			"rejected_objects","rejected_vertices","rejected_indices","rejected_bend_vertices","rejected_deformed_objects","rejected_deformed_indices",
			"unmatched_merged","union_culled_objects","union_culled_vertices","union_culled_indices",
			"instance_culled_objects","instance_culled_vertices","instance_culled_indices","direct_not_submitted",
			"list_calls","list_rows","list_visible","transparent_rows",
			"class_rigid_indices","class_wind_indices","class_bend_indices","class_unknown_indices","class_wave_indices",
			"class_rejected_rigid_indices","class_rejected_wind_indices","class_rejected_bend_indices","class_rejected_unknown_indices","class_rejected_wave_indices",
			"merged_created","merged_create_ns","merged_id_runs","merged_singleton_runs","homogeneous_draws","homogeneous_objects","homogeneous_duplicate_vertices","homogeneous_duplicate_indices","homogeneous_eligible_draws","homogeneous_eligible_objects","homogeneous_eligible_duplicate_vertices","homogeneous_eligible_duplicate_indices","homogeneous_eligible_created","homogeneous_probe_ns",
			"content_id_runs","content_singleton_runs","content_distinct_equal_adjacent","content_compare_calls","content_compare_requested_bytes","content_homogeneous_draws","content_homogeneous_objects","content_duplicate_vertices","content_duplicate_indices","content_eligible_draws","content_eligible_objects","content_eligible_duplicate_vertices","content_eligible_duplicate_indices","content_eligible_created","content_probe_ns","cold_reset_calls","cold_reset_bad","cold_reset_bytes","cold_reset_ns","native_content_draws","native_content_objects","native_content_vertices","native_content_indices"
		};
		static bool SceneEnabled() { return active && active->sceneProbe; }
		static std::uint64_t SceneSerial() { return SceneEnabled()?active->sceneSerial:0; }
		static bool SceneCandidate(){const auto i=(SceneSerial()-1)%9+1;return SceneEnabled()&&(i==2||i==3||i==5||i==7||i==8);}
		static bool SceneCold(){return SceneEnabled()&&(SceneSerial()-1)%9<4;}
		static void SceneLayout(std::size_t vertex,std::size_t index,std::size_t bend)
		{
			if(SceneEnabled())
			{
				active->sceneVertexSize=vertex;
				active->sceneIndexSize=index;
				active->sceneBendSize=bend;
			}
		}
		static void SceneDraw(SceneField first,std::uint64_t objects,std::uint64_t vertices,std::uint64_t indices,bool hasBend)
		{
			if(!SceneEnabled())return;
			auto& values=active->ScenePending();
			++values[first];values[first+1]+=objects;values[first+2]+=vertices;values[first+3]+=indices;
			if(hasBend)values[first+4]+=vertices;
		}
		static void SceneRejected(std::uint64_t objects,std::uint64_t vertices,std::uint64_t indices,bool hasBend,
			std::uint64_t deformedObjects,std::uint64_t deformedIndices)
		{
			if(!SceneEnabled())return;
			auto& values=active->ScenePending();
			values[RejectedObjects]+=objects;values[RejectedVertices]+=vertices;values[RejectedIndices]+=indices;
			if(hasBend)values[RejectedBendVertices]+=vertices;
			values[RejectedDeformedObjects]+=deformedObjects;values[RejectedDeformedIndices]+=deformedIndices;
		}
		static void SceneClassified(const std::uint64_t* all,const std::uint64_t* rejected)
		{
			if(!SceneEnabled())return;
			auto& values=active->ScenePending();
			for(std::size_t i=0;i<5;++i)
			{
				values[ClassRigidIndices+i]+=all[i];
				values[ClassRejectedRigidIndices+i]+=rejected[i];
			}
		}
		static void SceneCulled(SceneField first,std::uint64_t objects,std::uint64_t vertices,std::uint64_t indices)
		{
			if(!SceneEnabled())return;
			auto& values=active->ScenePending();
			values[first]+=objects;values[first+1]+=vertices;values[first+2]+=indices;
		}
		static void SceneAdd(SceneField field,std::uint64_t value)
		{
			if(SceneEnabled())active->ScenePending()[field]+=value;
		}
		static void SceneIncrement(SceneField field)
		{
			if(SceneEnabled())++active->ScenePending()[field];
		}
		static void SceneList(std::uint64_t rows,std::uint64_t visible,std::uint64_t transparent)
		{
			if(!SceneEnabled())return;
			auto& values=active->ScenePending();
			++values[ListCalls];values[ListRows]+=rows;values[ListVisible]+=visible;values[TransparentRows]+=transparent;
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
			for(std::size_t k=0;k<SceneCount;++k)scene[stage][k]+=pendingScene[k];
			pendingScene={};
		}

		using SceneValues=std::array<std::uint64_t,SceneCount>;
		SceneValues& ScenePending(){return depth?pendingScene:scene[Count];}
		inline static thread_local std::uint64_t sceneSequence=0;
		std::uint64_t sceneSerial=0,sceneVertexSize=0,sceneIndexSize=0,sceneBendSize=0;
		bool sceneProbe=false;
		std::array<SceneValues,Count+1> scene{};
		SceneValues pendingScene{};
		inline static thread_local RenderPassProfile* active = nullptr;
		RenderPassProfile* previous;
		bool capturing = true;
		std::array<std::int64_t, Count> elapsed{};
		std::array<StorageStats, Count + 1> storage{};
		StorageStats pendingStorage;
		unsigned depth = 0;
	};
}
