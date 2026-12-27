#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "canonical_actions.hpp"
#include "features.hpp"
#include "prng.hpp"

namespace shabbat {

// MAZ2: Shared-Trunk 3x3 Grid-ResNet (~416K parameters)
constexpr int MAZ2_D = 96;
constexpr int MAZ2_BLOCKS = 4;
constexpr int MAZ2_TRUNK_IN = MAZ2_D * 4;                    // 384 ([mean(H), max(H), g, H[active]])
constexpr int MAZ2_TRUNK_HID = 192;
constexpr int MAZ2_AUX_COUNT = 3;                            // missions_left, spare_clocks, blocked
constexpr int MAZ2_VAL_OUT = 1 + MAZ2_AUX_COUNT;             // 4
constexpr int MAZ2_SLOT_HEAD_IN = MAZ2_D + MAZ2_TRUNK_HID;   // 288
constexpr int MAZ2_SLOT_HEAD_HID = 64;
constexpr int MAZ2_ACTIVE_GLOB_ACT_COUNT = NUM_CANONICAL_ACTIONS - 18;  // 46 (actions 18..63)
constexpr int MAZ2_GLOB_ACT_COUNT = MAZ2_ACTIVE_GLOB_ACT_COUNT + MAZ2_SPARE_ACTS;

struct AuxTargets {
    float missions_left_frac = 0.0f;  // final_missions_left / total_chores in [0, 1]
    float spare_clocks_frac = 0.0f;   // spare_clocks_on_win / clock_length in [0, 1]
    float blocked_frac = 0.0f;        // final_blocked / 9.0f in [0, 1]
};

struct GridResNet {
    // Input projections
    static constexpr size_t W_SLOT_SZ = MAZ2_D * SLOT_FEAT_DIM;          // 3,072
    static constexpr size_t B_SLOT_SZ = MAZ2_D;                          // 96
    static constexpr size_t W_GLOB_SZ = MAZ2_D * GLOB_FEAT_DIM;          // 13,824
    static constexpr size_t B_GLOB_SZ = MAZ2_D;                          // 96

    // Per-block sizes (repeated MAZ2_BLOCKS times)
    static constexpr size_t BLK_W1_SZ = MAZ2_D * (3 * MAZ2_D);           // 27,648
    static constexpr size_t BLK_WG_SZ = MAZ2_D * MAZ2_D;                 // 9,216
    static constexpr size_t BLK_B1_SZ = MAZ2_D;                          // 96
    static constexpr size_t BLK_W2_SZ = MAZ2_D * MAZ2_D;                 // 9,216
    static constexpr size_t BLK_B2_SZ = MAZ2_D;                          // 96
    static constexpr size_t BLK_GS_SZ = MAZ2_D;                          // 96 (RMSNorm gamma_slot)
    static constexpr size_t BLK_WGU_SZ = MAZ2_D * (3 * MAZ2_D);          // 27,648
    static constexpr size_t BLK_BGU_SZ = MAZ2_D;                         // 96
    static constexpr size_t BLK_GG_SZ = MAZ2_D;                          // 96 (RMSNorm gamma_glob)

    static constexpr size_t BLK_OFF_W1 = 0;
    static constexpr size_t BLK_OFF_WG = BLK_OFF_W1 + BLK_W1_SZ;
    static constexpr size_t BLK_OFF_B1 = BLK_OFF_WG + BLK_WG_SZ;
    static constexpr size_t BLK_OFF_W2 = BLK_OFF_B1 + BLK_B1_SZ;
    static constexpr size_t BLK_OFF_B2 = BLK_OFF_W2 + BLK_W2_SZ;
    static constexpr size_t BLK_OFF_GS = BLK_OFF_B2 + BLK_B2_SZ;
    static constexpr size_t BLK_OFF_WGU = BLK_OFF_GS + BLK_GS_SZ;
    static constexpr size_t BLK_OFF_BGU = BLK_OFF_WGU + BLK_WGU_SZ;
    static constexpr size_t BLK_OFF_GG = BLK_OFF_BGU + BLK_BGU_SZ;
    static constexpr size_t BLOCK_SZ = BLK_OFF_GG + BLK_GG_SZ;           // 74,208

    // Post-trunk + Multi-task heads
    static constexpr size_t W_TRUNK_SZ = MAZ2_TRUNK_HID * MAZ2_TRUNK_IN; // 73,728
    static constexpr size_t B_TRUNK_SZ = MAZ2_TRUNK_HID;                 // 192
    static constexpr size_t W_VAL_SZ = MAZ2_VAL_OUT * MAZ2_TRUNK_HID;    // 768
    static constexpr size_t B_VAL_SZ = MAZ2_VAL_OUT;                     // 4
    static constexpr size_t W_PS1_SZ = MAZ2_SLOT_HEAD_HID * MAZ2_SLOT_HEAD_IN; // 18,432
    static constexpr size_t B_PS1_SZ = MAZ2_SLOT_HEAD_HID;               // 64
    static constexpr size_t W_PS2_SZ = 2 * MAZ2_SLOT_HEAD_HID;           // 128
    static constexpr size_t B_PS2_SZ = 2;                                // 2
    static constexpr size_t W_PG_SZ = MAZ2_GLOB_ACT_COUNT * MAZ2_TRUNK_HID;    // 8,832
    static constexpr size_t B_PG_SZ = MAZ2_GLOB_ACT_COUNT;               // 46

