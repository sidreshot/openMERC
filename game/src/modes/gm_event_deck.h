// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <random>

namespace survival_events {
enum Event { Cargo, Night, Intercept, Mist, None };

class Deck {
	std::minstd_rand rng;
	bool played[None] = {};
	Event last = None;
public:
	explicit Deck(unsigned seed) : rng(seed) {}

	template<class Forecast>
	Event Draw(int wave, Forecast forecast)
	{
		if (wave < 2 || wave % 2) return None;
		Event order[] = {Cargo, Night, Intercept, Mist};
		std::shuffle(order, order + None, rng);
		// Try unplayed events first. A pad or route can be unavailable at
		// forecast time. Only begin a new cycle if none of those qualify.
		for (int refill = 0; refill <= 1; ++refill) {
			for (Event e : order) {
				if (played[e] != refill || e == last || (wave == 2 && e == Night)) continue;
				if (!forecast(e)) continue;
				if (refill) std::fill(played, played + None, false);
				played[e] = true;
				last = e;
				return e;
			}
		}
		// With just one usable event, leave a slot ordinary instead of
		// announcing it twice in succession.
		last = None;
		return None;
	}
};
} // namespace survival_events
