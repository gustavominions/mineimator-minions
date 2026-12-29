#include "World/RegionPauseState.hpp"
#include <cassert>

using State = CppProject::RegionPauseState;
using Action = State::Action;

int main()
{
	State state;
	assert(!state.Active() && !state.HasPause());

	const auto open = state.Pause(Action::Reset);
	assert(!state.Active() && state.HasPause() && state.Current(open));
	assert(state.Take(open) == Action::Reset);
	assert(!state.HasPause() && state.Take(open) == Action::None);

	const auto resumed = state.Resume();
	assert(state.Active() && !state.HasPause() && state.Current(resumed));
	assert(!state.Current(open) && state.Take(open) == Action::None);

	const auto reset = state.Pause(Action::Reset);
	const auto cancel = state.Pause(Action::Cancel);
	assert(!state.Current(reset) && state.Take(reset) == Action::None);
	assert(state.HasPause() && state.Take(cancel) == Action::Cancel);
	assert(!state.Active() && !state.HasPause());

	const auto reopen = state.Pause(Action::Reset);
	assert(state.Take(reopen) == Action::Reset);
	state.Resume();
	const auto exportToken = state.Pause(Action::Export);
	assert(state.Take(exportToken) == Action::Export);
	state.Resume();
	assert(state.Active() && state.Take(exportToken) == Action::None);

	const auto confirm = state.Pause(Action::Confirm);
	assert(state.Take(confirm) == Action::Confirm);
	assert(!state.Active() && !state.HasPause());

	const auto close = state.Pause(Action::Reset);
	state.Stop();
	assert(!state.Active() && !state.HasPause());
	assert(!state.Current(close) && state.Take(close) == Action::None);
}
