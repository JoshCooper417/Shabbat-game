#pragma once

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>

#include "cards.hpp"
#include "ruleset.hpp"

namespace shabbat {

// ---------------------------------------------------------------------------
// Fixed-Capacity Stack SmallVec (trivially copyable, zero heap allocation)
// ---------------------------------------------------------------------------
template <typename T, uint8_t Cap>
struct SmallVec {
    uint8_t sz = 0;
    T data[Cap]{};

    constexpr uint8_t size() const noexcept { return sz; }
    constexpr bool empty() const noexcept { return sz == 0; }
    constexpr void clear() noexcept { sz = 0; }

    constexpr T& operator[](uint8_t i) noexcept { return data[i]; }
    constexpr const T& operator[](uint8_t i) const noexcept { return data[i]; }

    constexpr T* begin() noexcept { return data; }
    constexpr T* end() noexcept { return data + sz; }
    constexpr const T* begin() const noexcept { return data; }
    constexpr const T* end() const noexcept { return data + sz; }

    constexpr void push_back(T v) noexcept {
        assert(sz < Cap);
        data[sz++] = v;
    }

    constexpr T pop_front() noexcept {
        assert(sz > 0);
        T v = data[0];
        for (uint8_t i = 1; i < sz; ++i) data[i - 1] = data[i];
        --sz;
        return v;
    }

    constexpr bool contains(T v) const noexcept {
        for (uint8_t i = 0; i < sz; ++i) {
            if (data[i] == v) return true;
        }
        return false;
    }

    constexpr bool erase_first(T v) noexcept {
        for (uint8_t i = 0; i < sz; ++i) {
            if (data[i] == v) {
                for (uint8_t j = i + 1; j < sz; ++j) data[j - 1] = data[j];
                --sz;
                return true;
            }
        }
        return false;
    }

    constexpr bool operator==(const SmallVec& o) const noexcept {
        if (sz != o.sz) return false;
        for (uint8_t i = 0; i < sz; ++i) {
            if (data[i] != o.data[i]) return false;
        }
        return true;
    }
};

enum class Phase : uint8_t {
    TURN = 0,
    SUBSTEP = 1,
    EVENT_READY = 2,
    EVENT_RESOLVED = 3,
    WON = 4,
    LOST = 5,
};

constexpr const char* phase_name(Phase p) noexcept {
    switch (p) {
        case Phase::TURN: return "TURN";
        case Phase::SUBSTEP: return "SUBSTEP";
        case Phase::EVENT_READY: return "EVENT_READY";
        case Phase::EVENT_RESOLVED: return "EVENT_RESOLVED";
        case Phase::WON: return "WON";
        case Phase::LOST: return "LOST";
    }
    return "TURN";
}

enum class SubstepKind : uint8_t {
    NONE = 0,
    ICE_COFFEE_PICK = 1,
    SNACK_SUMMONS_PICK = 2,
    OVERTIME_DECISION = 3,
    BATON_PICK = 4,
    RUSH_DECISION = 5,
};

enum class LossCategory : uint8_t {
    NONE = 0,
    CLOCK_EOR = 1,
    TIME_FLIES = 2,
    MELTDOWN = 3,
    OVERFLOW = 4,
    BLOCKED_TAX = 5,
    PRIORITY = 6,
    RESHUFFLE = 7,
    OTHER = 8,
    RUSH_BUST = 9,
};

constexpr const char* loss_category_name(LossCategory lc) noexcept {
    switch (lc) {
        case LossCategory::NONE: return "NONE";
        case LossCategory::CLOCK_EOR: return "CLOCK_EOR";
        case LossCategory::TIME_FLIES: return "TIME_FLIES";
        case LossCategory::MELTDOWN: return "MELTDOWN";
        case LossCategory::OVERFLOW: return "OVERFLOW";
        case LossCategory::BLOCKED_TAX: return "BLOCKED_TAX";
        case LossCategory::PRIORITY: return "PRIORITY";
        case LossCategory::RESHUFFLE: return "RESHUFFLE";
        case LossCategory::OTHER: return "OTHER";
        case LossCategory::RUSH_BUST: return "RUSH_BUST";
    }
    return "OTHER";
}

// ---------------------------------------------------------------------------
// Immutable Per-Game BoardContext (shared across all transitions & clones)
// ---------------------------------------------------------------------------
struct BoardContext {
    RuleSet ruleset;
    uint8_t room_ids[9]{};            // indices into ROOM_DECK (0..11)
    uint8_t room_zones[9]{};          // 0..3
    uint8_t zone_slot_counts[4]{};
    uint8_t zone_slots[4][9]{};       // L->R, T->B order per zone
    uint32_t zone_blocked_masks[4]{}; // ROOM_BLOCKED bitmask per zone

