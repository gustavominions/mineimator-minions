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
	}

	RenderPassProfile profile(true);
	{
		RenderPassProfile::Clock frame;
		{
			RenderPassProfile::Clock nested;
			auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
			while (std::chrono::steady_clock::now() < end) {}
			nested.Mark(RenderPassProfile::Shadows);
		}
		frame.Mark(RenderPassProfile::Prepasses);
		assert(profile.Milliseconds(RenderPassProfile::Prepasses) > 0);
		assert(profile.Milliseconds(RenderPassProfile::Shadows) == 0);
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
	}
	assert(profile.Milliseconds(RenderPassProfile::Lighting) == 0);
}