    // Parameter offsets
    static constexpr size_t OFF_W_SLOT = 0;
    static constexpr size_t OFF_B_SLOT = OFF_W_SLOT + W_SLOT_SZ;
    static constexpr size_t OFF_W_GLOB = OFF_B_SLOT + B_SLOT_SZ;
    static constexpr size_t OFF_B_GLOB = OFF_W_GLOB + W_GLOB_SZ;
    static constexpr size_t OFF_BLOCKS = OFF_B_GLOB + B_GLOB_SZ;
    static constexpr size_t OFF_W_TRUNK = OFF_BLOCKS + MAZ2_BLOCKS * BLOCK_SZ;
    static constexpr size_t OFF_B_TRUNK = OFF_W_TRUNK + W_TRUNK_SZ;
    static constexpr size_t OFF_W_VAL = OFF_B_TRUNK + B_TRUNK_SZ;
    static constexpr size_t OFF_B_VAL = OFF_W_VAL + W_VAL_SZ;
    static constexpr size_t OFF_W_PS1 = OFF_B_VAL + B_VAL_SZ;
    static constexpr size_t OFF_B_PS1 = OFF_W_PS1 + W_PS1_SZ;
    static constexpr size_t OFF_W_PS2 = OFF_B_PS1 + B_PS1_SZ;
    static constexpr size_t OFF_B_PS2 = OFF_W_PS2 + W_PS2_SZ;
    static constexpr size_t OFF_W_PG = OFF_B_PS2 + B_PS2_SZ;
    static constexpr size_t OFF_B_PG = OFF_W_PG + W_PG_SZ;
    static constexpr size_t PARAM_COUNT = OFF_B_PG + B_PG_SZ;            // 416,116

    std::vector<float> params;

    void init(FastRng& rng);

    // Fast shared-trunk inference (thread-safe, read-only, zero heap allocation)
    void eval_both(
        const ObsFeatures& feat,
        uint64_t legal_mask,
        float& out_value,
        float out_probs[NUM_CANONICAL_ACTIONS]) const noexcept;

    float eval_value(const ObsFeatures& feat) const noexcept;
    void eval_policy_logits(const ObsFeatures& feat, float out_logits[NUM_CANONICAL_ACTIONS]) const noexcept;
    void eval_spare_policy_logits(const ObsFeatures& feat, float* out_spare) const noexcept;
    void eval_policy_probs(const ObsFeatures& feat, uint64_t legal_mask, float out_probs[NUM_CANONICAL_ACTIONS]) const noexcept;

    // Combined shared-trunk forward + analytical backward pass.
    // Returns total loss; outputs individual v_loss, aux_loss, p_loss if pointers non-null.
    float forward_backward(
        const ObsFeatures& feat,
        float target_v,
        const AuxTargets& aux,
        bool has_policy,
        uint64_t legal_mask,
        const float target_pi[NUM_CANONICAL_ACTIONS],
        float* grads,
        float aux_weight = 0.25f,
        float* out_v_loss = nullptr,
        float* out_p_loss = nullptr) const noexcept;

    // Int8 per-row quantized JSON export + dequantize-in-place for accuracy verification
    bool export_int8_json(const std::string& path) const;
    void simulate_int8_quantization();
};

// Dimension-generic MAZ2 layout & partial-weight transfer helpers (Phase 5)
size_t maz2_param_count_for_dims(int slot_dim, int glob_dim, int glob_act_count) noexcept;
bool load_partial_maz2_params(
    const std::vector<float>& src,
    int src_slot,
    int src_glob,
    int src_gacts,
    std::vector<float>& dst,
    int dst_slot,
    int dst_glob,
    int dst_gacts) noexcept;
bool save_maz2_v4_file(
    const std::string& path,
    const std::vector<float>& params,
    int slot_dim,
    int glob_dim,
    int glob_act_count);

struct AdamWState {
    std::vector<float> m;
    std::vector<float> v;
    uint32_t step = 0;

    void init(size_t n_params) {
        m.assign(n_params, 0.0f);
        v.assign(n_params, 0.0f);
        step = 0;
    }

    void update(
        std::vector<float>& params,
        const std::vector<float>& grads,
        float lr,
        float weight_decay = 1e-4f,
        float max_grad_norm = 2.0f,
        size_t trunk_end = 0,
        float trunk_lr_scale = 1.0f,
        const std::vector<float>* theta_base = nullptr,
        float l2sp = 0.0f) noexcept;
};

struct MiniAlphaZeroModel {
    GridResNet net;
    bool initialized = false;

    void init(uint64_t seed) {
        FastRng rng(seed);
        net.init(rng);
        initialized = true;
    }

    bool save(const std::string& path) const;
    bool load(const std::string& path);
    bool load_partial(const std::string& path);
    bool export_int8_json(const std::string& path) const { return net.export_int8_json(path); }
};

}  // namespace shabbat
