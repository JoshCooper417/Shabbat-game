#pragma once

#include <cstdint>

#include "game_state.hpp"
#include "observable_state.hpp"
#include "prng.hpp"

namespace shabbat {

// ONLY bridge from strictly public ObservableState -> sampled 72-card GameState.
// Never reads any real GameState; assigns a fresh random seed from `rng`.
GameState sample_determinization(const ObservableState& obs, FastRng& rng) noexcept;

// Exact conditional determinization given that event_deck[0] has functional type
// `forced_event_type` (0..9), used for zero-bias stratified root sampling.
// Precondition: obs.top_event_card < 0, obs.event_deck_count > 0, and
// obs.next_event_type_probs()[forced_event_type] > 0.
GameState sample_determinization_given_top_event(
    const ObservableState& obs,
    uint8_t forced_event_type,
    FastRng& rng) noexcept;

}  // namespace shabbat
