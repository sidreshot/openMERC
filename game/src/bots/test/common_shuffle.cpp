// SPDX-License-Identifier: GPL-2.0-or-later
// g++ -std=c++17 common_shuffle.cpp -o <run-dir>/shuffle && <run-dir>/shuffle
#include "../../modes/gm_event_deck.h"
#include <cassert>
#include <cstdio>

int main()
{
	using namespace survival_events;
	unsigned openings = 0;
	for (unsigned seed = 1; seed <= 1024; ++seed) {
		Deck deck(seed);
		Event last = None;
		for (int cycle = 0; cycle < 8; ++cycle) {
			int seen = 0;
			for (int slot = 0; slot < 4; ++slot) {
				int wave = cycle * 8 + slot * 2 + 2;
				assert(deck.Draw(wave - 1, [](Event) { assert(false); return false; }) == None);
				Event e = deck.Draw(wave, [](Event) { return true; });
				assert(e != None && e != last && !(seen & (1 << e)));
				if (wave == 2) openings |= 1 << e;
				seen |= 1 << e;
				last = e;
			}
		}
		Deck limited(seed);
		for (int wave = 2; wave <= 16; wave += 2) {
			unsigned tried = 0;
			auto weather = [&](Event e) {
				assert(!(tried & (1u << e)));
				tried |= 1u << e;
				return e == Mist || e == Night;
			};
			assert(limited.Draw(wave, weather) == (wave % 4 ? Mist : Night));
		}
		Deck empty(seed);
		assert(empty.Draw(2, [](Event) { return false; }) == None);
		assert(empty.Draw(4, [](Event e) { return e == Night; }) == Night);
		// Skip a slot rather than replay the only event. When a blocked
		// pad opens again, offer that unplayed event before a refill.
		Deck partial(seed);
		auto fog = [](Event e) { return e == Mist; };
		assert(partial.Draw(2, fog) == Mist);
		assert(partial.Draw(4, fog) == None);
		assert(partial.Draw(6, fog) == Mist);
		assert(partial.Draw(8, [](Event e) { return e == Night; }) == Night);
		assert(partial.Draw(10, [](Event e) { return e == Cargo || e == Mist; }) == Cargo);
	}
	assert(openings == ((1u << Mist) | (1u << Cargo) | (1u << Intercept)));
	std::puts("1024 seeds: 8 complete cycles, weather-only, empty and partial draws passed");
}
