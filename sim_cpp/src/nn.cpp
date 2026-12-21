#include "nn.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace shabbat {

namespace {

constexpr uint32_t MODEL_MAGIC = 0x53484142u;  // "SHAB"
constexpr uint32_t MODEL_VERSION = 2u;

inline float rand_normal(FastRng& rng) noexcept {
    // Box-Muller
    float u1 = std::max(1e-7f, rng.next_float());
    float u2 = rng.next_float();
    return std::sqrt(-2.0f * std::log(u1)) * std::cos(6.28318530718f * u2);
}

inline void kaiming_fill(float* w, size_t n, int fan_in, FastRng& rng, float scale = 1.0f) noexcept {
    float stddev = scale * std::sqrt(2.0f / static_cast<float>(fan_in));
    for (size_t i = 0; i < n; ++i) {
        w[i] = rand_normal(rng) * stddev;
    }
}

inline float sigmoid_f(float x) noexcept {
    if (x >= 0.0f) {
        float z = std::exp(-x);
        return 1.0f / (1.0f + z);
    }
    float z = std::exp(x);
    return z / (1.0f + z);
}

void forward_trunk(
    const EquivariantNet& net,
    const ObsFeatures& feat,
    EquivariantNet::ForwardCache& c) noexcept {
    const float* p = net.params.data();
    const float* w_slot = p + EquivariantNet::OFF_W_SLOT;  // [NN_SLOT_HID][SLOT_FEAT_DIM]
    const float* b_slot = p + EquivariantNet::OFF_B_SLOT;
    const float* w_fc1 = p + EquivariantNet::OFF_W_FC1;    // [NN_HID1][NN_TRUNK_IN]
    const float* b_fc1 = p + EquivariantNet::OFF_B_FC1;
    const float* w_fc2 = p + EquivariantNet::OFF_W_FC2;    // [NN_HID2][NN_HID1]
    const float* b_fc2 = p + EquivariantNet::OFF_B_FC2;

    float mean_pool[NN_SLOT_HID]{};
    float max_pool[NN_SLOT_HID];
    for (int o = 0; o < NN_SLOT_HID; ++o) {
        max_pool[o] = -1e30f;
        c.max_slot_idx[o] = 0;
    }

    // Shared per-slot encoder across all 9 slots
    for (int sl = 0; sl < 9; ++sl) {
        const float* x = feat.slot_x[sl];
        for (int o = 0; o < NN_SLOT_HID; ++o) {
            const float* row = w_slot + o * SLOT_FEAT_DIM;
            float sum = b_slot[o];
            for (int i = 0; i < SLOT_FEAT_DIM; ++i) {
                sum += row[i] * x[i];
            }
            c.slot_pre[sl][o] = sum;
            float a = sum > 0.0f ? sum : 0.0f;
            c.slot_act[sl][o] = a;
            mean_pool[o] += a;
            if (a > max_pool[o]) {
                max_pool[o] = a;
                c.max_slot_idx[o] = static_cast<uint8_t>(sl);
            }
        }
    }

    constexpr float inv9 = 1.0f / 9.0f;
    for (int o = 0; o < NN_SLOT_HID; ++o) {
        c.trunk_in[o] = mean_pool[o] * inv9;
        c.trunk_in[NN_SLOT_HID + o] = max_pool[o];
    }
    std::memcpy(c.trunk_in + NN_POOL_DIM, feat.glob_x, GLOB_FEAT_DIM * sizeof(float));

    // FC1 + ReLU
    for (int o = 0; o < NN_HID1; ++o) {
        const float* row = w_fc1 + o * NN_TRUNK_IN;
        float sum = b_fc1[o];
        for (int i = 0; i < NN_TRUNK_IN; ++i) {
            sum += row[i] * c.trunk_in[i];
        }
        c.h1[o] = sum > 0.0f ? sum : 0.0f;
    }

    // FC2 + ReLU
    for (int o = 0; o < NN_HID2; ++o) {
        const float* row = w_fc2 + o * NN_HID1;
        float sum = b_fc2[o];
        for (int i = 0; i < NN_HID1; ++i) {
            sum += row[i] * c.h1[i];
        }
        c.h2[o] = sum > 0.0f ? sum : 0.0f;
    }
}

void backward_trunk(
    const EquivariantNet& net,
    const ObsFeatures& feat,
    const EquivariantNet::ForwardCache& c,
    const float d_h2_in[NN_HID2],
    const float d_slot_act_extra[9][NN_SLOT_HID],  // nullable
    float* grads) noexcept {
    const float* p = net.params.data();
    const float* w_fc1 = p + EquivariantNet::OFF_W_FC1;
    const float* w_fc2 = p + EquivariantNet::OFF_W_FC2;

    float* gw_slot = grads + EquivariantNet::OFF_W_SLOT;
    float* gb_slot = grads + EquivariantNet::OFF_B_SLOT;
    float* gw_fc1 = grads + EquivariantNet::OFF_W_FC1;
    float* gb_fc1 = grads + EquivariantNet::OFF_B_FC1;
    float* gw_fc2 = grads + EquivariantNet::OFF_W_FC2;
    float* gb_fc2 = grads + EquivariantNet::OFF_B_FC2;

    // Backprop through FC2 + ReLU
    float d_h1[NN_HID1]{};
    for (int o = 0; o < NN_HID2; ++o) {
        if (c.h2[o] <= 0.0f) continue;
        float g = d_h2_in[o];
        gb_fc2[o] += g;
        float* grow = gw_fc2 + o * NN_HID1;
        const float* wrow = w_fc2 + o * NN_HID1;
        for (int i = 0; i < NN_HID1; ++i) {
            grow[i] += g * c.h1[i];
            d_h1[i] += g * wrow[i];
        }
    }

    // Backprop through FC1 + ReLU
    float d_trunk_in[NN_TRUNK_IN]{};
    for (int o = 0; o < NN_HID1; ++o) {
        if (c.h1[o] <= 0.0f) continue;
        float g = d_h1[o];
        gb_fc1[o] += g;
        float* grow = gw_fc1 + o * NN_TRUNK_IN;
        const float* wrow = w_fc1 + o * NN_TRUNK_IN;
        for (int i = 0; i < NN_TRUNK_IN; ++i) {
            grow[i] += g * c.trunk_in[i];
            d_trunk_in[i] += g * wrow[i];
        }
    }

    // Backprop through Mean + Max Pool + optional per-slot policy head gradient
    constexpr float inv9 = 1.0f / 9.0f;
    for (int sl = 0; sl < 9; ++sl) {
        const float* x = feat.slot_x[sl];
        for (int o = 0; o < NN_SLOT_HID; ++o) {
            if (c.slot_pre[sl][o] <= 0.0f) continue;
            float g = d_trunk_in[o] * inv9;
            if (c.max_slot_idx[o] == static_cast<uint8_t>(sl)) {
                g += d_trunk_in[NN_SLOT_HID + o];
            }
            if (d_slot_act_extra) {
                g += d_slot_act_extra[sl][o];
            }
            if (g == 0.0f) continue;
            gb_slot[o] += g;
            float* grow = gw_slot + o * SLOT_FEAT_DIM;
            for (int i = 0; i < SLOT_FEAT_DIM; ++i) {
                grow[i] += g * x[i];
            }
        }
    }
}

}  // namespace

