#pragma once

#include "ExportJob.hpp"
#include <QElapsedTimer>
#include <cstdio>

namespace CppProject
{
	struct ExportIoProbe;
	inline thread_local ExportIoProbe* activeExportIoProbe = nullptr;

	struct ExportIoProbe
	{
		const char* kind;
		int width, height;
		bool enabled = qEnvironmentVariableIsSet("MINEIMATOR_EXPORT_IO_PROFILE") && lastExport.Active();
		uint64_t id = lastExport.id, frame = lastExport.frames;
		ExportIoProbe* previous = nullptr;
		QElapsedTimer timer;
		qint64 allocation = 0, transfer = 0, rows = 0, cleanup = 0, bytes = 0, reads = 0;
		qint64 phase1 = 0, phase2 = 0, phase3 = 0, phase4 = 0;

		ExportIoProbe(const char* kind, int width, int height) : kind(kind), width(width), height(height)
		{
			if (enabled)
			{
				previous = activeExportIoProbe;
				activeExportIoProbe = this;
				timer.start();
			}
		}
		~ExportIoProbe()
		{
			if (!enabled)
				return;
			activeExportIoProbe = previous;
			std::fprintf(stderr, "export io profile %s job %llu frame %llu size %d %d reads %lld bytes %lld alloc %lld transfer %lld rows %lld cleanup %lld phase1 %lld phase2 %lld phase3 %lld phase4 %lld tail %lld\n",
				kind, static_cast<unsigned long long>(id), static_cast<unsigned long long>(frame), width, height,
				static_cast<long long>(reads), static_cast<long long>(bytes), static_cast<long long>(allocation),
				static_cast<long long>(transfer), static_cast<long long>(rows), static_cast<long long>(cleanup),
				static_cast<long long>(phase1), static_cast<long long>(phase2), static_cast<long long>(phase3), static_cast<long long>(phase4), static_cast<long long>(timer.nsecsElapsed()));
			std::fflush(stderr);
		}
		void Mark(qint64& out)
		{
			if (enabled)
			{
				out += timer.nsecsElapsed();
				timer.start();
			}
		}
	};
}
