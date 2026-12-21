#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace shabbat {

// ---------------------------------------------------------------------------
// Zones (0..3) — exact order matching ALL_ZONES in cards.ts / sim/cards.py
// ---------------------------------------------------------------------------
constexpr uint8_t ZONE_KITCHEN = 0;
constexpr uint8_t ZONE_DOWNSTAIRS = 1;
constexpr uint8_t ZONE_TABLE = 2;
constexpr uint8_t ZONE_UPSTAIRS = 3;
constexpr uint8_t NUM_ZONES = 4;

constexpr std::array<const char*, 4> ZONE_IDS = {
    "KITCHEN", "DOWNSTAIRS", "TABLE", "UPSTAIRS"
};

// ---------------------------------------------------------------------------
// Helpers (0..3) — exact order matching SEAT_ORDER
// ---------------------------------------------------------------------------
constexpr uint8_t HELPER_ABBA = 0;
constexpr uint8_t HELPER_NAEL = 1;
constexpr uint8_t HELPER_MOMMY = 2;
constexpr uint8_t HELPER_MEKIMI = 3;
constexpr uint8_t NUM_HELPERS = 4;

constexpr std::array<const char*, 4> SEAT_ORDER = {
    "ABBA", "NAEL", "MOMMY", "MEKIMI"
};
constexpr std::array<uint8_t, 4> HELPER_START_SLOTS = {0, 2, 8, 6};

// ---------------------------------------------------------------------------
// Room States (2-bit encoding in 18-bit rooms_mask)
// ---------------------------------------------------------------------------
constexpr uint8_t ROOM_CLEAR = 0;
constexpr uint8_t ROOM_CLUTTERED = 1;
constexpr uint8_t ROOM_BLOCKED = 2;

constexpr uint32_t CLUTTERED_BITS_MASK = 0x15555u;
constexpr uint32_t BLOCKED_BITS_MASK = 0x2AAAAu;

constexpr std::array<const char*, 3> ROOM_STATE_NAMES = {
    "CLEAR", "CLUTTERED", "BLOCKED"
};

// ---------------------------------------------------------------------------
// Chore Types, Tool Kinds, Slow-Down Kinds, Functional Event Types (0..9)
// ---------------------------------------------------------------------------
constexpr uint8_t CHORE_TEAM = 0;
constexpr uint8_t CHORE_ERRAND = 1;

constexpr uint8_t TOOL_ICE_COFFEE = 0;
constexpr uint8_t TOOL_SNACK_SUMMONS = 1;
constexpr uint8_t TOOL_EARLY_PREP = 2;

constexpr uint8_t SLOW_SINGLE_ZONE = 0;
constexpr uint8_t SLOW_DOUBLE_TROUBLE = 1;
constexpr uint8_t SLOW_TIME_FLIES = 2;

constexpr uint8_t EVT_TOOL_ICE_COFFEE = 0;
constexpr uint8_t EVT_TOOL_SNACK_SUMMONS = 1;
constexpr uint8_t EVT_TOOL_EARLY_PREP = 2;
constexpr uint8_t EVT_SLOW_KITCHEN = 3;
constexpr uint8_t EVT_SLOW_DOWNSTAIRS = 4;
constexpr uint8_t EVT_SLOW_TABLE = 5;
constexpr uint8_t EVT_SLOW_UPSTAIRS = 6;
constexpr uint8_t EVT_DOUBLE_KITCHEN_DOWNSTAIRS = 7;
constexpr uint8_t EVT_DOUBLE_TABLE_UPSTAIRS = 8;
constexpr uint8_t EVT_TIME_FLIES = 9;
constexpr uint8_t NUM_EVENT_TYPES = 10;

constexpr uint8_t SHABBAT_BEGINS_CLOCK_IDX = 9;
constexpr uint8_t TIME_FLIES_SLOW_IDX = 17;
constexpr uint8_t TIME_FLIES_EVENT_CARD = 27;  // 10 + 17
constexpr uint8_t EVENT_CARD_COUNT = 28;

// ---------------------------------------------------------------------------
// 3x3 Grid Geometry (exact order of helpers.ts getOrthogonalNeighbors)
// dirs = [[-1, 0], [1, 0], [0, -1], [0, 1]] (up, down, left, right)
// ---------------------------------------------------------------------------
struct NeighborList {
    uint8_t count;
    uint8_t slots[4];
};