void EquivariantNet::init(bool policy_mode, FastRng& rng) {
    is_policy = policy_mode;
    params.assign(policy_mode ? POLICY_PARAM_COUNT : VALUE_PARAM_COUNT, 0.0f);

    kaiming_fill(params.data() + OFF_W_SLOT, W_SLOT_SZ, SLOT_FEAT_DIM, rng);
    kaiming_fill(params.data() + OFF_W_FC1, W_FC1_SZ, NN_TRUNK_IN, rng);
    kaiming_fill(params.data() + OFF_W_FC2, W_FC2_SZ, NN_HID1, rng);

    if (!policy_mode) {
        // Small output head so initial V(s) starts near 0.50
        kaiming_fill(params.data() + OFF_HEAD, W_VAL_SZ, NN_HID2, rng, 0.1f);
    } else {
        // 2-layer shared per-slot MLP: Kaiming on hidden, small output heads so initial Policy starts nearly uniform
        kaiming_fill(params.data() + OFF_HEAD, W_PSLOT1_SZ, NN_SLOT_HEAD_IN, rng, 1.0f);
        size_t off_pslot2 = OFF_HEAD + W_PSLOT1_SZ + B_PSLOT1_SZ;
        kaiming_fill(params.data() + off_pslot2, W_PSLOT2_SZ, NN_SLOT_HEAD_HID, rng, 0.1f);
        size_t off_pglob = off_pslot2 + W_PSLOT2_SZ + B_PSLOT2_SZ;
        kaiming_fill(params.data() + off_pglob, W_PGLOB_SZ, NN_HID2, rng, 0.1f);
    }
}

