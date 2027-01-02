#include "ExportJob.hpp"

#include <cassert>
#include <cstdio>
#include <limits>
#include <string>

using namespace CppProject;

int main()
{
	ExportJob job;
	assert(std::string(job.State()) == "idle");
	assert(ExportJob::FrameCount(0, 120, 60, 24) == 48);
	assert(ExportJob::FrameCount(10, 11, 60, 30) == 1);
	assert(ExportJob::FrameCount(0, 1, 0, 30) == 0);
	assert(ExportJob::FrameCount(0, 7, 25, 25) == 7);
	assert(ExportJob::FrameCount(0, 31, 30, 30) == 31);
	assert(ExportJob::FrameCount(5, 49, 20, 25) == 55);
	assert(ExportJob::FrameCount(0, 50, 24, 60) == 125);
	assert(ExportJob::FrameCount(0, 7, 25, 50) == 14);
	assert(ExportJob::FrameCount(0, std::nextafter(7.0, 8.0), 25, 25) == 8);
	assert(ExportJob::FrameCount(0, std::nextafter(7.0, 6.0), 25, 25) == 7);
	assert(ExportJob::FrameCount(0, 7.1, 25, 25) == 8);
	assert(ExportJob::FrameCount(0, 2, 1e308, 1e308) == 2);
	std::puts("native export count retains exact intervals and fractional ceilings");
	assert(ExportJob::SampleFrame(.1, 1, 30, 100) == .4);
	assert(ExportJob::FrameCount(.1, .4, 30, 100) == 1);
	assert(ExportJob::FrameCount(.1, std::nextafter(.4, 1.0), 30, 100) == 2);
	assert(ExportJob::SampleFrame(0, 7, 25, 25) == 7);
	assert(ExportJob::SampleFrame(0, 2, 1e308, 1e308) == 2);
	assert(ExportJob::FrameCount(0, 0, 25, 30) == 1);
	assert(ExportJob::FrameCount(1, 0, 25, 30) == 1);
	assert(ExportJob::FrameCount(0, 0x1p53, 1, 1) == 0);
	assert(ExportJob::FrameCount(0, std::nextafter(0x1p53, 0.0), 1, 1) == (uint64_t(1) << 53) - 1);
	assert(ExportJob::FrameCount(0, 1, std::numeric_limits<double>::denorm_min(), 1) == 0);
	for (double start : {0.0, .1, .3, 1.125, 1024.1})
		for (double tempo : {12.0, 24.0, 25.0, 30.0, 60.0})
			for (double fps : {7.0, 24.0, 25.0, 30.0, 50.0, 60.0, 100.0, 240.0})
				for (uint64_t n = 1; n <= 16; ++n)
				{
					const double marker = start + double(n) * tempo / fps;
					assert(ExportJob::SampleFrame(start, n, tempo, fps) == marker);
					for (double end : {std::nextafter(marker, start), marker, std::nextafter(marker, std::numeric_limits<double>::infinity())})
					{
						uint64_t expected = 0;
						while (start + double(expected) * tempo / fps < end)
							++expected;
						assert(ExportJob::FrameCount(start, end, tempo, fps) == expected);
					}
				}
	const double large = 1e15, nextLarge = std::nextafter(large, std::numeric_limits<double>::infinity());
	uint64_t firstOutside = 1;
	while (large + double(firstOutside) / 1e6 < nextLarge)
		++firstOutside;
	assert(ExportJob::FrameCount(large, nextLarge, 1, 1e6) == firstOutside);
	assert(ExportJob::SampleFrame(large, firstOutside - 1, 1, 1e6) < nextLarge);
	assert(ExportJob::SampleFrame(large, firstOutside, 1, 1e6) >= nextLarge);
	std::puts("native export schedule and count share strict representable half-open samples");

	job.Begin("video", "scene.mp4", 3);
	assert(job.Active() && job.id == 1 && job.total == 3);
	assert(std::string(job.State()) == "starting");
	assert(!job.RequestCancel());
	job.PinCamera(123, 321, "camera-b");
	assert(!job.ForcedCamera());
	job.Start();
	assert(job.ForcedCamera() == 123);
	assert(std::string(job.State()) == "running");
	job.Frame();
	job.Frame();
	job.Frame();
	assert(job.Active() && job.frames == 3);
	job.Complete();
	assert(!job.Active() && job.phase == ExportPhase::Succeeded);
	assert(job.frames == job.total);
	assert(!job.ForcedCamera() && job.ReleaseCamera() == 321);
	assert(!job.ReleaseCamera() && job.cameraSaveId == "camera-b");

	job.Begin("video", "next.mov", 4, true);
	assert(job.id == 2 && job.frames == 0);
	assert(job.cameraSaveId.empty() && !job.ForcedCamera());
	job.PinCamera(11, -4, "camera-c");
	job.Start();
	assert(job.ForcedCamera() == 11);
	job.Frame();
	assert(job.RequestCancel() && job.cancelRequested && job.Active());
	assert(job.RequestCancel());
	job.Cancel();
	job.Complete();
	assert(job.phase == ExportPhase::Cancelled && job.frames == 1 && job.total == 4);
	assert(!job.ForcedCamera() && job.ReleaseCamera() == -4);
	assert(!job.RequestCancel());

	job.Begin("image", "frame.png", 1);
	assert(!job.mcpStarted && !job.cancelRequested && !job.RequestCancel());
	job.Start();
	assert(!job.ForcedCamera() && job.cameraSaveId.empty());
	job.Frame();
	job.Complete();
	assert(job.phase == ExportPhase::Succeeded && job.error.empty());

	job.Begin("video", "movie.mp4", 1);
	job.Start();
	job.Frame();
	job.Fail("movie_done failed", -1);
	job.Complete();
	assert(job.phase == ExportPhase::Failed && job.errorCode == -1);

	job.Begin("video", "movie.mp4", 3);
	job.Start();
	job.Frame();
	job.Complete();
	assert(job.phase == ExportPhase::Failed && job.error == "incomplete export");

	job.Begin("video", "manual.mp4", 1);
	job.SetSampleOverride(4);
	assert(job.sampleOverride == 0 && job.EffectiveSamples(24.5) == 24.5);
	job.Start();
	job.Frame(24);
	job.Complete();
	assert(job.completedSamples == 0 && job.lastFrameSamples == 0);

	job.Begin("image_sequence", "frames", 2, true);
	job.SetSampleOverride(0);
	job.SetSampleOverride(257);
	assert(job.sampleOverride == 0);
	job.SetSampleOverride(4);
	assert(job.EffectiveSamples(24.5) == 4.0);
	job.Start();
	job.SetSampleOverride(8);
	assert(job.sampleOverride == 4 && job.EffectiveSamples(24) == 4);
	job.Frame(4);
	job.Frame(4);
	job.Complete();
	assert(job.phase == ExportPhase::Succeeded && job.completedSamples == 8 && job.lastFrameSamples == 4);
	assert(job.EffectiveSamples(24.5) == 24.5);

	job.Begin("video", "retry.mp4", 3, true);
	assert(job.sampleOverride == 0 && job.completedSamples == 0 && job.lastFrameSamples == 0);
	job.SetSampleOverride(2);
	job.Start();
	job.Frame(2);
	assert(job.RequestCancel());
	job.Cancel();
	assert(job.completedSamples == 2 && job.lastFrameSamples == 2 && job.EffectiveSamples(24) == 24);

	job.Begin("video", "no-png.mp4", 1, true);
	job.SetPngCompression(0);
	assert(job.pngCompression == -1);
	job.Begin("image_sequence", "manual-frames", 1);
	job.SetPngCompression(9);
	assert(job.pngCompression == -1);
	job.Begin("image_sequence", "frames", 3, true);
	job.SetPngCompression(-1);
	job.SetPngCompression(10);
	assert(job.pngCompression == -1);
	job.SetPngCompression(0);
	assert(job.pngCompression == 0);
	job.Start();
	job.SetPngCompression(9);
	assert(job.pngCompression == 0);
	job.Frame();
	job.Cancel();
	assert(job.pngCompression == 0 && job.frames == 1);
	job.Begin("image_sequence", "retry-frames", 1, true);
	assert(job.pngCompression == -1);
	job.SetPngCompression(9);
	job.Start();
	job.Frame();
	job.Complete();
	assert(job.pngCompression == 9 && job.phase == ExportPhase::Succeeded);

	ExportJob diagnostic;
	diagnostic.Begin("image_sequence", "frames", 2, true);
	diagnostic.plan = ExportPlan{0, 2, 24, 24, 64, 64, std::nullopt, "realistic", false, false, false};
	diagnostic.SetSampleOverride(3);
	diagnostic.SetPngCompression(0);
	assert(diagnostic.plan->pngCompression == 0 && diagnostic.pngCompression == 0);
	diagnostic.ObserveRenderIterations(1);
	assert(diagnostic.renderIterations == 0);
	diagnostic.Start();
	diagnostic.ObserveRenderIterations(1);
	diagnostic.ObserveRenderIterations(2);
	diagnostic.ObserveRenderIterations(2);
	assert(diagnostic.currentFrameIterations == 2 && diagnostic.renderIterations == 2);
	diagnostic.Frame(3);
	assert(diagnostic.frames == 1 && diagnostic.completedSamples == 3 && diagnostic.lastFrameSamples == 3);
	assert(diagnostic.lastFrameIterations == 2 && diagnostic.currentFrameIterations == 0);
	diagnostic.ObserveRenderIterations(3);
	diagnostic.ObserveRenderIterations(4);
	diagnostic.Fail("failed while writing second frame");
	diagnostic.ObserveRenderIterations(5);
	diagnostic.Frame(3);
	assert(diagnostic.frames == 1 && diagnostic.completedSamples == 3 && diagnostic.renderIterations == 4);
	assert(diagnostic.currentFrameIterations == 2 && diagnostic.lastFrameIterations == 2);
	assert(diagnostic.plan && diagnostic.plan->renderer == "realistic" && diagnostic.plan->pngCompression == 0);
	diagnostic.Begin("video", "next.mp4", 1, true);
	assert(!diagnostic.plan && !diagnostic.renderIterations && !diagnostic.currentFrameIterations && !diagnostic.lastFrameIterations);
	assert(!diagnostic.completedSamples && !diagnostic.sampleOverride && diagnostic.pngCompression == -1);
}
