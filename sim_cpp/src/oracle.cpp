#include "oracle.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include "canonical_actions.hpp"
#include "engine.hpp"

namespace shabbat {

namespace {

// O(1)-clear generation-stamped open-addressed hash table (zero heap allocs per parent!).
template <size_t Cap>
struct FastStampMap {
    static_assert((Cap & (Cap - 1)) == 0, "Cap must be power of 2");
    static constexpr size_t MASK = Cap - 1;

    struct Entry {
        BeliefKey key{};
        uint32_t stamp = 0;
        uint32_t value = 0;
    };

    std::vector<Entry> table;
    uint32_t cur_stamp = 1;

    FastStampMap() : table(Cap) {}

    void clear() noexcept {
        ++cur_stamp;
        if (cur_stamp == 0) {
            for (auto& e : table) e.stamp = 0;
            cur_stamp = 1;
        }
    }

    // Returns true if inserted newly; false if already existed (existing index written to `out_val`).
    bool insert_or_get(const BeliefKey& key, uint32_t new_val, uint32_t& out_val) noexcept {
        size_t idx = static_cast<size_t>(key.h1) & MASK;
        for (size_t probe = 0; probe < Cap; ++probe) {
            Entry& e = table[idx];
            if (e.stamp != cur_stamp) {
                e.key = key;
                e.stamp = cur_stamp;
                e.value = new_val;
                out_val = new_val;
                return true;
            }
            if (e.key == key) {
                out_val = e.value;
                return false;
            }
            idx = (idx + 1) & MASK;
        }
        out_val = new_val;
        return true;
    }
};

// Action ordering priority for bounded within-turn DFS (lowest = explored first!).
inline uint8_t oracle_act_priority(uint8_t act) noexcept {
    if (act == ACT_DELIVER) return 0;
    if (act == ACT_TEAM_CHORE) return 1;
    if (act >= ACT_PICKUP_BASE && act < ACT_PICKUP_BASE + 4) return 2;
    if (act == ACT_TIDY) return 3;
    if (act == ACT_AVIEL) return 4;
    if (act >= ACT_SNACK_BASE && act < ACT_SNACK_BASE + 4) return 5;
    if (act < 9) return 6;  // Move
    if (act >= ACT_IC_PICK_BASE && act < ACT_IC_PICK_BASE + 9) return 7;
    if (act == ACT_IC_CONFIRM) return 8;
    if (act >= ACT_GIVE_BASE && act < ACT_TAKE_BASE + 16) return 9;  // Handoffs
    return 10;  // EndTurn
}

// Hash full physical turn-start state (includes event_discard sequence hash so reshuffle decks never collide!).
BeliefKey hash_oracle_state(const GameState& s, const TurnCanonState* canon = nullptr) noexcept {
    uint64_t h1 = 0x243F6A8885A308D3ULL;
    uint64_t h2 = 0x13198A2E03707344ULL;
    auto mix_u64 = [&](uint64_t w) noexcept {
        h1 ^= w;
        h1 *= 0xBF58476D1CE4E5B9ULL;
        h1 ^= h1 >> 31;
        h2 ^= (w * 0x94D049BB133111EBULL);
        h2 = (h2 << 27) | (h2 >> 37);
        h2 += h1;
    };
    auto mix_bytes = [&](const void* ptr, size_t n) noexcept {
        const uint8_t* p = static_cast<const uint8_t*>(ptr);
        size_t i = 0;
        while (i + 8 <= n) {
            uint64_t w;
            std::memcpy(&w, p + i, 8);
            mix_u64(w);
            i += 8;
        }
        if (i < n) {
            uint64_t tail = 0;
            std::memcpy(&tail, p + i, n - i);
            mix_u64(tail);
        }
    };

    mix_u64(s.rooms_mask | (static_cast<uint64_t>(s.done_mask) << 20) |
            (static_cast<uint64_t>(s.clock_remaining()) << 40) |
            (static_cast<uint64_t>(s.clock_shields.sz) << 46) |
            (static_cast<uint64_t>(s.reshuffle_count) << 50) |
            (static_cast<uint64_t>(s.phase) << 56) |
            (static_cast<uint64_t>(s.mommy_free_errand_used ? 1 : 0) << 60) |
            (static_cast<uint64_t>(s.actions_remaining) << 61));

    mix_bytes(s.helper_pos, sizeof(s.helper_pos));
    mix_bytes(s.ready_tool_counts, sizeof(s.ready_tool_counts));
    mix_u64((static_cast<uint64_t>(s.event_deck.sz) << 8) |
            (static_cast<uint64_t>(static_cast<uint8_t>(s.priority_chore_id + 1)) << 16) |
            (static_cast<uint64_t>(s.substep_kind) << 24) |
            (static_cast<uint64_t>(s.substep_selected_slots.sz > 0 ? s.substep_selected_slots[0] + 1 : 0) << 32) |
            (static_cast<uint64_t>(s.overtime_used ? 1 : 0) << 40) |
            (static_cast<uint64_t>(s.acted_helpers_mask) << 41) |
            (static_cast<uint64_t>(s.in_rush ? 1 : 0) << 45) |
            (static_cast<uint64_t>(s.rush_zone_mask) << 46) |
            (static_cast<uint64_t>(s.rush_pushes) << 50) |
            (static_cast<uint64_t>(s.surge_layer_sz[0]) << 54) |
            (static_cast<uint64_t>(s.surge_layer_sz[1]) << 59));

    uint8_t car_ez[4][4]{};
    for (int h = 0; h < 4; ++h) {
        for (uint8_t cid : s.carried_errands[h]) ++car_ez[h][CHORE_END_ZONE[cid]];
    }
    mix_bytes(car_ez, sizeof(car_ez));

    if (s.priority_chore_id >= 0) {
        mix_u64(s.chore_row.sz);
        mix_bytes(s.chore_row.data, s.chore_row.sz);
    } else {
        uint8_t rf[NUM_FUNC_MISSION_TYPES]{};
        for (uint8_t cid : s.chore_row) ++rf[CHORE_FUNC_TYPE[cid]];
        mix_bytes(rf, sizeof(rf));
    }

    mix_u64(s.event_discard.sz);
    mix_bytes(s.event_discard.data, s.event_discard.sz);
    mix_bytes(s.event_deck.data, s.event_deck.sz);

    if (canon) {
        mix_bytes(canon, sizeof(TurnCanonState));
    }
    return {h1, h2};
}

float score_oracle_state(const BoardContext& ctx, const GameState& s) noexcept {
    int carried = s.carried_errands[0].sz + s.carried_errands[1].sz +
                  s.carried_errands[2].sz + s.carried_errands[3].sz;
    int cluttered = count_cluttered_rooms(s.rooms_mask);
    int blocked = count_blocked_rooms(s.rooms_mask);
    int clock_rem = s.clock_remaining();
    int shields = s.clock_shields.sz;

    float score = 8.0f * static_cast<float>(s.done_chores.sz) +
                  3.0f * static_cast<float>(carried) +
                  2.2f * static_cast<float>(s.ready_tool_counts[TOOL_EARLY_PREP]) +
                  1.2f * static_cast<float>(s.ready_tool_counts[TOOL_SNACK_SUMMONS]) +
                  1.0f * static_cast<float>(s.ready_tool_counts[TOOL_ICE_COFFEE]) +
                  1.5f * static_cast<float>(clock_rem) +
                  1.2f * static_cast<float>(shields) -
                  0.8f * static_cast<float>(cluttered) -
                  1.5f * static_cast<float>(blocked);

    // Clairvoyant bonus: reward Abba standing on the exact Cluttered-First target of event_deck[0]!
    if (s.event_deck.sz > 0 && s.event_deck[0] >= 10) {
        uint8_t sidx = static_cast<uint8_t>(s.event_deck[0] - 10);
        uint8_t z1 = SLOW_ZONE1_BY_IDX[sidx];
        int8_t t1 = pick_cluttered_first_in_zone(ctx, s.rooms_mask, z1);
        if (t1 >= 0 && get_room_state(s.rooms_mask, static_cast<uint8_t>(t1)) == ROOM_CLUTTERED &&
            s.helper_pos[HELPER_ABBA] == static_cast<uint8_t>(t1)) {
            score += 1.0f;
        }
        if (SLOW_KIND_BY_IDX[sidx] == SLOW_DOUBLE_TROUBLE) {
            uint8_t z2 = static_cast<uint8_t>(SLOW_ZONE2_BY_IDX[sidx]);
            int8_t t2 = pick_cluttered_first_in_zone(ctx, s.rooms_mask, z2);
            if (t2 >= 0 && get_room_state(s.rooms_mask, static_cast<uint8_t>(t2)) == ROOM_CLUTTERED &&
                s.helper_pos[HELPER_ABBA] == static_cast<uint8_t>(t2)) {
                score += 1.0f;
            }
        }
    }

    int dist_sum = 0;
    for (uint8_t h = 0; h < 4; ++h) {
        int best_d = 4;
        bool has_target = false;
        if (!s.carried_errands[h].empty()) {
            has_target = true;
            for (uint8_t cid : s.carried_errands[h]) {
                uint8_t ez = static_cast<uint8_t>(CHORE_END_ZONE[cid]);
                for (uint8_t i = 0; i < ctx.zone_slot_counts[ez]; ++i) {
                    uint8_t sl = ctx.zone_slots[ez][i];
                    if (get_room_state(s.rooms_mask, sl) == ROOM_BLOCKED) continue;
                    int d = helper_dist(h, s.helper_pos[h], sl);
                    if (d < best_d) best_d = d;
                }
            }
        } else if (!s.chore_row.empty()) {
            has_target = true;
            for (uint8_t cid : s.chore_row) {
                uint8_t sz = CHORE_START_ZONE[cid];
                for (uint8_t i = 0; i < ctx.zone_slot_counts[sz]; ++i) {
                    uint8_t sl = ctx.zone_slots[sz][i];
                    if (get_room_state(s.rooms_mask, sl) == ROOM_BLOCKED) continue;
                    int d = helper_dist(h, s.helper_pos[h], sl);
                    if (d < best_d) best_d = d;
                }
            }
        }
        if (has_target) dist_sum += best_d;
    }
    score -= 0.25f * static_cast<float>(dist_sum);
    return score;
}

// Compact per-turn trace pool: appends ONLY surviving beam states (zero wasted DFS nodes!).
struct TurnTraceNode {
    int32_t parent = -1;
    SmallVec<uint8_t, 12> turn_acts;
};

struct BeamNode {
    GameState state;
    int32_t trace_idx = -1;
    float score = 0.0f;
};

struct BeamCandidate {
    GameState state;
    int32_t parent_trace_idx = -1;
    SmallVec<uint8_t, 12> turn_acts;
    float score = 0.0f;
};

struct WithinTurnEnd {
    GameState state;
    SmallVec<uint8_t, 12> turn_acts;
    float score = 0.0f;
};

struct BucketKey {
    uint8_t missions_done;
    uint8_t clock_rem;
    uint8_t shields;
    uint8_t blk_cap;