float EquivariantNet::eval_value(const ObsFeatures& feat) const noexcept {
    ForwardCache c;
    forward_trunk(*this, feat, c);
    const float* w_val = params.data() + OFF_HEAD;
    float b_val = params[OFF_HEAD + W_VAL_SZ];
    float sum = b_val;
    for (int i = 0; i < NN_HID2; ++i) sum += w_val[i] * c.h2[i];
    return sigmoid_f(sum);
}

void EquivariantNet::eval_policy_logits(
    const ObsFeatures& feat,
    float out_logits[NUM_CANONICAL_ACTIONS]) const noexcept {
    ForwardCache c;
    forward_trunk(*this, feat, c);

    const float* w_pslot1 = params.data() + OFF_HEAD;                 // [NN_SLOT_HEAD_HID][NN_SLOT_HEAD_IN]
    const float* b_pslot1 = w_pslot1 + W_PSLOT1_SZ;
    const float* w_pslot2 = b_pslot1 + B_PSLOT1_SZ;                   // [2][NN_SLOT_HEAD_HID]
    const float* b_pslot2 = w_pslot2 + W_PSLOT2_SZ;
    const float* w_pglob = b_pslot2 + B_PSLOT2_SZ;                    // [NN_GLOB_ACT_COUNT][NN_HID2]
    const float* b_pglob = w_pglob + W_PGLOB_SZ;

    // Precompute global h2 contribution to per-slot hidden layer once
    float h_part[NN_SLOT_HEAD_HID];
    for (int k = 0; k < NN_SLOT_HEAD_HID; ++k) {
        const float* w1_h = w_pslot1 + k * NN_SLOT_HEAD_IN + NN_SLOT_HID;
        float s = b_pslot1[k];
        for (int i = 0; i < NN_HID2; ++i) {
            s += w1_h[i] * c.h2[i];
        }
        h_part[k] = s;
    }

    // 2-layer shared per-slot MLP -> Move(0..8) and IC_Pick(9..17)
    const float* w2_0 = w_pslot2;
    const float* w2_1 = w_pslot2 + NN_SLOT_HEAD_HID;
    for (int sl = 0; sl < 9; ++sl) {
        const float* es = c.slot_act[sl];
        float s0 = b_pslot2[0];
        float s1 = b_pslot2[1];
        for (int k = 0; k < NN_SLOT_HEAD_HID; ++k) {
            const float* w1_e = w_pslot1 + k * NN_SLOT_HEAD_IN;
            float pre = h_part[k];
            for (int i = 0; i < NN_SLOT_HID; ++i) {
                pre += w1_e[i] * es[i];
            }
            float a = pre > 0.0f ? pre : 0.0f;
            s0 += w2_0[k] * a;
            s1 += w2_1[k] * a;
        }
        out_logits[ACT_MOVE_BASE + sl] = s0;
        out_logits[ACT_IC_PICK_BASE + sl] = s1;
    }

    // Global action head -> actions 18..63
    for (int a = 0; a < NN_GLOB_ACT_COUNT; ++a) {
        const float* row = w_pglob + a * NN_HID2;
        float sum = b_pglob[a];
        for (int i = 0; i < NN_HID2; ++i) {
            sum += row[i] * c.h2[i];
        }
        out_logits[18 + a] = sum;
    }
}

