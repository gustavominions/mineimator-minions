#include "../CppProject/World/PreviewLight.hpp"
#include <array>
#include <cassert>

using namespace CppProject;

struct State
{
	uint8_t value;
};

int main()
{
	assert(ComposePreviewLight(0, 15) == 15);
	assert(ComposePreviewLight(7, 5) == 7);
	assert(ComposePreviewLight(3, 7) == 7);
	assert(ComposePreviewLight(25, 7) == 15);
	std::array<State, 4096> states;
	std::array<uint8_t, 2048> sky, block;
	for (size_t i = 0; i < sky.size(); ++i)
	{
		unsigned lo = i % 16, hi = (i / 16) % 16;
		sky[i] = uint8_t((hi << 4) | lo);
		block[i] = uint8_t(((lo / 2) << 4) | (hi / 2));
	}

	auto fill = [&] {
		for (size_t i = 0; i < states.size(); ++i)
		{
			unsigned shift = 4 * (i & 1);
			states[i].value = ((sky[i / 2] >> shift) & 15) + ((block[i / 2] >> shift) & 15);
		}
	};

	for (uint8_t flags : {uint8_t(0), uint8_t(0x30), uint8_t(0x50)})
	for (uint8_t emission : {uint8_t(0), uint8_t(7)})
	{
		fill();
		const uint8_t first = flags | std::min(std::max(int(states[0].value), int(emission)), 15);
		assert(KeepVaryingPreviewStates(states.data(), states.size(), first, emission));
		for (size_t i = 0; i < states.size(); ++i)
		{
			unsigned shift = 4 * (i & 1);
			int light = ((sky[i / 2] >> shift) & 15) + ((block[i / 2] >> shift) & 15);
			assert(states[i].value == (flags | std::min(std::max(light, int(emission)), 15)));
		}
	}

	for (State& state : states)
		state.value = 6;
	assert(!KeepVaryingPreviewStates(states.data(), states.size(), 0x36, 0));

	for (size_t i = 0; i < states.size(); ++i)
		states[i].value = uint8_t(12 + i % 19);
	assert(!KeepVaryingPreviewStates(states.data(), states.size(), 0x3f, 15));

	for (State& state : states)
		state.value = 3;
	states.back().value = 8;
	assert(KeepVaryingPreviewStates(states.data(), states.size(), 0x33, 0));
	assert(states.front().value == 0x33 && states.back().value == 0x38);
}