    bool operator==(const BucketKey& o) const noexcept {
        return missions_done == o.missions_done && clock_rem == o.clock_rem &&
               shields == o.shields && blk_cap == o.blk_cap;
    }
};

struct BucketKeyHash {
    size_t operator()(const BucketKey& b) const noexcept {
        return (static_cast<size_t>(b.missions_done) << 16) ^
               (static_cast<size_t>(b.clock_rem) << 8) ^
               (static_cast<size_t>(b.shields) << 4) ^
               static_cast<size_t>(b.blk_cap);
    }
};

std::vector<uint8_t> reconstruct_trace(
    const std::vector<TurnTraceNode>& pool,
    int32_t parent_tip,
    const SmallVec<uint8_t, 12>& final_acts) {
    std::vector<SmallVec<uint8_t, 12>> rev_turns;
    rev_turns.push_back(final_acts);
    for (int32_t cur = parent_tip; cur >= 0; cur = pool[static_cast<size_t>(cur)].parent) {
        rev_turns.push_back(pool[static_cast<size_t>(cur)].turn_acts);
    }
    std::vector<uint8_t> out;
    out.reserve(rev_turns.size() * 3);
    for (auto it = rev_turns.rbegin(); it != rev_turns.rend(); ++it) {
        for (uint8_t a : *it) out.push_back(a);
    }
    return out;
}

OracleResult run_oracle_pass(
    const RuleSet& rs,
    uint32_t seed,
    uint16_t beam_width,
    size_t max_ends_per_parent,
    uint32_t max_wt_nodes,
    uint8_t max_handoffs,
    uint8_t max_turns) {
    OracleResult res{};
    res.seed = seed;
    res.beam_used = beam_width;
    res.total_missions = rs.total_chores;

    BoardContext ctx;
    GameState s0;
    create_initial_game_state(rs, seed, ctx, s0);

    std::vector<TurnTraceNode> trace_pool;
    trace_pool.reserve(static_cast<size_t>(beam_width) * 16);

    std::vector<BeamNode> beam;
    beam.push_back({s0, -1, score_oracle_state(ctx, s0)});
    res.best_missions_done = s0.done_chores.sz;

    std::unordered_map<BeliefKey, size_t, BeliefKeyHash> next_dedup;
    next_dedup.reserve(static_cast<size_t>(beam_width) * 8);
    std::vector<BeamCandidate> next_all;
    next_all.reserve(static_cast<size_t>(beam_width) * 8);

    std::vector<WithinTurnEnd> turn_ends;
    turn_ends.reserve(max_ends_per_parent + 32);

    FastStampMap<4096> wt_visited;
    FastStampMap<4096> wt_end_dedup;

    struct Frame {
        GameState s;
        TurnCanonState canon;
        SmallVec<uint8_t, 12> turn_acts;
        uint8_t depth;
        uint8_t handoffs_used;
    };
    std::vector<Frame> stack;
    stack.reserve(256);

    for (uint8_t t = 1; t <= max_turns && !beam.empty(); ++t) {
        next_dedup.clear();
        next_all.clear();

        for (const auto& bn : beam) {
            turn_ends.clear();
            wt_visited.clear();
            wt_end_dedup.clear();
            stack.clear();

            TurnCanonState c0{};
            SmallVec<uint8_t, 12> empty_acts;
            stack.push_back({bn.state, c0, empty_acts, 0, 0});

            uint32_t wt_pops = 0;
            while (!stack.empty() && wt_pops < max_wt_nodes) {
                Frame fr = stack.back();
                stack.pop_back();
                ++wt_pops;

                if (fr.s.phase == Phase::WON) {
                    res.solved = true;
                    res.winning_actions = reconstruct_trace(trace_pool, bn.trace_idx, fr.turn_acts);
                    res.verified = verify_oracle_trace(
                        rs, seed, res.winning_actions,
                        res.win_round, res.win_turn,
                        res.clock_remaining, res.shields_left);
                    res.best_missions_done = rs.total_chores;
                    return res;
                }
                if (fr.s.phase == Phase::EVENT_READY) {
                    BeliefKey ek = hash_oracle_state(fr.s, nullptr);
                    float sc = score_oracle_state(ctx, fr.s);
                    uint32_t slot_idx = 0;
                    if (wt_end_dedup.insert_or_get(ek, static_cast<uint32_t>(turn_ends.size()), slot_idx)) {
                        turn_ends.push_back({fr.s, fr.turn_acts, sc});
                    } else if (sc > turn_ends[slot_idx].score) {
                        turn_ends[slot_idx].score = sc;
                        turn_ends[slot_idx].turn_acts = fr.turn_acts;
                    }
                    continue;
                }
                if ((fr.s.phase != Phase::TURN && fr.s.phase != Phase::SUBSTEP) || fr.depth >= 9) {
                    continue;
                }

                BeliefKey mk = hash_oracle_state(fr.s, &fr.canon);
                uint32_t dummy = 0;
                if (!wt_visited.insert_or_get(mk, 1u, dummy)) continue;

                SmallVec<uint8_t, 32> acts;
                get_canonical_actions_from_state(ctx, fr.s, fr.canon, acts);
                // Sort descending by priority so LIFO stack pops highest-priority actions FIRST!
                std::sort(acts.begin(), acts.end(), [](uint8_t a, uint8_t b) {
                    return oracle_act_priority(a) > oracle_act_priority(b);
                });

                for (uint8_t act : acts) {
                    bool is_ho = (act >= ACT_GIVE_BASE && act < ACT_TAKE_BASE + 16);
                    if (is_ho && fr.handoffs_used >= max_handoffs) continue;

                    GameState ns = fr.s;
                    TurnCanonState nc = fr.canon;
                    if (!apply_canonical_action(ctx, ns, nc, act)) continue;

                    SmallVec<uint8_t, 12> nacts = fr.turn_acts;
                    if (nacts.sz < 12) nacts.push_back(act);
                    else continue;

                    if (ns.phase == Phase::WON) {
                        res.solved = true;
                        res.winning_actions = reconstruct_trace(trace_pool, bn.trace_idx, nacts);
                        res.verified = verify_oracle_trace(
                            rs, seed, res.winning_actions,
                            res.win_round, res.win_turn,
                            res.clock_remaining, res.shields_left);
                        res.best_missions_done = rs.total_chores;
                        return res;
                    }
                    if (ns.phase == Phase::EVENT_READY) {
                        BeliefKey ek = hash_oracle_state(ns, nullptr);
                        float sc = score_oracle_state(ctx, ns);
                        uint32_t slot_idx = 0;
                        if (wt_end_dedup.insert_or_get(ek, static_cast<uint32_t>(turn_ends.size()), slot_idx)) {
                            turn_ends.push_back({ns, nacts, sc});
                        } else if (sc > turn_ends[slot_idx].score) {
                            turn_ends[slot_idx].score = sc;
                            turn_ends[slot_idx].turn_acts = nacts;
                        }
                        continue;
                    }
                    stack.push_back({ns, nc, nacts,
                                     static_cast<uint8_t>(fr.depth + 1),
                                     static_cast<uint8_t>(fr.handoffs_used + (is_ho ? 1 : 0))});
                }
            }

            if (turn_ends.size() > max_ends_per_parent) {
                std::partial_sort(
                    turn_ends.begin(),
                    turn_ends.begin() + static_cast<ptrdiff_t>(max_ends_per_parent),
                    turn_ends.end(),
                    [](const WithinTurnEnd& a, const WithinTurnEnd& b) { return a.score > b.score; });
                turn_ends.resize(max_ends_per_parent);
            }

            auto enqueue_next_turn = [&](const GameState& st, const SmallVec<uint8_t, 12>& tacts) {
                if (st.done_chores.sz > res.best_missions_done) res.best_missions_done = st.done_chores.sz;
                BeliefKey nk = hash_oracle_state(st, nullptr);
                float nsc = score_oracle_state(ctx, st);
                auto it = next_dedup.find(nk);
                if (it == next_dedup.end()) {
                    next_dedup.emplace(nk, next_all.size());
                    next_all.push_back({st, bn.trace_idx, tacts, nsc});
                } else if (nsc > next_all[it->second].score) {
                    next_all[it->second].score = nsc;
                    next_all[it->second].parent_trace_idx = bn.trace_idx;
                    next_all[it->second].turn_acts = tacts;
                }
            };

            auto finalize_post_event = [&](GameState st, SmallVec<uint8_t, 12> tacts) {
                if (st.phase == Phase::LOST) {
                    if (st.done_chores.sz > res.best_missions_done) res.best_missions_done = st.done_chores.sz;
                    return;
                }
                if (st.phase == Phase::EVENT_RESOLVED) {
                    advance_after_event(ctx, st, nullptr);
                }
                if (st.phase == Phase::LOST) {
                    if (st.done_chores.sz > res.best_missions_done) res.best_missions_done = st.done_chores.sz;
                    return;
                }
                if (st.phase == Phase::SUBSTEP && st.substep_kind == SubstepKind::BATON_PICK) {
                    for (uint8_t h = 0; h < 4; ++h) {
                        if ((st.acted_helpers_mask & (1u << h)) == 0 && tacts.sz < 12) {
                            GameState s2 = st;
                            SmallVec<uint8_t, 12> a2 = tacts;
                            if (apply_baton_pick(ctx, s2, h)) {
                                a2.push_back(static_cast<uint8_t>(ACT_SNACK_BASE + h));
                                enqueue_next_turn(s2, a2);
                            }
                        }
                    }
                    return;
                }
                if (st.phase == Phase::TURN) {
                    enqueue_next_turn(st, tacts);
                }
            };

            for (const auto& te : turn_ends) {
                GameState ns = te.state;
                resolve_event_flip(ctx, ns, nullptr);
                if (ns.phase == Phase::LOST) {
                    if (ns.done_chores.sz > res.best_missions_done) res.best_missions_done = ns.done_chores.sz;
                    continue;
                }
                if (ns.phase == Phase::SUBSTEP && ns.substep_kind == SubstepKind::RUSH_DECISION) {
                    // Branch STOP
                    if (te.turn_acts.sz < 12) {
                        GameState ns_stop = ns;
                        SmallVec<uint8_t, 12> a_stop = te.turn_acts;
                        a_stop.push_back(ACT_END_TURN);
                        if (apply_rush_choice(ctx, ns_stop, false, nullptr)) {
                            finalize_post_event(ns_stop, a_stop);
                        }
                    }
                    // Branch PUSH (bounded to 2 consecutive pushes for oracle beam tractability)
                    if (ns.rush_pushes < 2 && te.turn_acts.sz < 12) {
                        GameState ns_push = ns;
                        SmallVec<uint8_t, 12> a_push = te.turn_acts;
                        a_push.push_back(ACT_IC_CONFIRM);
                        if (apply_rush_choice(ctx, ns_push, true, nullptr)) {
                            if (ns_push.phase == Phase::TURN) enqueue_next_turn(ns_push, a_push);
                            else finalize_post_event(ns_push, a_push);
                        }
                    }
                    continue;
                }
                finalize_post_event(ns, te.turn_acts);
            }
        }

        // Select surviving beam states & append ONLY survivors into trace_pool!
        beam.clear();
        if (next_all.size() <= beam_width) {
            beam.reserve(next_all.size());
            for (const auto& c : next_all) {
                int32_t new_tid = static_cast<int32_t>(trace_pool.size());
                trace_pool.push_back({c.parent_trace_idx, c.turn_acts});
                beam.push_back({c.state, new_tid, c.score});
            }
            continue;
        }

        std::unordered_map<BucketKey, std::vector<size_t>, BucketKeyHash> buckets;
        for (size_t i = 0; i < next_all.size(); ++i) {
            const auto& ns = next_all[i].state;
            BucketKey bk{
                ns.done_chores.sz,
                ns.clock_remaining(),
                ns.clock_shields.sz,
                static_cast<uint8_t>(std::min<uint8_t>(count_blocked_rooms(ns.rooms_mask), 3)),
            };
            buckets[bk].push_back(i);
        }

        std::vector<std::vector<size_t>*> b_ptrs;
        b_ptrs.reserve(buckets.size());
        for (auto& kv : buckets) {
            auto& vec = kv.second;
            std::sort(vec.begin(), vec.end(), [&](size_t a, size_t b) {
                return next_all[a].score > next_all[b].score;
            });
            b_ptrs.push_back(&vec);
        }

        beam.reserve(beam_width);
        size_t rank = 0;
        while (beam.size() < beam_width) {
            bool added_any = false;
            for (auto* vec : b_ptrs) {
                if (rank < vec->size()) {
                    const auto& c = next_all[(*vec)[rank]];
                    int32_t new_tid = static_cast<int32_t>(trace_pool.size());
                    trace_pool.push_back({c.parent_trace_idx, c.turn_acts});
                    beam.push_back({c.state, new_tid, c.score});
                    added_any = true;
                    if (beam.size() >= beam_width) break;
                }
            }
            if (!added_any) break;
            ++rank;
        }
    }

    return res;
}

}  // namespace

bool verify_oracle_trace(
    const RuleSet& rs,
    uint32_t seed,
    const std::vector<uint8_t>& actions,
    uint8_t& out_round,
    uint16_t& out_turn,
    uint8_t& out_clock_rem,
    uint8_t& out_shields_left) {
    BoardContext ctx;
    GameState s;
    create_initial_game_state(rs, seed, ctx, s);
    TurnCanonState canon{};
    if (!verify_72_cards(ctx, s, nullptr)) return false;

    for (uint8_t act : actions) {
        while (s.phase == Phase::EVENT_READY || s.phase == Phase::EVENT_RESOLVED) {
            if (s.phase == Phase::EVENT_READY) resolve_event_flip(ctx, s, nullptr);
            if (s.phase == Phase::EVENT_RESOLVED) advance_after_event(ctx, s, nullptr);
            canon.reset_for_new_turn();
            if (!verify_72_cards(ctx, s, nullptr)) return false;
            if (s.phase == Phase::LOST) return false;
        }
        if (s.phase == Phase::WON) break;
        if (!apply_canonical_action(ctx, s, canon, act)) return false;
        if (!verify_72_cards(ctx, s, nullptr)) return false;
        if (s.phase == Phase::EVENT_READY) {
            resolve_event_flip(ctx, s, nullptr);
            if (!verify_72_cards(ctx, s, nullptr)) return false;
            if (s.phase == Phase::LOST) return false;
        }
        if (s.phase == Phase::EVENT_RESOLVED) {
            advance_after_event(ctx, s, nullptr);
            canon.reset_for_new_turn();
            if (!verify_72_cards(ctx, s, nullptr)) return false;
            if (s.phase == Phase::LOST) return false;
        }
    }

    if (s.phase != Phase::WON) return false;
    out_round = s.round_num;
    out_turn = s.total_turns;
    out_clock_rem = s.clock_remaining();
    out_shields_left = s.clock_shields.sz;
    return true;
}

OracleResult solve_clairvoyant_oracle(
    const RuleSet& rs,
    uint32_t seed,
    uint16_t beam1,
    uint16_t beam2,
    uint8_t max_turns) {
    auto t0 = std::chrono::steady_clock::now();
    OracleResult r1 = run_oracle_pass(rs, seed, beam1, 64, 180, 2, max_turns);
    if (r1.solved) {
        r1.elapsed_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return r1;
    }
    if (beam2 > beam1) {
        OracleResult r2 = run_oracle_pass(rs, seed, beam2, 160, 450, 3, max_turns);
        if (r2.best_missions_done < r1.best_missions_done) r2.best_missions_done = r1.best_missions_done;
        r2.elapsed_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return r2;
    }
    r1.elapsed_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return r1;
}

}  // namespace shabbat