void EquivariantNet::eval_policy_probs(
    const ObsFeatures& feat,
    uint64_t legal_mask,
    float out_probs[NUM_CANONICAL_ACTIONS]) const noexcept {
    float logits[NUM_CANONICAL_ACTIONS];
    eval_policy_logits(feat, logits);

    float max_l = -1e30f;
    for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
        if (legal_mask & (1ULL << a)) {
            if (logits[a] > max_l) max_l = logits[a];
        }
    }
    float sum_exp = 0.0f;
    for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
        if (legal_mask & (1ULL << a)) {
            float e = std::exp(logits[a] - max_l);
            out_probs[a] = e;
            sum_exp += e;
        } else {
            out_probs[a] = 0.0f;
        }
    }
    if (sum_exp > 0.0f) {
        float inv = 1.0f / sum_exp;
        for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) out_probs[a] *= inv;
    }
}

float EquivariantNet::forward_backward_value(
    const ObsFeatures& feat,
    float target_v,
    float* grads) const noexcept {
    ForwardCache c;
    forward_trunk(*this, feat, c);

    const float* w_val = params.data() + OFF_HEAD;
    float b_val = params[OFF_HEAD + W_VAL_SZ];
    float logit = b_val;
    for (int i = 0; i < NN_HID2; ++i) logit += w_val[i] * c.h2[i];
    float pred = sigmoid_f(logit);

    // Numerically stable BCE loss: max(z,0) - z*y + log(1 + exp(-|z|))
    float abs_l = std::fabs(logit);
    float loss = std::max(logit, 0.0f) - logit * target_v + std::log1p(std::exp(-abs_l));

    // dLoss / dLogit = pred - target_v
    float d_logit = pred - target_v;
    float* gw_val = grads + OFF_HEAD;
    grads[OFF_HEAD + W_VAL_SZ] += d_logit;

    float d_h2[NN_HID2];
    for (int i = 0; i < NN_HID2; ++i) {
        gw_val[i] += d_logit * c.h2[i];
        d_h2[i] = d_logit * w_val[i];
    }

    backward_trunk(*this, feat, c, d_h2, nullptr, grads);
    return loss;
}

