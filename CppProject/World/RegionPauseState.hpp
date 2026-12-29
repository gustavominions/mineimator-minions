#pragma once
#include <atomic>
#include <cstdint>

namespace CppProject
{
	class RegionPauseState
	{
	public:
		enum class Action { None, Reset, Confirm, Cancel, Export };
		using Token = uint64_t;

		Token Pause(Action action)
		{
			active = false;
			pending = action;
			return ++generation;
		}

		Token Resume()
		{
			pending = Action::None;
			const Token token = ++generation;
			active = true;
			return token;
		}

		Action Take(Token token)
		{
			if (active || !Current(token))
				return Action::None;
			const Action action = pending;
			pending = Action::None;
			return action;
		}

		void Stop()
		{
			Pause(Action::None);
		}

		bool Active() const { return active.load(); }
		bool Current(Token token) const { return generation.load() == token; }
		bool HasPause() const { return pending != Action::None; }

	private:
		std::atomic<bool> active{ false };
		std::atomic<Token> generation{ 0 };
		Action pending = Action::None;
	};
}
