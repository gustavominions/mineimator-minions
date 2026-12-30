#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace CppProject
{
	enum class ExportPhase { Idle, Starting, Running, Succeeded, Failed, Cancelled };

	struct ExportJob
	{
		uint64_t id = 0;
		uint64_t frames = 0;
		uint64_t total = 0;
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

			double count = std::ceil((end - start) / tempo * fps);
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

		void Frame()
		{
			if (phase == ExportPhase::Running)
				++frames;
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

	inline ExportJob lastExport;
}