float EquivariantNet::forward_backward_policy(
    const ObsFeatures& feat,
    uint64_t legal_mask,
    const float target_pi[NUM_CANONICAL_ACTIONS],
    float* grads) const noexcept {
    ForwardCache c;
    forward_trunk(*this, feat, c);

    const float* w_pslot1 = params.data() + OFF_HEAD;
    const float* b_pslot1 = w_pslot1 + W_PSLOT1_SZ;
    const float* w_pslot2 = b_pslot1 + B_PSLOT1_SZ;
    const float* b_pslot2 = w_pslot2 + W_PSLOT2_SZ;
    const float* w_pglob = b_pslot2 + B_PSLOT2_SZ;
    const float* b_pglob = w_pglob + W_PGLOB_SZ;

    float* gw_pslot1 = grads + OFF_HEAD;
    float* gb_pslot1 = gw_pslot1 + W_PSLOT1_SZ;
    float* gw_pslot2 = gb_pslot1 + B_PSLOT1_SZ;
    float* gb_pslot2 = gw_pslot2 + W_PSLOT2_SZ;
    float* gw_pglob = gb_pslot2 + B_PSLOT2_SZ;
    float* gb_pglob = gw_pglob + W_PGLOB_SZ;

    // Forward 2-layer shared per-slot MLP
    float h_part[NN_SLOT_HEAD_HID];
    for (int k = 0; k < NN_SLOT_HEAD_HID; ++k) {
        const float* w1_h = w_pslot1 + k * NN_SLOT_HEAD_IN + NN_SLOT_HID;
        float s = b_pslot1[k];
        for (int i = 0; i < NN_HID2; ++i) s += w1_h[i] * c.h2[i];
        h_part[k] = s;
    }

    const float* w2_0 = w_pslot2;
    const float* w2_1 = w_pslot2 + NN_SLOT_HEAD_HID;
    for (int sl = 0; sl < 9; ++sl) {
        const float* es = c.slot_act[sl];
        float s0 = b_pslot2[0];
        float s1 = b_pslot2[1];
        for (int k = 0; k < NN_SLOT_HEAD_HID; ++k) {
            const float* w1_e = w_pslot1 + k * NN_SLOT_HEAD_IN;
            float pre = h_part[k];
            for (int i = 0; i < NN_SLOT_HID; ++i) pre += w1_e[i] * es[i];
            float a = pre > 0.0f ? pre : 0.0f;
            c.slot_head_act[sl][k] = a;
            s0 += w2_0[k] * a;
            s1 += w2_1[k] * a;
        }
        c.p_logits[ACT_MOVE_BASE + sl] = s0;
        c.p_logits[ACT_IC_PICK_BASE + sl] = s1;
    }
    for (int a = 0; a < NN_GLOB_ACT_COUNT; ++a) {
        const float* row = w_pglob + a * NN_HID2;
        float sum = b_pglob[a];
        for (int i = 0; i < NN_HID2; ++i) sum += row[i] * c.h2[i];
        c.p_logits[18 + a] = sum;
    }

    // Masked log-softmax & cross-entropy loss
    float max_l = -1e30f;
    for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
        if ((legal_mask & (1ULL << a)) && c.p_logits[a] > max_l) max_l = c.p_logits[a];
    }
    float sum_exp = 0.0f;
    float probs[NUM_CANONICAL_ACTIONS]{};
    for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
        if (legal_mask & (1ULL << a)) {
            probs[a] = std::exp(c.p_logits[a] - max_l);
            sum_exp += probs[a];
        }
    }
    float log_z = max_l + std::log(std::max(1e-30f, sum_exp));
    float inv_z = (sum_exp > 0.0f) ? (1.0f / sum_exp) : 0.0f;
    float loss = 0.0f;
    float d_logit[NUM_CANONICAL_ACTIONS]{};
    for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
        if (legal_mask & (1ULL << a)) {
            probs[a] *= inv_z;
            if (target_pi[a] > 0.0f) {
                loss -= target_pi[a] * (c.p_logits[a] - log_z);
            }
            d_logit[a] = probs[a] - target_pi[a];
        }
    }

    // Backprop through 2-layer shared per-slot MLP
    float d_h2[NN_HID2]{};
    float d_slot_extra[9][NN_SLOT_HID]{};
    float* gw2_0 = gw_pslot2;
    float* gw2_1 = gw_pslot2 + NN_SLOT_HEAD_HID;

    for (int sl = 0; sl < 9; ++sl) {
        float g0 = d_logit[ACT_MOVE_BASE + sl];
        float g1 = d_logit[ACT_IC_PICK_BASE + sl];
        if (g0 == 0.0f && g1 == 0.0f) continue;
        gb_pslot2[0] += g0;
        gb_pslot2[1] += g1;
        const float* es = c.slot_act[sl];
        for (int k = 0; k < NN_SLOT_HEAD_HID; ++k) {
            float a = c.slot_head_act[sl][k];
            gw2_0[k] += g0 * a;
            gw2_1[k] += g1 * a;
            if (a <= 0.0f) continue;
            float d_pre = g0 * w2_0[k] + g1 * w2_1[k];
            gb_pslot1[k] += d_pre;
            const float* w1_row = w_pslot1 + k * NN_SLOT_HEAD_IN;
            float* gw1_row = gw_pslot1 + k * NN_SLOT_HEAD_IN;
            for (int i = 0; i < NN_SLOT_HID; ++i) {
                gw1_row[i] += d_pre * es[i];
                d_slot_extra[sl][i] += d_pre * w1_row[i];
            }
            for (int i = 0; i < NN_HID2; ++i) {
                gw1_row[NN_SLOT_HID + i] += d_pre * c.h2[i];
                d_h2[i] += d_pre * w1_row[NN_SLOT_HID + i];
            }
        }
    }

    for (int a = 0; a < NN_GLOB_ACT_COUNT; ++a) {
        float ga = d_logit[18 + a];
        if (ga == 0.0f) continue;
        gb_pglob[a] += ga;
        float* grow = gw_pglob + a * NN_HID2;
        const float* wrow = w_pglob + a * NN_HID2;
        for (int i = 0; i < NN_HID2; ++i) {
            grow[i] += ga * c.h2[i];
            d_h2[i] += ga * wrow[i];
        }
    }

    backward_trunk(*this, feat, c, d_h2, d_slot_extra, grads);
    return loss;
}