constexpr std::array<NeighborList, 9> ORTHO_NEIGHBORS = {{
    {2, {3, 1, 0, 0}},        // 0 (0,0): down=3, right=1
    {3, {4, 0, 2, 0}},        // 1 (0,1): down=4, left=0, right=2
    {2, {5, 1, 0, 0}},        // 2 (0,2): down=5, left=1
    {3, {0, 6, 4, 0}},        // 3 (1,0): up=0, down=6, right=4
    {4, {1, 7, 3, 5}},        // 4 (1,1): up=1, down=7, left=3, right=5
    {3, {2, 8, 4, 0}},        // 5 (1,2): up=2, down=8, left=4
    {2, {3, 7, 0, 0}},        // 6 (2,0): up=3, right=7
    {3, {4, 6, 8, 0}},        // 7 (2,1): up=4, left=6, right=8
    {2, {5, 7, 0, 0}},        // 8 (2,2): up=5, left=7
}};

constexpr std::array<uint16_t, 9> ORTHO_NEIGHBOR_MASKS = {
    (1u << 3) | (1u << 1),
    (1u << 4) | (1u << 0) | (1u << 2),
    (1u << 5) | (1u << 1),
    (1u << 0) | (1u << 6) | (1u << 4),
    (1u << 1) | (1u << 7) | (1u << 3) | (1u << 5),
    (1u << 2) | (1u << 8) | (1u << 4),
    (1u << 3) | (1u << 7),
    (1u << 4) | (1u << 6) | (1u << 8),
    (1u << 5) | (1u << 7),
};

constexpr uint8_t manhattan_dist(uint8_t a, uint8_t b) noexcept {
    int dr = static_cast<int>(a / 3) - static_cast<int>(b / 3);
    int dc = static_cast<int>(a % 3) - static_cast<int>(b % 3);
    return static_cast<uint8_t>((dr < 0 ? -dr : dr) + (dc < 0 ? -dc : dc));
}

constexpr uint8_t helper_dist(uint8_t helper, uint8_t a, uint8_t b) noexcept {
    if (a == b) return 0;
    if (helper == HELPER_MEKIMI) return 1;
    return manhattan_dist(a, b);
}

// ---------------------------------------------------------------------------
// 12 Rooms (indices 0..11, cards #05..#16)
// ---------------------------------------------------------------------------
constexpr std::array<const char*, 12> ROOM_IDS = {
    "ROOM_05", "ROOM_06", "ROOM_07",
    "ROOM_08", "ROOM_09", "ROOM_10",
    "ROOM_11", "ROOM_12", "ROOM_13",
    "ROOM_14", "ROOM_15", "ROOM_16",
};

constexpr std::array<uint8_t, 12> ROOM_ZONES_BY_IDX = {
    ZONE_KITCHEN, ZONE_KITCHEN, ZONE_KITCHEN,
    ZONE_DOWNSTAIRS, ZONE_DOWNSTAIRS, ZONE_DOWNSTAIRS,
    ZONE_TABLE, ZONE_TABLE, ZONE_TABLE,
    ZONE_UPSTAIRS, ZONE_UPSTAIRS, ZONE_UPSTAIRS,
};

// ---------------------------------------------------------------------------
// 18 Chores / Missions (indices 0..17, cards #17..#34)
// Exact order matching CHORE_DECK in src/data/cards.ts & sim/cards.py
// ---------------------------------------------------------------------------
constexpr std::array<const char*, 18> CHORE_IDS = {
    "CHORE_18", "CHORE_27", "CHORE_31",  // Team K
    "CHORE_28", "CHORE_32",              // Team D
    "CHORE_20", "CHORE_29", "CHORE_33",  // Team T
    "CHORE_21", "CHORE_30",              // Team U
    "CHORE_17", "CHORE_22",              // Errand K -> T
    "CHORE_23", "CHORE_25",              // Errand D -> T, D -> U
    "CHORE_19", "CHORE_24",              // Errand T -> D, T -> K
    "CHORE_26", "CHORE_34",              // Errand U -> D, U -> T
};

constexpr std::array<uint8_t, 18> CHORE_IS_ERRAND = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 1, 1, 1, 1, 1, 1, 1,
};

