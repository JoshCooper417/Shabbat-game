#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "canonical_actions.hpp"
#include "features.hpp"
#include "prng.hpp"

namespace shabbat {

constexpr int NN_SLOT_HID = 24;
constexpr int NN_POOL_DIM = NN_SLOT_HID * 2;                    // 48 (mean + max pool)
constexpr int NN_TRUNK_IN = NN_POOL_DIM + GLOB_FEAT_DIM;        // 144
constexpr int NN_HID1 = 64;
constexpr int NN_HID2 = 32;
constexpr int NN_SLOT_HEAD_IN = NN_SLOT_HID + NN_HID2;          // 56
constexpr int NN_SLOT_HEAD_HID = 16;
constexpr int NN_GLOB_ACT_COUNT = NUM_CANONICAL_ACTIONS - 18;   // 46 (actions 18..63)

// Shared spatial-equivariant trunk + Value or Policy output head.
// Stored as flat contiguous float arrays for fast AVX2/AVX-512 loops & clean AdamW.
struct EquivariantNet {
    bool is_policy = false;

    // Parameter offsets inside `params`
    static constexpr size_t W_SLOT_SZ = SLOT_FEAT_DIM * NN_SLOT_HID;        // 768
    static constexpr size_t B_SLOT_SZ = NN_SLOT_HID;                        // 24
    static constexpr size_t W_FC1_SZ = NN_TRUNK_IN * NN_HID1;               // 10,240
    static constexpr size_t B_FC1_SZ = NN_HID1;                             // 64
    static constexpr size_t W_FC2_SZ = NN_HID1 * NN_HID2;                   // 2,048
    static constexpr size_t B_FC2_SZ = NN_HID2;                             // 32
    // Value head
    static constexpr size_t W_VAL_SZ = NN_HID2;                             // 32
    static constexpr size_t B_VAL_SZ = 1;                                   // 1
    // Policy heads: 2-layer shared per-slot MLP [56 -> 16 (ReLU) -> 2] + global [32 -> 46]
    static constexpr size_t W_PSLOT1_SZ = NN_SLOT_HEAD_IN * NN_SLOT_HEAD_HID;  // 896
    static constexpr size_t B_PSLOT1_SZ = NN_SLOT_HEAD_HID;                    // 16
    static constexpr size_t W_PSLOT2_SZ = NN_SLOT_HEAD_HID * 2;                // 32
    static constexpr size_t B_PSLOT2_SZ = 2;                                   // 2
    static constexpr size_t W_PGLOB_SZ = NN_HID2 * NN_GLOB_ACT_COUNT;          // 1,472
    static constexpr size_t B_PGLOB_SZ = NN_GLOB_ACT_COUNT;                    // 46

    static constexpr size_t OFF_W_SLOT = 0;
    static constexpr size_t OFF_B_SLOT = OFF_W_SLOT + W_SLOT_SZ;
    static constexpr size_t OFF_W_FC1 = OFF_B_SLOT + B_SLOT_SZ;
    static constexpr size_t OFF_B_FC1 = OFF_W_FC1 + W_FC1_SZ;
    static constexpr size_t OFF_W_FC2 = OFF_B_FC1 + B_FC1_SZ;
    static constexpr size_t OFF_B_FC2 = OFF_W_FC2 + W_FC2_SZ;
    static constexpr size_t OFF_HEAD = OFF_B_FC2 + B_FC2_SZ;

    static constexpr size_t VALUE_PARAM_COUNT = OFF_HEAD + W_VAL_SZ + B_VAL_SZ;
    static constexpr size_t POLICY_PARAM_COUNT =
        OFF_HEAD + W_PSLOT1_SZ + B_PSLOT1_SZ + W_PSLOT2_SZ + B_PSLOT2_SZ + W_PGLOB_SZ + B_PGLOB_SZ;

    std::vector<float> params;

    // Intermediate forward activations for backprop (stack-allocated per sample)
    struct ForwardCache {
        float slot_pre[9][NN_SLOT_HID];
        float slot_act[9][NN_SLOT_HID];
        float slot_head_act[9][NN_SLOT_HEAD_HID];
        uint8_t max_slot_idx[NN_SLOT_HID];
        float trunk_in[NN_TRUNK_IN];
        float h1[NN_HID1];
        float h2[NN_HID2];
        float v_logit;
        float v_prob;
        float p_logits[NUM_CANONICAL_ACTIONS];
    };

    void init(bool policy_mode, FastRng& rng);

    // Inference (thread-safe, read-only, zero heap allocation)
    float eval_value(const ObsFeatures& feat) const noexcept;
    void eval_policy_logits(const ObsFeatures& feat, float out_logits[NUM_CANONICAL_ACTIONS]) const noexcept;
    void eval_policy_probs(const ObsFeatures& feat, uint64_t legal_mask, float out_probs[NUM_CANONICAL_ACTIONS]) const noexcept;

    // Forward + analytical backward pass accumulating gradients into `grads`.
    // ValueNet: returns Binary Cross-Entropy loss against target z in [0, 1].
    float forward_backward_value(const ObsFeatures& feat, float target_v, float* grads) const noexcept;

    // PolicyNet: returns Masked Cross-Entropy loss against target distribution pi[64].
    float forward_backward_policy(
        const ObsFeatures& feat,
        uint64_t legal_mask,
        const float target_pi[NUM_CANONICAL_ACTIONS],
        float* grads) const noexcept;
};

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
        float max_grad_norm = 2.0f) noexcept;
};

struct MiniAlphaZeroModel {
    EquivariantNet value_net;
    EquivariantNet policy_net;
    bool initialized = false;

    void init(uint64_t seed) {
        FastRng rng(seed);
        value_net.init(false, rng);
        policy_net.init(true, rng);
        initialized = true;
    }

    bool save(const std::string& path) const;
    bool load(const std::string& path);
};

}  // namespace shabbat