    static BoardContext make(const uint8_t rids[9], const RuleSet& rs) noexcept {
        BoardContext ctx{};
        ctx.ruleset = rs;
        for (uint8_t s = 0; s < 9; ++s) {
            ctx.room_ids[s] = rids[s];
            uint8_t z = ROOM_ZONES_BY_IDX[rids[s]];
            ctx.room_zones[s] = z;
            ctx.zone_slots[z][ctx.zone_slot_counts[z]++] = s;
            ctx.zone_blocked_masks[z] |= static_cast<uint32_t>(ROOM_BLOCKED) << (s << 1);
        }
        return ctx;
    }
};

// ---------------------------------------------------------------------------
// Optional EventTrace (populated ONLY when caller passes non-null pointer;
// keeps GameState compact while giving 100% lastEvent parity & telemetry!)
// ---------------------------------------------------------------------------
enum class NoteKind : uint8_t {
    TOOL_READY = 0,
    CLUTTERED = 1,
    BARRIER = 2,
    BLOCKED = 3,
    ALL_BLOCKED = 4,
    CLOCK_SHIELDED = 5,
    CLOCK_FLIP = 6,
    DECK_EMPTY = 7,
};

constexpr const char* note_kind_name(NoteKind k) noexcept {
    switch (k) {
        case NoteKind::TOOL_READY: return "TOOL_READY";
        case NoteKind::CLUTTERED: return "CLUTTERED";
        case NoteKind::BARRIER: return "BARRIER";
        case NoteKind::BLOCKED: return "BLOCKED";
        case NoteKind::ALL_BLOCKED: return "ALL_BLOCKED";
        case NoteKind::CLOCK_SHIELDED: return "CLOCK_SHIELDED";
        case NoteKind::CLOCK_FLIP: return "CLOCK_FLIP";
        case NoteKind::DECK_EMPTY: return "DECK_EMPTY";
    }
    return "DECK_EMPTY";
}

struct EventTrace {
    bool valid = false;
    int8_t drawn_card = -1;
    bool reshuffled_discard = false;
    SmallVec<uint8_t, 8> drawn_cards;
    SmallVec<NoteKind, 16> note_kinds;
    SmallVec<uint8_t, 9> highlighted_slots;

    void reset() noexcept {
        valid = false;
        drawn_card = -1;
        reshuffled_discard = false;
        drawn_cards.clear();
        note_kinds.clear();
        highlighted_slots.clear();
    }

    void add_highlight(uint8_t slot) noexcept {
        if (!highlighted_slots.contains(slot)) {
            highlighted_slots.push_back(slot);
        }
    }
};

// ---------------------------------------------------------------------------
// Full 72-Card Physical GameState (trivially copyable POD, ~260 bytes!)
// NEVER passed to solver/search/NN functions — they only accept ObservableState.
// ---------------------------------------------------------------------------
struct GameState {
    uint32_t seed = 1;
    uint16_t total_turns = 1;
    uint8_t round_num = 1;
    uint8_t turn_in_round = 1;
    uint8_t active_helper = HELPER_ABBA;
    uint8_t actions_remaining = 2;
    bool mommy_free_errand_used = false;
    Phase phase = Phase::TURN;
    LossCategory loss_category = LossCategory::NONE;

    uint32_t rooms_mask = 0;         // 18-bit: 2 bits per slot 0..8
    uint32_t done_mask = 0;          // 18-bit: completed chore IDs
    uint16_t ever_revealed_tool_mask = 0;

    uint8_t helper_pos[4] = {0, 2, 8, 6};
    uint8_t ready_tool_counts[3] = {0, 0, 0};
    uint8_t clock_flipped_count = 0;
    uint8_t reshuffle_count = 0;
    int8_t priority_chore_id = -1;

    // Pending substep (for exact UI/TS substep parity & 2-step Ice Coffee)
    SubstepKind substep_kind = SubstepKind::NONE;
    uint8_t substep_tool_idx = 0;
    SmallVec<uint8_t, 2> substep_selected_slots;

    // Wave 5 Track A state (trivially copyable POD)
    bool overtime_used = false;
    uint8_t acted_helpers_mask = 0;
    bool in_rush = false;
    uint8_t rush_zone_mask = 0;
    uint8_t rush_pushes = 0;
    uint8_t surge_layer_sz[2] = {0, 0};

    // Physical card piles (exact order preserved for 1:1 TS/Python parity!)
    SmallVec<uint8_t, 3> boxed_rooms;
    SmallVec<uint8_t, 8> carried_errands[4];
    SmallVec<uint8_t, 18> chore_row;
    SmallVec<uint8_t, 18> chore_deck;
    SmallVec<uint8_t, 18> done_chores;
    SmallVec<uint8_t, 18> boxed_chores;
    SmallVec<uint8_t, 10> clock_row;
    SmallVec<uint8_t, 10> boxed_clock_cards;
    SmallVec<uint8_t, 3> clock_shields;
    SmallVec<uint8_t, 10> ready_tools;
    SmallVec<uint8_t, 10> boxed_tools;
    SmallVec<uint8_t, 28> event_deck;
    SmallVec<uint8_t, 28> event_discard;
    SmallVec<uint8_t, 18> boxed_slow_downs;

    constexpr uint8_t clock_remaining() const noexcept {
        return static_cast<uint8_t>(clock_row.sz - clock_flipped_count);
    }

    constexpr uint8_t room_state(uint8_t slot) const noexcept {
        return get_room_state(rooms_mask, slot);
    }
};

static_assert(std::is_trivially_copyable_v<GameState>, "GameState must be trivially copyable POD");

}  // namespace shabbat
