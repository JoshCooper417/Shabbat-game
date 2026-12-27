#pragma once

#include <cstdint>

#include "canonical_actions.hpp"
#include "observable_state.hpp"

namespace shabbat {

#ifndef MAZ2_SPARE_SLOT
#define MAZ2_SPARE_SLOT 0
#endif
#ifndef MAZ2_SPARE_GLOB
#define MAZ2_SPARE_GLOB 0
#endif
#ifndef MAZ2_SPARE_ACTS
#define MAZ2_SPARE_ACTS 0
#endif

constexpr int SLOT_BASE_DIM = 32;   // Wave 10 base (multiple of 16 for AVX-512)
constexpr int GLOB_BASE_DIM = 144;  // 112 base + 32 exact Bayesian card-counting & relay/tempo features
constexpr int SLOT_FEAT_DIM = SLOT_BASE_DIM + MAZ2_SPARE_SLOT;
constexpr int GLOB_FEAT_DIM = GLOB_BASE_DIM + MAZ2_SPARE_GLOB;

// Strictly observable spatial-equivariant feature tensor (zero hidden fields!)
struct alignas(64) ObsFeatures {
    alignas(64) float slot_x[9][SLOT_FEAT_DIM];
    alignas(64) float glob_x[GLOB_FEAT_DIM];
    uint8_t room_zones[9]{};
    uint8_t active_slot = 0;
};

// Extract strictly observable features from ObservableState + TurnCanonState + legal_mask.
void extract_observable_features(
    const ObservableState& obs,
    const TurnCanonState& canon,
    uint64_t legal_mask,
    ObsFeatures& out) noexcept;

// Universal 100% rule-agnostic Gen-0 bootstrap progress evaluator (USED STRICTLY IN GEN 0 ONLY!).
// Returns a smooth progress value in (0.05, 0.95) based purely on missions_done, carried_errands,
// and blocked rooms so Gen 0 immediately discovers real wins without stalling at 0%.
float gen0_universal_progress_eval(const ObservableState& obs) noexcept;

}  // namespace shabbat