void AdamWState::update(
    std::vector<float>& params,
    const std::vector<float>& grads,
    float lr,
    float weight_decay,
    float max_grad_norm) noexcept {
    ++step;
    const size_t n = params.size();
    double sq_norm = 0.0;
    for (size_t i = 0; i < n; ++i) sq_norm += static_cast<double>(grads[i]) * static_cast<double>(grads[i]);
    float norm = static_cast<float>(std::sqrt(sq_norm));
    float clip = (norm > max_grad_norm && norm > 0.0f) ? (max_grad_norm / norm) : 1.0f;

    constexpr float beta1 = 0.9f;
    constexpr float beta2 = 0.999f;
    constexpr float eps = 1e-8f;
    float bc1 = 1.0f - std::pow(beta1, static_cast<float>(step));
    float bc2 = 1.0f - std::pow(beta2, static_cast<float>(step));
    float inv_bc1 = 1.0f / bc1;
    float inv_bc2 = 1.0f / bc2;

    for (size_t i = 0; i < n; ++i) {
        float g = grads[i] * clip;
        m[i] = beta1 * m[i] + (1.0f - beta1) * g;
        v[i] = beta2 * v[i] + (1.0f - beta2) * g * g;
        float mhat = m[i] * inv_bc1;
        float vhat = v[i] * inv_bc2;
        params[i] -= lr * (mhat / (std::sqrt(vhat) + eps) + weight_decay * params[i]);
    }
}

bool MiniAlphaZeroModel::save(const std::string& path) const {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    uint32_t header[4] = {
        MODEL_MAGIC,
        MODEL_VERSION,
        static_cast<uint32_t>(value_net.params.size()),
        static_cast<uint32_t>(policy_net.params.size()),
    };
    ofs.write(reinterpret_cast<const char*>(header), sizeof(header));
    ofs.write(reinterpret_cast<const char*>(value_net.params.data()),
              static_cast<std::streamsize>(value_net.params.size() * sizeof(float)));
    ofs.write(reinterpret_cast<const char*>(policy_net.params.data()),
              static_cast<std::streamsize>(policy_net.params.size() * sizeof(float)));
    return ofs.good();
}

bool MiniAlphaZeroModel::load(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    uint32_t header[4]{};
    ifs.read(reinterpret_cast<char*>(header), sizeof(header));
    if (!ifs || header[0] != MODEL_MAGIC || header[1] != MODEL_VERSION) return false;
    if (header[2] != EquivariantNet::VALUE_PARAM_COUNT ||
        header[3] != EquivariantNet::POLICY_PARAM_COUNT) {
        return false;
    }
    value_net.is_policy = false;
    policy_net.is_policy = true;
    value_net.params.resize(header[2]);
    policy_net.params.resize(header[3]);
    ifs.read(reinterpret_cast<char*>(value_net.params.data()),
             static_cast<std::streamsize>(header[2] * sizeof(float)));
    ifs.read(reinterpret_cast<char*>(policy_net.params.data()),
             static_cast<std::streamsize>(header[3] * sizeof(float)));
    initialized = ifs.good();
    return initialized;
}

}  // namespace shabbat