constexpr std::array<uint8_t, 18> CHORE_START_ZONE = {
    ZONE_KITCHEN, ZONE_KITCHEN, ZONE_KITCHEN,
    ZONE_DOWNSTAIRS, ZONE_DOWNSTAIRS,
    ZONE_TABLE, ZONE_TABLE, ZONE_TABLE,
    ZONE_UPSTAIRS, ZONE_UPSTAIRS,
    ZONE_KITCHEN, ZONE_KITCHEN,
    ZONE_DOWNSTAIRS, ZONE_DOWNSTAIRS,
    ZONE_TABLE, ZONE_TABLE,
    ZONE_UPSTAIRS, ZONE_UPSTAIRS,
};

constexpr std::array<int8_t, 18> CHORE_END_ZONE = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    ZONE_TABLE, ZONE_TABLE,
    ZONE_TABLE, ZONE_UPSTAIRS,
    ZONE_DOWNSTAIRS, ZONE_KITCHEN,
    ZONE_DOWNSTAIRS, ZONE_TABLE,
};

// 11 Functional Mission Types (0..3 = Team Chores K/D/T/U; 4..10 = 7 distinct Errand types)
constexpr uint8_t NUM_FUNC_MISSION_TYPES = 11;
constexpr std::array<uint8_t, 18> CHORE_FUNC_TYPE = {
    0, 0, 0,  // Team K
    1, 1,     // Team D
    2, 2, 2,  // Team T
    3, 3,     // Team U
    4, 4,     // Errand K -> T (2 cards)
    5,        // Errand D -> T
    6,        // Errand D -> U
    7,        // Errand T -> D
    8,        // Errand T -> K
    9,        // Errand U -> D
    10,       // Errand U -> T
};

// ---------------------------------------------------------------------------
// 10 Tools (indices 0..9, cards #35..#44)
// ---------------------------------------------------------------------------
constexpr std::array<const char*, 10> TOOL_IDS = {
    "TOOL_35", "TOOL_36", "TOOL_37", "TOOL_38",
    "TOOL_39", "TOOL_40", "TOOL_41",
    "TOOL_42", "TOOL_43", "TOOL_44",
};

constexpr std::array<uint8_t, 10> TOOL_KIND_BY_IDX = {
    TOOL_ICE_COFFEE, TOOL_ICE_COFFEE, TOOL_ICE_COFFEE, TOOL_ICE_COFFEE,
    TOOL_SNACK_SUMMONS, TOOL_SNACK_SUMMONS, TOOL_SNACK_SUMMONS,
    TOOL_EARLY_PREP, TOOL_EARLY_PREP, TOOL_EARLY_PREP,
};

// ---------------------------------------------------------------------------
// 18 Slow-Downs (indices 0..17, cards #45..#62)
// ---------------------------------------------------------------------------
constexpr std::array<const char*, 18> SLOW_IDS = {
    "SLOW_45", "SLOW_46", "SLOW_47",
    "SLOW_48", "SLOW_49", "SLOW_50", "SLOW_51",
    "SLOW_52", "SLOW_53", "SLOW_54", "SLOW_55",
    "SLOW_56", "SLOW_57", "SLOW_58", "SLOW_59",
    "SLOW_60", "SLOW_61", "SLOW_62",
};

constexpr std::array<uint8_t, 18> SLOW_KIND_BY_IDX = {
    SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE,
    SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE,
    SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE,
    SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE, SLOW_SINGLE_ZONE,
    SLOW_DOUBLE_TROUBLE, SLOW_DOUBLE_TROUBLE, SLOW_TIME_FLIES,
};

constexpr std::array<uint8_t, 18> SLOW_ZONE1_BY_IDX = {
    ZONE_KITCHEN, ZONE_KITCHEN, ZONE_KITCHEN,
    ZONE_DOWNSTAIRS, ZONE_DOWNSTAIRS, ZONE_DOWNSTAIRS, ZONE_DOWNSTAIRS,
    ZONE_TABLE, ZONE_TABLE, ZONE_TABLE, ZONE_TABLE,
    ZONE_UPSTAIRS, ZONE_UPSTAIRS, ZONE_UPSTAIRS, ZONE_UPSTAIRS,
    ZONE_KITCHEN, ZONE_TABLE, ZONE_KITCHEN,
};

constexpr std::array<int8_t, 18> SLOW_ZONE2_BY_IDX = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    ZONE_DOWNSTAIRS, ZONE_UPSTAIRS, -1,
};

