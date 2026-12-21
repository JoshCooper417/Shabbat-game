#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "cards.hpp"
#include "game_state.hpp"
#include "observable_state.hpp"
#include "ruleset.hpp"

namespace shabbat {

struct LegalMoveEntry {
    uint8_t target_slot;
    bool is_turbo_crawl;  // false = WALK, true = TURBO_CRAWL
};

enum class ActionType : uint8_t {
    TIDY_CLUTTERED = 0,
    TIDY_BLOCKED = 1,
    TEAM_CHORE = 2,
    PICK_UP_ERRAND = 3,
    DELIVER_ERRAND = 4,
    GIVE_ERRAND = 5,
    TAKE_ERRAND = 6,
    USE_ICE_COFFEE = 7,
    USE_SNACK_SUMMONS = 8,
    USE_EARLY_PREP = 9,
};

struct LegalActionEntry {
    ActionType type;
    bool is_free;
    uint8_t chore_idx;
    uint8_t tool_idx;
    uint8_t target_helper;

    std::string action_id() const {
        switch (type) {
            case ActionType::TIDY_CLUTTERED: return "TIDY_CLUTTERED";
            case ActionType::TIDY_BLOCKED: return "TIDY_BLOCKED";
            case ActionType::TEAM_CHORE: return std::string("TEAM_") + CHORE_IDS[chore_idx];
            case ActionType::PICK_UP_ERRAND: return std::string("PICKUP_") + CHORE_IDS[chore_idx];
            case ActionType::DELIVER_ERRAND: return std::string("DELIVER_") + CHORE_IDS[chore_idx];
            case ActionType::GIVE_ERRAND:
                return std::string("GIVE_") + CHORE_IDS[chore_idx] + "_TO_" + SEAT_ORDER[target_helper];
            case ActionType::TAKE_ERRAND:
                return std::string("TAKE_") + CHORE_IDS[chore_idx] + "_FROM_" + SEAT_ORDER[target_helper];
            case ActionType::USE_ICE_COFFEE:
            case ActionType::USE_SNACK_SUMMONS:
            case ActionType::USE_EARLY_PREP:
                return std::string("USE_") + TOOL_IDS[tool_idx];
        }
        return "";
    }
};

// Setup (creates both BoardContext and initial GameState with exact TS/Python parity)
void create_initial_game_state(
    const RuleSet& ruleset,
    uint32_t seed,
    BoardContext& out_ctx,
    GameState& out_state) noexcept;

// 72-card physical conservation & unique-ID check (returns true iff 100% valid)
bool verify_72_cards(const BoardContext& ctx, const GameState& state, std::string* err_out = nullptr);

// Strictly leak-free projection GameState -> ObservableState
ObservableState to_observable(const BoardContext& ctx, const GameState& state) noexcept;

// Queries matching src/engine/movement.ts & src/engine/actions.ts exact ordering
void get_legal_moves(const BoardContext& ctx, const GameState& state, SmallVec<LegalMoveEntry, 8>& out) noexcept;
void get_legal_actions(const BoardContext& ctx, const GameState& state, std::vector<LegalActionEntry>& out);

// Fast rule predicates
bool is_all_chores_done(const GameState& state) noexcept;
bool is_win_condition_met(const BoardContext& ctx, const GameState& state) noexcept;
bool has_nael_cluttered_boost(uint32_t rooms_mask, const uint8_t helper_pos[4], uint8_t slot) noexcept;
bool has_any_free_action(const BoardContext& ctx, const GameState& state) noexcept;
uint8_t get_turn_event_draw_count(const BoardContext& ctx, const GameState& state) noexcept;
int8_t pick_cluttered_first_in_zone(const BoardContext& ctx, uint32_t rooms_mask, uint8_t zone) noexcept;
int8_t pick_cluttered_first_all_board(uint32_t rooms_mask) noexcept;

// Core state reducers (mutate state in place; return true if legal & applied)
bool apply_move(const BoardContext& ctx, GameState& state, uint8_t target_slot) noexcept;
bool apply_tidy(const BoardContext& ctx, GameState& state) noexcept;
bool apply_team_chore(const BoardContext& ctx, GameState& state, uint8_t chore_idx) noexcept;
bool apply_pickup_errand(const BoardContext& ctx, GameState& state, uint8_t chore_idx) noexcept;
bool apply_deliver_errand(const BoardContext& ctx, GameState& state, uint8_t chore_idx) noexcept;
bool apply_give_errand(const BoardContext& ctx, GameState& state, uint8_t chore_idx, uint8_t target_helper) noexcept;
bool apply_take_errand(const BoardContext& ctx, GameState& state, uint8_t chore_idx, uint8_t target_helper) noexcept;
bool apply_early_prep(const BoardContext& ctx, GameState& state, int8_t preferred_tool_idx = -1) noexcept;
bool apply_end_turn_actions(const BoardContext& ctx, GameState& state) noexcept;

// Substep API (exact TS/Python substep parity + native 2-step Ice Coffee!)
bool begin_ice_coffee(const BoardContext& ctx, GameState& state, int8_t preferred_tool_idx = -1) noexcept;
bool toggle_ice_coffee_slot(const BoardContext& ctx, GameState& state, uint8_t slot) noexcept;
bool confirm_ice_coffee(const BoardContext& ctx, GameState& state) noexcept;
bool begin_snack_summons(const BoardContext& ctx, GameState& state, int8_t preferred_tool_idx = -1) noexcept;
bool pick_snack_helper(const BoardContext& ctx, GameState& state, uint8_t target_helper) noexcept;
bool cancel_substep(GameState& state) noexcept;

// Wave 5 Track A Substep Reducers
bool apply_overtime_choice(const BoardContext& ctx, GameState& state, bool take_overtime) noexcept;
bool apply_baton_pick(const BoardContext& ctx, GameState& state, uint8_t next_helper) noexcept;
bool apply_rush_choice(const BoardContext& ctx, GameState& state, bool push, EventTrace* trace_out = nullptr) noexcept;

// Atomic convenience wrappers (Ice Coffee 1-2 slots, Snack Summons target helper)
bool apply_ice_coffee(const BoardContext& ctx, GameState& state, const uint8_t* slots, uint8_t count, int8_t preferred_tool_idx = -1) noexcept;
bool apply_snack_summons(const BoardContext& ctx, GameState& state, uint8_t target_helper, int8_t preferred_tool_idx = -1) noexcept;

// Execute by exact TS action_id string (for golden parity & CLI)
bool apply_action_by_id(const BoardContext& ctx, GameState& state, std::string_view action_id);

// Step 2: Event Flip & End-of-Round
bool resolve_event_flip(const BoardContext& ctx, GameState& state, EventTrace* trace_out = nullptr) noexcept;
bool advance_after_event(const BoardContext& ctx, GameState& state, EventTrace* eor_event_trace_out = nullptr) noexcept;

}  // namespace shabbat
