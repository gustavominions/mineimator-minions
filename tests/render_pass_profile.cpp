#include "Render/RenderPassProfile.hpp"
#include <cassert>

using CppProject::RenderPassProfile;

int main()
{
	{
		RenderPassProfile disabled(false);
		RenderPassProfile::Clock clock;
		clock.Mark(RenderPassProfile::Setup);
		assert(disabled.Milliseconds(RenderPassProfile::Setup) == 0);
		RenderPassProfile::StorageClock storage;
		assert(!storage.Enabled());
	}

	RenderPassProfile profile(true);
	{
		RenderPassProfile::StorageClock storage;
		assert(storage.Enabled());
		storage.Request(640);
	}
	{
		RenderPassProfile::StorageClock sameSize;
		assert(sameSize.Enabled());
	}
	assert(profile.Storage(RenderPassProfile::Count).updates == 1);
	assert(profile.Storage(RenderPassProfile::Count).requestedBytes == 640);
	{
		RenderPassProfile::Clock frame;
		{
			RenderPassProfile::Clock nested;
			{
				RenderPassProfile::StorageClock storage;
				storage.Request(4096);
			}
			auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
			while (std::chrono::steady_clock::now() < end) {}
			nested.Mark(RenderPassProfile::Shadows);
		}
		frame.Mark(RenderPassProfile::Prepasses);
		assert(profile.Milliseconds(RenderPassProfile::Prepasses) > 0);
		assert(profile.Milliseconds(RenderPassProfile::Shadows) == 0);
		assert(profile.Storage(RenderPassProfile::Prepasses).updates == 1);
		assert(profile.Storage(RenderPassProfile::Prepasses).requestedBytes == 4096);
		assert(profile.Storage(RenderPassProfile::Shadows).updates == 0);
		assert(profile.Storage(RenderPassProfile::Prepasses).nanoseconds >= 0);
	}
	double first = profile.Milliseconds(RenderPassProfile::Prepasses);
	{
		RenderPassProfile::Clock next;
		auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
		while (std::chrono::steady_clock::now() < end) {}
		next.Mark(RenderPassProfile::Prepasses);
	}
	assert(profile.Milliseconds(RenderPassProfile::Prepasses) > first);
	profile.Stop();
	{
		RenderPassProfile::Clock stopped;
		stopped.Mark(RenderPassProfile::Lighting);
		RenderPassProfile::StorageClock storage;
		assert(!storage.Enabled());
	}
	assert(profile.Milliseconds(RenderPassProfile::Lighting) == 0);
}