constexpr std::array<uint8_t, 18> SLOW_EVENT_TYPE_BY_IDX = {
    EVT_SLOW_KITCHEN, EVT_SLOW_KITCHEN, EVT_SLOW_KITCHEN,
    EVT_SLOW_DOWNSTAIRS, EVT_SLOW_DOWNSTAIRS, EVT_SLOW_DOWNSTAIRS, EVT_SLOW_DOWNSTAIRS,
    EVT_SLOW_TABLE, EVT_SLOW_TABLE, EVT_SLOW_TABLE, EVT_SLOW_TABLE,
    EVT_SLOW_UPSTAIRS, EVT_SLOW_UPSTAIRS, EVT_SLOW_UPSTAIRS, EVT_SLOW_UPSTAIRS,
    EVT_DOUBLE_KITCHEN_DOWNSTAIRS, EVT_DOUBLE_TABLE_UPSTAIRS, EVT_TIME_FLIES,
};

// Unified Event Card (0..9 = Tools, 10..27 = Slow-Downs)
constexpr uint8_t event_card_type(uint8_t ec) noexcept {
    return (ec < 10) ? TOOL_KIND_BY_IDX[ec] : SLOW_EVENT_TYPE_BY_IDX[ec - 10];
}

constexpr const char* event_card_id(uint8_t ec) noexcept {
    return (ec < 10) ? TOOL_IDS[ec] : SLOW_IDS[ec - 10];
}

constexpr const char* event_card_category(uint8_t ec) noexcept {
    return (ec < 10) ? "TOOL" : "SLOW_DOWN";
}

// ---------------------------------------------------------------------------
// 10 Clock Cards (indices 0..9, cards #63..#72)
// ---------------------------------------------------------------------------
constexpr std::array<const char*, 10> CLOCK_IDS = {
    "CLOCK_63", "CLOCK_64", "CLOCK_65", "CLOCK_66", "CLOCK_67",
    "CLOCK_68", "CLOCK_69", "CLOCK_70", "CLOCK_71", "CLOCK_72",
};

constexpr bool clock_is_shabbat_begins(uint8_t cid) noexcept {
    return cid == SHABBAT_BEGINS_CLOCK_IDX;
}

// ---------------------------------------------------------------------------
// String Lookup Helpers (for CLI / golden parity tests)
// ---------------------------------------------------------------------------
inline int find_helper_idx(std::string_view s) noexcept {
    for (int i = 0; i < 4; ++i) {
        if (s == SEAT_ORDER[i]) return i;
    }
    return -1;
}

inline int find_chore_idx(std::string_view s) noexcept {
    for (int i = 0; i < 18; ++i) {
        if (s == CHORE_IDS[i]) return i;
    }
    return -1;
}

inline int find_tool_idx(std::string_view s) noexcept {
    for (int i = 0; i < 10; ++i) {
        if (s == TOOL_IDS[i]) return i;
    }
    return -1;
}

inline int find_room_idx(std::string_view s) noexcept {
    for (int i = 0; i < 12; ++i) {
        if (s == ROOM_IDS[i]) return i;
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Bitmask Room-State Inline Helpers
// ---------------------------------------------------------------------------
constexpr uint8_t get_room_state(uint32_t rooms_mask, uint8_t slot) noexcept {
    return static_cast<uint8_t>((rooms_mask >> (slot << 1)) & 3u);
}

constexpr uint32_t set_room_state(uint32_t rooms_mask, uint8_t slot, uint8_t val) noexcept {
    uint32_t shift = static_cast<uint32_t>(slot) << 1;
    return (rooms_mask & ~(3u << shift)) | (static_cast<uint32_t>(val) << shift);
}

inline uint8_t count_blocked_rooms(uint32_t rooms_mask) noexcept {
    return static_cast<uint8_t>(__builtin_popcount(rooms_mask & BLOCKED_BITS_MASK));
}

inline uint8_t count_cluttered_rooms(uint32_t rooms_mask) noexcept {
    return static_cast<uint8_t>(__builtin_popcount(rooms_mask & CLUTTERED_BITS_MASK));
}

constexpr bool has_any_cluttered(uint32_t rooms_mask) noexcept {
    return (rooms_mask & CLUTTERED_BITS_MASK) != 0u;
}

constexpr bool all_rooms_blocked(uint32_t rooms_mask) noexcept {
    return (rooms_mask & BLOCKED_BITS_MASK) == BLOCKED_BITS_MASK;
}

}  // namespace shabbat
