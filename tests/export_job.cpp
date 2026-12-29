#include "ExportJob.hpp"

#include <cassert>
#include <string>

using namespace CppProject;

int main()
{
	ExportJob job;
	assert(std::string(job.State()) == "idle");
	assert(ExportJob::FrameCount(0, 120, 60, 24) == 48);
	assert(ExportJob::FrameCount(10, 11, 60, 30) == 1);
	assert(ExportJob::FrameCount(0, 1, 0, 30) == 0);

	job.Begin("video", "scene.mp4", 3);
	assert(job.Active() && job.id == 1 && job.total == 3);
	assert(std::string(job.State()) == "starting");
	job.Start();
	assert(std::string(job.State()) == "running");
	job.Frame();
	job.Frame();
	job.Frame();
	assert(job.Active() && job.frames == 3);
	job.Complete();
	assert(!job.Active() && job.phase == ExportPhase::Succeeded);
	assert(job.frames == job.total);

	job.Begin("video", "next.mov", 4);
	assert(job.id == 2 && job.frames == 0);
	job.Start();
	job.Frame();
	job.Cancel();
	job.Complete();
	assert(job.phase == ExportPhase::Cancelled && job.frames == 1 && job.total == 4);

	job.Begin("image", "frame.png", 1);
	job.Start();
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
}
