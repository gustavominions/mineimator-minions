#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace CppProject
{
	enum class ExportPhase { Idle, Starting, Running, Succeeded, Failed, Cancelled };

	struct ExportPlan
	{
		double startFrame, endFrame, tempo, fps;
		int64_t width, height;
		std::optional<int64_t> bitrate;
		std::string renderer;
		bool includeAudio, removeBackground, watermark;
		std::optional<int> pngCompression;
	};

	struct ExportJob
	{
		uint64_t id = 0;
		uint64_t frames = 0;
		uint64_t total = 0;
		uint64_t skippedFrames = 0;
		bool resumeExisting = false;
		bool resumeReplayFrame = false;
		uint64_t completedSamples = 0;
		int lastFrameSamples = 0;
		int sampleOverride = 0;
		int pngCompression = -1;
		uint64_t renderIterations = 0;
		uint64_t currentFrameIterations = 0;
		uint64_t lastFrameIterations = 0;
		std::optional<ExportPlan> plan;
		ExportPhase phase = ExportPhase::Idle;
		bool mcpStarted = false;
		bool queueStarted = false;
		bool cancelRequested = false;
		std::string type;
		std::string path;
		std::string error;
		int64_t errorCode = 0;
		std::string cameraSaveId;
		std::optional<int64_t> camera;
		std::optional<int64_t> previousCamera;

		static uint64_t FrameCount(double start, double end, double tempo, double fps)
		{
			if (!std::isfinite(tempo) || tempo <= 0 || !std::isfinite(fps) || fps <= 0 ||
				!std::isfinite(start) || !std::isfinite(end))
				return 0;

			const double span = end - start;
			const double scaled = span * fps;
			double count = std::ceil(std::isfinite(scaled) ? scaled / tempo : span / tempo * fps);
			if (!std::isfinite(count) || count >= 0x1p53)
				return 0;
			return count > 1 ? uint64_t(count) : 1;
		}

		const char* State() const
		{
			switch (phase)
			{
				case ExportPhase::Starting: return "starting";
				case ExportPhase::Running: return "running";
				case ExportPhase::Succeeded: return "succeeded";
				case ExportPhase::Failed: return "failed";
				case ExportPhase::Cancelled: return "cancelled";
				default: return "idle";
			}
		}

		bool Active() const { return phase == ExportPhase::Starting || phase == ExportPhase::Running; }

		void Begin(std::string kind, std::string filename, uint64_t count, bool fromMcp = false)
		{
			++id;
			frames = 0;
			total = count;
			skippedFrames = 0;
			resumeExisting = false;
			resumeReplayFrame = false;
			completedSamples = 0;
			lastFrameSamples = 0;
			sampleOverride = 0;
			pngCompression = -1;
			renderIterations = currentFrameIterations = lastFrameIterations = 0;
			plan.reset();
			phase = ExportPhase::Starting;
			mcpStarted = fromMcp;
			queueStarted = false;
			cancelRequested = false;
			type = std::move(kind);
			path = std::move(filename);
			error.clear();
			errorCode = 0;
			cameraSaveId.clear();
			camera.reset();
			previousCamera.reset();
		}

		void SetSampleOverride(int count)
		{
			if (phase == ExportPhase::Starting && mcpStarted && count >= 1 && count <= 256)
				sampleOverride = count;
		}

		void SetPngCompression(int level)
		{
			if (phase == ExportPhase::Starting && mcpStarted && type == "image_sequence" && level >= 0 && level <= 9)
			{
				pngCompression = level;
				if (plan)
					plan->pngCompression = level;
			}
		}

		template<class T> T EffectiveSamples(const T& fallback) const
		{
			return Active() && mcpStarted && sampleOverride ? T(sampleOverride) : fallback;
		}

		void PinCamera(int64_t id, int64_t previous, std::string saveId)
		{
			if (phase != ExportPhase::Starting)
				return;
			camera = id;
			previousCamera = previous;
			cameraSaveId = std::move(saveId);
		}

		std::optional<int64_t> ForcedCamera() const
		{
			return phase == ExportPhase::Running ? camera : std::nullopt;
		}

		std::optional<int64_t> ReleaseCamera()
		{
			camera.reset();
			return std::exchange(previousCamera, std::nullopt);
		}

		void Start()
		{
			if (phase == ExportPhase::Starting)
				phase = ExportPhase::Running;
		}

		void ObserveRenderIterations(uint64_t iterations)
		{
			if (phase == ExportPhase::Running && iterations >= renderIterations)
			{
				currentFrameIterations += iterations - renderIterations;
				renderIterations = iterations;
			}
		}

		void Frame(int samples = 0)
		{
			if (phase == ExportPhase::Running)
			{
				++frames;
				resumeReplayFrame = false;
				lastFrameIterations = currentFrameIterations;
				currentFrameIterations = 0;
				if (sampleOverride && samples > 0)
				{
					lastFrameSamples = samples;
					completedSamples += uint64_t(samples);
				}
			}
		}

		void Fail(std::string message, int64_t code = -1)
		{
			if (Active())
			{
				phase = ExportPhase::Failed;
				error = std::move(message);
				errorCode = code;
			}
		}

		bool RequestCancel()
		{
			if (!mcpStarted || !Active())
				return false;
			cancelRequested = true;
			return true;
		}

		void Cancel()
		{
			if (Active())
				phase = ExportPhase::Cancelled;
		}

		void Complete()
		{
			if (!Active())
				return;
			if (total && frames == total)
				phase = ExportPhase::Succeeded;
			else
				Fail("incomplete export");
		}
	};

	struct NativeMovieRange
	{
		bool selected;
		double start, end, fps;
		uint64_t frames;
	};

	NativeMovieRange ReadNativeMovieRange(double fps);
	void RestoreExportViewportRenderers();
	void DiscardExportViewportRestore();

	inline ExportJob lastExport;
}
