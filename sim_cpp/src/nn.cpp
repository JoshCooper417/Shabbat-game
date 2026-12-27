#include "nn.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>

#include "cards.hpp"

namespace shabbat {

namespace {

constexpr uint32_t MODEL_MAGIC = 0x4D415A32u;  // "MAZ2"
constexpr uint32_t MODEL_VERSION = 3u;
constexpr float RMS_EPS = 1e-5f;

inline float rand_normal(FastRng& rng) noexcept {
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

// Compute y[i] = gamma[i] * x[i] * inv_rms
inline float rms_norm_fwd(const float* x, const float* gamma, float* y, int D) noexcept {
    float ss = 0.0f;
    for (int i = 0; i < D; ++i) ss += x[i] * x[i];
    float inv_rms = 1.0f / std::sqrt(ss * (1.0f / static_cast<float>(D)) + RMS_EPS);
    for (int i = 0; i < D; ++i) y[i] = x[i] * inv_rms * gamma[i];
    return inv_rms;
}

// Exact RMSNorm backward: accumulates d_gamma and adds d_x into dx_out
inline void rms_norm_bwd(
    const float* x,
    const float* gamma,
    float inv_rms,
    const float* dy,
    float* dx_out,
    float* dgamma_out,
    int D) noexcept {
    float dot_ux = 0.0f;
    for (int i = 0; i < D; ++i) {
        float xr = x[i] * inv_rms;
        dgamma_out[i] += dy[i] * xr;
        dot_ux += (dy[i] * gamma[i]) * x[i];
    }
    float coeff = (inv_rms * inv_rms) * (1.0f / static_cast<float>(D)) * dot_ux;
    for (int i = 0; i < D; ++i) {
        float u = dy[i] * gamma[i];
        dx_out[i] += inv_rms * (u - coeff * x[i]);
    }
}

struct BlockCache {
    float z1[9][MAZ2_D];       // after ReLU
    float res_s[9][MAZ2_D];    // H_in + z2 (pre-RMSNorm)
    float inv_rms_s[9];
    float H_out[9][MAZ2_D];    // post-RMSNorm
    uint8_t pool_max_idx[MAZ2_D];
    float g_pool[3 * MAZ2_D];  // [g_in, mean(H_out), max(H_out)]
    float g_act[MAZ2_D];       // ReLU(W_gu * g_pool + b_gu)
    float res_g[MAZ2_D];       // g_in + g_act (pre-RMSNorm)
    float inv_rms_g;
    float g_out[MAZ2_D];       // post-RMSNorm
};

struct ForwardCache {
    uint8_t zone_counts[4]{};
    float H0[9][MAZ2_D];
    float g0[MAZ2_D];
    BlockCache blk[MAZ2_BLOCKS];
    uint8_t final_max_idx[MAZ2_D];
    float trunk_in[MAZ2_TRUNK_IN];
    float trunk_h[MAZ2_TRUNK_HID];
    float slot_head_act[9][MAZ2_SLOT_HEAD_HID];
};

void forward_trunk(
    const GridResNet& net,
    const ObsFeatures& feat,
    ForwardCache& c) noexcept {
    const float* p = net.params.data();
    constexpr int D = MAZ2_D;
    constexpr float inv9 = 1.0f / 9.0f;

    for (int z = 0; z < 4; ++z) c.zone_counts[z] = 0;
    for (int sl = 0; sl < 9; ++sl) ++c.zone_counts[feat.room_zones[sl] & 3u];

    // 1. Input projections
    const float* w_slot = p + GridResNet::OFF_W_SLOT;
    const float* b_slot = p + GridResNet::OFF_B_SLOT;
    for (int sl = 0; sl < 9; ++sl) {
        const float* x = feat.slot_x[sl];
        for (int o = 0; o < D; ++o) {
            const float* row = w_slot + o * SLOT_FEAT_DIM;
            float s = b_slot[o];
            for (int i = 0; i < SLOT_FEAT_DIM; ++i) s += row[i] * x[i];
            c.H0[sl][o] = s > 0.0f ? s : 0.0f;
        }
    }

    const float* w_glob = p + GridResNet::OFF_W_GLOB;
    const float* b_glob = p + GridResNet::OFF_B_GLOB;
    for (int o = 0; o < D; ++o) {
        const float* row = w_glob + o * GLOB_FEAT_DIM;
        float s = b_glob[o];
        for (int i = 0; i < GLOB_FEAT_DIM; ++i) s += row[i] * feat.glob_x[i];
        c.g0[o] = s > 0.0f ? s : 0.0f;
    }

    // 2. L Grid-ResNet Residual Blocks (orthogonal-neighbor + same-zone + global conditioning)
    const float (*H_in)[D] = c.H0;
    const float* g_in = c.g0;

    for (int b = 0; b < MAZ2_BLOCKS; ++b) {
        const float* bp = p + GridResNet::OFF_BLOCKS + static_cast<size_t>(b) * GridResNet::BLOCK_SZ;
        const float* w1 = bp + GridResNet::BLK_OFF_W1;    // [D][3*D]
        const float* wg = bp + GridResNet::BLK_OFF_WG;    // [D][D]
        const float* b1 = bp + GridResNet::BLK_OFF_B1;
        const float* w2 = bp + GridResNet::BLK_OFF_W2;    // [D][D]
        const float* b2 = bp + GridResNet::BLK_OFF_B2;
        const float* gs = bp + GridResNet::BLK_OFF_GS;
        const float* wgu = bp + GridResNet::BLK_OFF_WGU;  // [D][3*D]
        const float* bgu = bp + GridResNet::BLK_OFF_BGU;
        const float* gg = bp + GridResNet::BLK_OFF_GG;

        BlockCache& bc = c.blk[b];

        // Precompute global conditioning vector g_proj[D] = Wg * g_in + b1
        float g_proj[D];
        for (int o = 0; o < D; ++o) {
            const float* row = wg + o * D;
            float s = b1[o];
            for (int i = 0; i < D; ++i) s += row[i] * g_in[i];
            g_proj[o] = s;
        }

        // Precompute zone means [4][D]
        float z_mean[4][D]{};
        for (int sl = 0; sl < 9; ++sl) {
            uint8_t z = feat.room_zones[sl] & 3u;
            for (int i = 0; i < D; ++i) z_mean[z][i] += H_in[sl][i];
        }
        for (int z = 0; z < 4; ++z) {
            if (c.zone_counts[z] > 0) {
                float inv_zc = 1.0f / static_cast<float>(c.zone_counts[z]);
                for (int i = 0; i < D; ++i) z_mean[z][i] *= inv_zc;
            }
        }

        // Per-slot message passing + residual + RMSNorm
        float mean_h[D]{};
        float max_h[D];
        for (int i = 0; i < D; ++i) {
            max_h[i] = -1e30f;
            bc.pool_max_idx[i] = 0;
        }

        for (int sl = 0; sl < 9; ++sl) {
            float cat[3 * D];
            std::memcpy(cat, H_in[sl], D * sizeof(float));

            // Orthogonal neighbor mean
            const auto& nb = ORTHO_NEIGHBORS[sl];
            float inv_nb = 1.0f / static_cast<float>(nb.count);
            for (int i = 0; i < D; ++i) cat[D + i] = 0.0f;
            for (uint8_t ni = 0; ni < nb.count; ++ni) {
                const float* hn = H_in[nb.slots[ni]];
                for (int i = 0; i < D; ++i) cat[D + i] += hn[i];
            }
            for (int i = 0; i < D; ++i) cat[D + i] *= inv_nb;

            // Same-zone mean
            uint8_t z = feat.room_zones[sl] & 3u;
            std::memcpy(cat + 2 * D, z_mean[z], D * sizeof(float));

            // z1 = ReLU(W1 * cat + g_proj)
            for (int o = 0; o < D; ++o) {
                const float* row = w1 + o * (3 * D);
                float s = g_proj[o];
                for (int i = 0; i < 3 * D; ++i) s += row[i] * cat[i];
                bc.z1[sl][o] = s > 0.0f ? s : 0.0f;
            }

            // res_s = H_in[sl] + W2 * z1 + b2
            for (int o = 0; o < D; ++o) {
                const float* row = w2 + o * D;
                float s = b2[o];
                for (int i = 0; i < D; ++i) s += row[i] * bc.z1[sl][i];
                bc.res_s[sl][o] = H_in[sl][o] + s;
            }

            bc.inv_rms_s[sl] = rms_norm_fwd(bc.res_s[sl], gs, bc.H_out[sl], D);

            for (int i = 0; i < D; ++i) {
                float v = bc.H_out[sl][i];
                mean_h[i] += v;
                if (v > max_h[i]) {
                    max_h[i] = v;
                    bc.pool_max_idx[i] = static_cast<uint8_t>(sl);
                }
            }
        }

        // Global update: g_pool = [g_in, mean(H_out), max(H_out)]
        std::memcpy(bc.g_pool, g_in, D * sizeof(float));
        for (int i = 0; i < D; ++i) {
            bc.g_pool[D + i] = mean_h[i] * inv9;
            bc.g_pool[2 * D + i] = max_h[i];
        }
        for (int o = 0; o < D; ++o) {
            const float* row = wgu + o * (3 * D);
            float s = bgu[o];
            for (int i = 0; i < 3 * D; ++i) s += row[i] * bc.g_pool[i];
            float a = s > 0.0f ? s : 0.0f;
            bc.g_act[o] = a;
            bc.res_g[o] = g_in[o] + a;
        }
        bc.inv_rms_g = rms_norm_fwd(bc.res_g, gg, bc.g_out, D);

        H_in = bc.H_out;
        g_in = bc.g_out;
    }

    // 3. Final trunk pooling: [mean(H_L), max(H_L), g_L, H_L[active_slot]] -> 384 -> 192 (ReLU)
    float mean_f[D]{};
    float max_f[D];
    for (int i = 0; i < D; ++i) {
        max_f[i] = -1e30f;
        c.final_max_idx[i] = 0;
    }
    for (int sl = 0; sl < 9; ++sl) {
        for (int i = 0; i < D; ++i) {
            float v = H_in[sl][i];
            mean_f[i] += v;
            if (v > max_f[i]) {
                max_f[i] = v;
                c.final_max_idx[i] = static_cast<uint8_t>(sl);
            }
        }
    }
    for (int i = 0; i < D; ++i) {
        c.trunk_in[i] = mean_f[i] * inv9;
        c.trunk_in[D + i] = max_f[i];
    }
    std::memcpy(c.trunk_in + 2 * D, g_in, D * sizeof(float));
    uint8_t asl = feat.active_slot < 9 ? feat.active_slot : 0;
    std::memcpy(c.trunk_in + 3 * D, H_in[asl], D * sizeof(float));

    const float* w_tr = p + GridResNet::OFF_W_TRUNK;
    const float* b_tr = p + GridResNet::OFF_B_TRUNK;
    for (int o = 0; o < MAZ2_TRUNK_HID; ++o) {
        const float* row = w_tr + o * MAZ2_TRUNK_IN;
        float s = b_tr[o];
        for (int i = 0; i < MAZ2_TRUNK_IN; ++i) s += row[i] * c.trunk_in[i];
        c.trunk_h[o] = s > 0.0f ? s : 0.0f;
    }
}

void backward_trunk(
    const GridResNet& net,
    const ObsFeatures& feat,
    const ForwardCache& c,
    const float d_trunk_h[MAZ2_TRUNK_HID],
    const float d_H_extra[9][MAZ2_D],  // nullable
    float* grads) noexcept {
    const float* p = net.params.data();
    constexpr int D = MAZ2_D;
    constexpr float inv9 = 1.0f / 9.0f;

    // 1. Backprop through post-trunk FC + ReLU
    const float* w_tr = p + GridResNet::OFF_W_TRUNK;
    float* gw_tr = grads + GridResNet::OFF_W_TRUNK;
    float* gb_tr = grads + GridResNet::OFF_B_TRUNK;
    float d_trunk_in[MAZ2_TRUNK_IN]{};

    for (int o = 0; o < MAZ2_TRUNK_HID; ++o) {
        if (c.trunk_h[o] <= 0.0f) continue;
        float g = d_trunk_h[o];
        if (g == 0.0f) continue;
        gb_tr[o] += g;
        float* grow = gw_tr + o * MAZ2_TRUNK_IN;
        const float* wrow = w_tr + o * MAZ2_TRUNK_IN;
        for (int i = 0; i < MAZ2_TRUNK_IN; ++i) {
            grow[i] += g * c.trunk_in[i];
            d_trunk_in[i] += g * wrow[i];
        }
    }

    float dH[9][D]{};
    float dg[D]{};
    for (int i = 0; i < D; ++i) {
        float dm = d_trunk_in[i] * inv9;
        for (int sl = 0; sl < 9; ++sl) dH[sl][i] += dm;
        dH[c.final_max_idx[i]][i] += d_trunk_in[D + i];
        dg[i] += d_trunk_in[2 * D + i];
    }
    uint8_t asl = feat.active_slot < 9 ? feat.active_slot : 0;
    for (int i = 0; i < D; ++i) dH[asl][i] += d_trunk_in[3 * D + i];

    if (d_H_extra) {
        for (int sl = 0; sl < 9; ++sl) {
            for (int i = 0; i < D; ++i) dH[sl][i] += d_H_extra[sl][i];
        }
    }

    // 2. Backprop through L Grid-ResNet blocks in reverse
    for (int b = MAZ2_BLOCKS - 1; b >= 0; --b) {
        const size_t boff = GridResNet::OFF_BLOCKS + static_cast<size_t>(b) * GridResNet::BLOCK_SZ;
        const float* bp = p + boff;
        float* gp = grads + boff;
        const BlockCache& bc = c.blk[b];

        const float (*H_in)[D] = (b == 0) ? c.H0 : c.blk[b - 1].H_out;
        const float* g_in = (b == 0) ? c.g0 : c.blk[b - 1].g_out;

        const float* w1 = bp + GridResNet::BLK_OFF_W1;
        const float* wg = bp + GridResNet::BLK_OFF_WG;
        const float* w2 = bp + GridResNet::BLK_OFF_W2;
        const float* gs = bp + GridResNet::BLK_OFF_GS;
        const float* wgu = bp + GridResNet::BLK_OFF_WGU;
        const float* gg = bp + GridResNet::BLK_OFF_GG;

        float* gw1 = gp + GridResNet::BLK_OFF_W1;
        float* gwg = gp + GridResNet::BLK_OFF_WG;
        float* gb1 = gp + GridResNet::BLK_OFF_B1;
        float* gw2 = gp + GridResNet::BLK_OFF_W2;
        float* gb2 = gp + GridResNet::BLK_OFF_B2;
        float* ggs = gp + GridResNet::BLK_OFF_GS;
        float* gwgu = gp + GridResNet::BLK_OFF_WGU;
        float* gbgu = gp + GridResNet::BLK_OFF_BGU;
        float* ggg = gp + GridResNet::BLK_OFF_GG;

        // 2a. Global RMSNorm + residual + W_gu
        float d_res_g[D]{};
        rms_norm_bwd(bc.res_g, gg, bc.inv_rms_g, dg, d_res_g, ggg, D);

        float dg_prev[D]{};
        for (int i = 0; i < D; ++i) dg_prev[i] = d_res_g[i];

        float d_gpool[3 * D]{};
        for (int o = 0; o < D; ++o) {
            if (bc.g_act[o] <= 0.0f) continue;
            float g = d_res_g[o];
            gbgu[o] += g;
            float* grow = gwgu + o * (3 * D);
            const float* wrow = wgu + o * (3 * D);
            for (int i = 0; i < 3 * D; ++i) {
                grow[i] += g * bc.g_pool[i];
                d_gpool[i] += g * wrow[i];
            }
        }
        for (int i = 0; i < D; ++i) {
            dg_prev[i] += d_gpool[i];
            float dm = d_gpool[D + i] * inv9;
            for (int sl = 0; sl < 9; ++sl) dH[sl][i] += dm;
            dH[bc.pool_max_idx[i]][i] += d_gpool[2 * D + i];
        }

        // Precompute zone means of H_in for W1 gradient
        float z_mean[4][D]{};
        for (int sl = 0; sl < 9; ++sl) {
            uint8_t z = feat.room_zones[sl] & 3u;
            for (int i = 0; i < D; ++i) z_mean[z][i] += H_in[sl][i];
        }
        for (int z = 0; z < 4; ++z) {
            if (c.zone_counts[z] > 0) {
                float inv_zc = 1.0f / static_cast<float>(c.zone_counts[z]);
                for (int i = 0; i < D; ++i) z_mean[z][i] *= inv_zc;
            }
        }

        // 2b. Per-slot RMSNorm + residual + W2 + ReLU + W1 + Wg
        float dH_prev[9][D]{};
        float d_gproj[D]{};
        float d_zmean[4][D]{};

        for (int sl = 0; sl < 9; ++sl) {
            float d_res_s[D]{};
            rms_norm_bwd(bc.res_s[sl], gs, bc.inv_rms_s[sl], dH[sl], d_res_s, ggs, D);
            for (int i = 0; i < D; ++i) dH_prev[sl][i] += d_res_s[i];

            // Backprop W2
            float d_z1[D]{};
            for (int o = 0; o < D; ++o) {
                float g = d_res_s[o];
                gb2[o] += g;
                float* grow = gw2 + o * D;
                const float* wrow = w2 + o * D;
                for (int i = 0; i < D; ++i) {
                    grow[i] += g * bc.z1[sl][i];
                    d_z1[i] += g * wrow[i];
                }
            }

            // Reconstruct cat[3*D] for W1 gradient
            float cat[3 * D];
            std::memcpy(cat, H_in[sl], D * sizeof(float));
            const auto& nb = ORTHO_NEIGHBORS[sl];
            float inv_nb = 1.0f / static_cast<float>(nb.count);
            for (int i = 0; i < D; ++i) cat[D + i] = 0.0f;
            for (uint8_t ni = 0; ni < nb.count; ++ni) {
                const float* hn = H_in[nb.slots[ni]];
                for (int i = 0; i < D; ++i) cat[D + i] += hn[i];
            }
            for (int i = 0; i < D; ++i) cat[D + i] *= inv_nb;
            uint8_t z = feat.room_zones[sl] & 3u;
            std::memcpy(cat + 2 * D, z_mean[z], D * sizeof(float));

            // Backprop ReLU + W1 + g_proj
            float d_cat[3 * D]{};
            for (int o = 0; o < D; ++o) {
                if (bc.z1[sl][o] <= 0.0f) continue;
                float g = d_z1[o];
                d_gproj[o] += g;
                float* grow = gw1 + o * (3 * D);
                const float* wrow = w1 + o * (3 * D);
                for (int i = 0; i < 3 * D; ++i) {
                    grow[i] += g * cat[i];
                    d_cat[i] += g * wrow[i];
                }
            }

            // Scatter d_cat back into dH_prev (self, ortho_mean, zone_mean)
            for (int i = 0; i < D; ++i) dH_prev[sl][i] += d_cat[i];
            for (uint8_t ni = 0; ni < nb.count; ++ni) {
                float* dhn = dH_prev[nb.slots[ni]];
                for (int i = 0; i < D; ++i) dhn[i] += d_cat[D + i] * inv_nb;
            }
            for (int i = 0; i < D; ++i) d_zmean[z][i] += d_cat[2 * D + i];
        }

        // Scatter d_zmean back into dH_prev
        for (int sl = 0; sl < 9; ++sl) {
            uint8_t z = feat.room_zones[sl] & 3u;
            if (c.zone_counts[z] == 0) continue;
            float inv_zc = 1.0f / static_cast<float>(c.zone_counts[z]);
            for (int i = 0; i < D; ++i) dH_prev[sl][i] += d_zmean[z][i] * inv_zc;
        }

        // Backprop g_proj = Wg * g_in + b1
        for (int o = 0; o < D; ++o) {
            float g = d_gproj[o];
            gb1[o] += g;
            float* grow = gwg + o * D;
            const float* wrow = wg + o * D;
            for (int i = 0; i < D; ++i) {
                grow[i] += g * g_in[i];
                dg_prev[i] += g * wrow[i];
            }
        }

        std::memcpy(dH, dH_prev, sizeof(dH));
        std::memcpy(dg, dg_prev, sizeof(dg));
    }

    // 3. Backprop through input projections
    float* gw_slot = grads + GridResNet::OFF_W_SLOT;
    float* gb_slot = grads + GridResNet::OFF_B_SLOT;
    for (int sl = 0; sl < 9; ++sl) {
        const float* x = feat.slot_x[sl];
        for (int o = 0; o < D; ++o) {
            if (c.H0[sl][o] <= 0.0f) continue;
            float g = dH[sl][o];
            if (g == 0.0f) continue;
            gb_slot[o] += g;
            float* grow = gw_slot + o * SLOT_FEAT_DIM;
            for (int i = 0; i < SLOT_FEAT_DIM; ++i) grow[i] += g * x[i];
        }
    }

    float* gw_glob = grads + GridResNet::OFF_W_GLOB;
    float* gb_glob = grads + GridResNet::OFF_B_GLOB;
    for (int o = 0; o < D; ++o) {
        if (c.g0[o] <= 0.0f) continue;
        float g = dg[o];
        if (g == 0.0f) continue;
        gb_glob[o] += g;
        float* grow = gw_glob + o * GLOB_FEAT_DIM;
        for (int i = 0; i < GLOB_FEAT_DIM; ++i) grow[i] += g * feat.glob_x[i];
    }
}

std::string base64_encode(const std::vector<uint8_t>& data) {
    static constexpr char kB64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < data.size()) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < data.size()) v |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back((i + 1 < data.size()) ? kB64[(v >> 6) & 63] : '=');
        out.push_back((i + 2 < data.size()) ? kB64[v & 63] : '=');
    }
    return out;
}

struct MatrixSpan {
    size_t offset;
    int rows;
    int cols;
};

std::vector<MatrixSpan> maz2_weight_matrices() {
    std::vector<MatrixSpan> m;
    m.push_back({GridResNet::OFF_W_SLOT, MAZ2_D, SLOT_FEAT_DIM});
    m.push_back({GridResNet::OFF_W_GLOB, MAZ2_D, GLOB_FEAT_DIM});
    for (int b = 0; b < MAZ2_BLOCKS; ++b) {
        size_t bo = GridResNet::OFF_BLOCKS + static_cast<size_t>(b) * GridResNet::BLOCK_SZ;
        m.push_back({bo + GridResNet::BLK_OFF_W1, MAZ2_D, 3 * MAZ2_D});
        m.push_back({bo + GridResNet::BLK_OFF_WG, MAZ2_D, MAZ2_D});
        m.push_back({bo + GridResNet::BLK_OFF_W2, MAZ2_D, MAZ2_D});
        m.push_back({bo + GridResNet::BLK_OFF_WGU, MAZ2_D, 3 * MAZ2_D});
    }
    m.push_back({GridResNet::OFF_W_TRUNK, MAZ2_TRUNK_HID, MAZ2_TRUNK_IN});
    m.push_back({GridResNet::OFF_W_VAL, MAZ2_VAL_OUT, MAZ2_TRUNK_HID});
    m.push_back({GridResNet::OFF_W_PS1, MAZ2_SLOT_HEAD_HID, MAZ2_SLOT_HEAD_IN});
    m.push_back({GridResNet::OFF_W_PS2, 2, MAZ2_SLOT_HEAD_HID});
    m.push_back({GridResNet::OFF_W_PG, MAZ2_GLOB_ACT_COUNT, MAZ2_TRUNK_HID});
    return m;
}

}  // namespace

void GridResNet::init(FastRng& rng) {
    params.assign(PARAM_COUNT, 0.0f);
    constexpr int D = MAZ2_D;
    float res_scale = 1.0f / std::sqrt(static_cast<float>(MAZ2_BLOCKS));

    kaiming_fill(params.data() + OFF_W_SLOT, W_SLOT_SZ, SLOT_FEAT_DIM, rng);
    kaiming_fill(params.data() + OFF_W_GLOB, W_GLOB_SZ, GLOB_FEAT_DIM, rng);

    for (int b = 0; b < MAZ2_BLOCKS; ++b) {
        size_t bo = OFF_BLOCKS + static_cast<size_t>(b) * BLOCK_SZ;
        kaiming_fill(params.data() + bo + BLK_OFF_W1, BLK_W1_SZ, 4 * D, rng);
        kaiming_fill(params.data() + bo + BLK_OFF_WG, BLK_WG_SZ, 4 * D, rng);
        kaiming_fill(params.data() + bo + BLK_OFF_W2, BLK_W2_SZ, D, rng, res_scale);
        kaiming_fill(params.data() + bo + BLK_OFF_WGU, BLK_WGU_SZ, 3 * D, rng, res_scale);
        for (int i = 0; i < D; ++i) {
            params[bo + BLK_OFF_GS + i] = 1.0f;
            params[bo + BLK_OFF_GG + i] = 1.0f;
        }
    }

    kaiming_fill(params.data() + OFF_W_TRUNK, W_TRUNK_SZ, MAZ2_TRUNK_IN, rng);
    kaiming_fill(params.data() + OFF_W_VAL, W_VAL_SZ, MAZ2_TRUNK_HID, rng, 0.1f);
    kaiming_fill(params.data() + OFF_W_PS1, W_PS1_SZ, MAZ2_SLOT_HEAD_IN, rng, 1.0f);
    kaiming_fill(params.data() + OFF_W_PS2, W_PS2_SZ, MAZ2_SLOT_HEAD_HID, rng, 0.1f);
    kaiming_fill(params.data() + OFF_W_PG, W_PG_SZ, MAZ2_TRUNK_HID, rng, 0.1f);
}

void GridResNet::eval_both(
    const ObsFeatures& feat,
    uint64_t legal_mask,
    float& out_value,
    float out_probs[NUM_CANONICAL_ACTIONS]) const noexcept {
    ForwardCache c;
    forward_trunk(*this, feat, c);

    // Value head (output 0)
    const float* w_val = params.data() + OFF_W_VAL;
    float v_logit = params[OFF_B_VAL];
    for (int i = 0; i < MAZ2_TRUNK_HID; ++i) v_logit += w_val[i] * c.trunk_h[i];
    out_value = sigmoid_f(v_logit);

    // Policy head
    const float (*H_L)[MAZ2_D] = c.blk[MAZ2_BLOCKS - 1].H_out;
    const float* w_ps1 = params.data() + OFF_W_PS1;
    const float* b_ps1 = params.data() + OFF_B_PS1;
    const float* w_ps2 = params.data() + OFF_W_PS2;
    const float* b_ps2 = params.data() + OFF_B_PS2;
    const float* w_pg = params.data() + OFF_W_PG;
    const float* b_pg = params.data() + OFF_B_PG;

    float h_part[MAZ2_SLOT_HEAD_HID];
    for (int k = 0; k < MAZ2_SLOT_HEAD_HID; ++k) {
        const float* w1_h = w_ps1 + k * MAZ2_SLOT_HEAD_IN + MAZ2_D;
        float s = b_ps1[k];
        for (int i = 0; i < MAZ2_TRUNK_HID; ++i) s += w1_h[i] * c.trunk_h[i];
        h_part[k] = s;
    }

    float logits[NUM_CANONICAL_ACTIONS];
    const float* w2_0 = w_ps2;
    const float* w2_1 = w_ps2 + MAZ2_SLOT_HEAD_HID;
    for (int sl = 0; sl < 9; ++sl) {
        const float* es = H_L[sl];
        float s0 = b_ps2[0];
        float s1 = b_ps2[1];
        for (int k = 0; k < MAZ2_SLOT_HEAD_HID; ++k) {
            const float* w1_e = w_ps1 + k * MAZ2_SLOT_HEAD_IN;
            float pre = h_part[k];
            for (int i = 0; i < MAZ2_D; ++i) pre += w1_e[i] * es[i];
            float a = pre > 0.0f ? pre : 0.0f;
            s0 += w2_0[k] * a;
            s1 += w2_1[k] * a;
        }
        logits[ACT_MOVE_BASE + sl] = s0;
        logits[ACT_IC_PICK_BASE + sl] = s1;
    }

    for (int a = 0; a < MAZ2_ACTIVE_GLOB_ACT_COUNT; ++a) {
        const float* row = w_pg + a * MAZ2_TRUNK_HID;
        float s = b_pg[a];
        for (int i = 0; i < MAZ2_TRUNK_HID; ++i) s += row[i] * c.trunk_h[i];
        logits[18 + a] = s;
    }

    float max_l = -1e30f;
    for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
        if ((legal_mask & (1ULL << a)) && logits[a] > max_l) max_l = logits[a];
    }
    float sum_exp = 0.0f;
    for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
        if (legal_mask & (1ULL << a)) {
            float e = std::exp(std::clamp(logits[a] - max_l, -30.0f, 0.0f));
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

float GridResNet::eval_value(const ObsFeatures& feat) const noexcept {
    ForwardCache c;
    forward_trunk(*this, feat, c);
    const float* w_val = params.data() + OFF_W_VAL;
    float v_logit = params[OFF_B_VAL];
    for (int i = 0; i < MAZ2_TRUNK_HID; ++i) v_logit += w_val[i] * c.trunk_h[i];
    return sigmoid_f(v_logit);
}

void GridResNet::eval_policy_logits(
    const ObsFeatures& feat,
    float out_logits[NUM_CANONICAL_ACTIONS]) const noexcept {
    ForwardCache c;
    forward_trunk(*this, feat, c);

    const float (*H_L)[MAZ2_D] = c.blk[MAZ2_BLOCKS - 1].H_out;
    const float* w_ps1 = params.data() + OFF_W_PS1;
    const float* b_ps1 = params.data() + OFF_B_PS1;
    const float* w_ps2 = params.data() + OFF_W_PS2;
    const float* b_ps2 = params.data() + OFF_B_PS2;
    const float* w_pg = params.data() + OFF_W_PG;
    const float* b_pg = params.data() + OFF_B_PG;

    float h_part[MAZ2_SLOT_HEAD_HID];
    for (int k = 0; k < MAZ2_SLOT_HEAD_HID; ++k) {
        const float* w1_h = w_ps1 + k * MAZ2_SLOT_HEAD_IN + MAZ2_D;
        float s = b_ps1[k];
        for (int i = 0; i < MAZ2_TRUNK_HID; ++i) s += w1_h[i] * c.trunk_h[i];
        h_part[k] = s;
    }
    const float* w2_0 = w_ps2;
    const float* w2_1 = w_ps2 + MAZ2_SLOT_HEAD_HID;
    for (int sl = 0; sl < 9; ++sl) {
        const float* es = H_L[sl];
        float s0 = b_ps2[0];
        float s1 = b_ps2[1];
        for (int k = 0; k < MAZ2_SLOT_HEAD_HID; ++k) {
            const float* w1_e = w_ps1 + k * MAZ2_SLOT_HEAD_IN;
            float pre = h_part[k];
            for (int i = 0; i < MAZ2_D; ++i) pre += w1_e[i] * es[i];
            float a = pre > 0.0f ? pre : 0.0f;
            s0 += w2_0[k] * a;
            s1 += w2_1[k] * a;
        }
        out_logits[ACT_MOVE_BASE + sl] = s0;
        out_logits[ACT_IC_PICK_BASE + sl] = s1;
    }
    for (int a = 0; a < MAZ2_ACTIVE_GLOB_ACT_COUNT; ++a) {
        const float* row = w_pg + a * MAZ2_TRUNK_HID;
        float s = b_pg[a];
        for (int i = 0; i < MAZ2_TRUNK_HID; ++i) s += row[i] * c.trunk_h[i];
        out_logits[18 + a] = s;
    }
}

void GridResNet::eval_spare_policy_logits(
    const ObsFeatures& feat,
    float* out_spare) const noexcept {
    if (MAZ2_SPARE_ACTS <= 0 || out_spare == nullptr) return;
    ForwardCache c;
    forward_trunk(*this, feat, c);
    const float* w_pg = params.data() + OFF_W_PG;
    const float* b_pg = params.data() + OFF_B_PG;
    for (int k = 0; k < MAZ2_SPARE_ACTS; ++k) {
        int a = MAZ2_ACTIVE_GLOB_ACT_COUNT + k;
        const float* row = w_pg + static_cast<size_t>(a) * MAZ2_TRUNK_HID;
        float s = b_pg[a];
        for (int i = 0; i < MAZ2_TRUNK_HID; ++i) s += row[i] * c.trunk_h[i];
        out_spare[k] = s;
    }
}

void GridResNet::eval_policy_probs(
    const ObsFeatures& feat,
    uint64_t legal_mask,
    float out_probs[NUM_CANONICAL_ACTIONS]) const noexcept {
    float dummy_v = 0.0f;
    eval_both(feat, legal_mask, dummy_v, out_probs);
}

float GridResNet::forward_backward(
    const ObsFeatures& feat,
    float target_v,
    const AuxTargets& aux,
    bool has_policy,
    uint64_t legal_mask,
    const float target_pi[NUM_CANONICAL_ACTIONS],
    float* grads,
    float aux_weight,
    float* out_v_loss,
    float* out_p_loss) const noexcept {
    ForwardCache c;
    forward_trunk(*this, feat, c);

    float d_trunk_h[MAZ2_TRUNK_HID]{};
    float d_H_extra[9][MAZ2_D]{};
    bool use_H_extra = false;

    // 1. Value + 3 Auxiliary Targets head (4 outputs, all sigmoid)
    const float* w_val = params.data() + OFF_W_VAL;
    const float* b_val = params.data() + OFF_B_VAL;
    float* gw_val = grads + OFF_W_VAL;
    float* gb_val = grads + OFF_B_VAL;

    float v_targets[MAZ2_VAL_OUT] = {
        target_v,
        aux.missions_left_frac,
        aux.spare_clocks_frac,
        aux.blocked_frac,
    };

    float v_loss = 0.0f;
    float aux_loss = 0.0f;
    float aux_w_each = aux_weight / static_cast<float>(MAZ2_AUX_COUNT);

    for (int j = 0; j < MAZ2_VAL_OUT; ++j) {
        const float* row = w_val + j * MAZ2_TRUNK_HID;
        float* grow = gw_val + j * MAZ2_TRUNK_HID;
        float logit = b_val[j];
        for (int i = 0; i < MAZ2_TRUNK_HID; ++i) logit += row[i] * c.trunk_h[i];
        float pred = sigmoid_f(logit);
        float d_logit = 0.0f;
        if (j == 0) {
            float abs_l = std::fabs(logit);
            v_loss = std::max(logit, 0.0f) - logit * v_targets[0] + std::log1p(std::exp(-abs_l));
            d_logit = pred - v_targets[0];
        } else {
            float diff = pred - v_targets[j];
            aux_loss += aux_w_each * diff * diff;
            d_logit = 2.0f * aux_w_each * diff * pred * (1.0f - pred);
        }
        gb_val[j] += d_logit;
        for (int i = 0; i < MAZ2_TRUNK_HID; ++i) {
            grow[i] += d_logit * c.trunk_h[i];
            d_trunk_h[i] += d_logit * row[i];
        }
    }

    // 2. Policy head (if sample has policy target)
    float p_loss = 0.0f;
    if (has_policy && target_pi) {
        use_H_extra = true;
        const float (*H_L)[MAZ2_D] = c.blk[MAZ2_BLOCKS - 1].H_out;
        const float* w_ps1 = params.data() + OFF_W_PS1;
        const float* b_ps1 = params.data() + OFF_B_PS1;
        const float* w_ps2 = params.data() + OFF_W_PS2;
        const float* b_ps2 = params.data() + OFF_B_PS2;
        const float* w_pg = params.data() + OFF_W_PG;
        const float* b_pg = params.data() + OFF_B_PG;

        float* gw_ps1 = grads + OFF_W_PS1;
        float* gb_ps1 = grads + OFF_B_PS1;
        float* gw_ps2 = grads + OFF_W_PS2;
        float* gb_ps2 = grads + OFF_B_PS2;
        float* gw_pg = grads + OFF_W_PG;
        float* gb_pg = grads + OFF_B_PG;

        float h_part[MAZ2_SLOT_HEAD_HID];
        for (int k = 0; k < MAZ2_SLOT_HEAD_HID; ++k) {
            const float* w1_h = w_ps1 + k * MAZ2_SLOT_HEAD_IN + MAZ2_D;
            float s = b_ps1[k];
            for (int i = 0; i < MAZ2_TRUNK_HID; ++i) s += w1_h[i] * c.trunk_h[i];
            h_part[k] = s;
        }

        float p_logits[NUM_CANONICAL_ACTIONS];
        const float* w2_0 = w_ps2;
        const float* w2_1 = w_ps2 + MAZ2_SLOT_HEAD_HID;
        for (int sl = 0; sl < 9; ++sl) {
            const float* es = H_L[sl];
            float s0 = b_ps2[0];
            float s1 = b_ps2[1];
            for (int k = 0; k < MAZ2_SLOT_HEAD_HID; ++k) {
                const float* w1_e = w_ps1 + k * MAZ2_SLOT_HEAD_IN;
                float pre = h_part[k];
                for (int i = 0; i < MAZ2_D; ++i) pre += w1_e[i] * es[i];
                float a = pre > 0.0f ? pre : 0.0f;
                c.slot_head_act[sl][k] = a;
                s0 += w2_0[k] * a;
                s1 += w2_1[k] * a;
            }
            p_logits[ACT_MOVE_BASE + sl] = s0;
            p_logits[ACT_IC_PICK_BASE + sl] = s1;
        }
        for (int a = 0; a < MAZ2_ACTIVE_GLOB_ACT_COUNT; ++a) {
            const float* row = w_pg + a * MAZ2_TRUNK_HID;
            float s = b_pg[a];
            for (int i = 0; i < MAZ2_TRUNK_HID; ++i) s += row[i] * c.trunk_h[i];
            p_logits[18 + a] = s;
        }

        float max_l = -1e30f;
        for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
            if ((legal_mask & (1ULL << a)) && p_logits[a] > max_l) max_l = p_logits[a];
        }
        float sum_exp = 0.0f;
        float probs[NUM_CANONICAL_ACTIONS]{};
        for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
            if (legal_mask & (1ULL << a)) {
                probs[a] = std::exp(std::clamp(p_logits[a] - max_l, -30.0f, 0.0f));
                sum_exp += probs[a];
            }
        }
        float log_z = max_l + std::log(std::max(1e-30f, sum_exp));
        float inv_z = (sum_exp > 0.0f) ? (1.0f / sum_exp) : 0.0f;
        constexpr float pol_w = 2.5f;
        float d_logit[NUM_CANONICAL_ACTIONS]{};
        for (int a = 0; a < NUM_CANONICAL_ACTIONS; ++a) {
            if (legal_mask & (1ULL << a)) {
                probs[a] *= inv_z;
                if (target_pi[a] > 0.0f) p_loss -= target_pi[a] * (p_logits[a] - log_z);
                d_logit[a] = pol_w * (probs[a] - target_pi[a]);
            }
        }

        float* gw2_0 = gw_ps2;
        float* gw2_1 = gw_ps2 + MAZ2_SLOT_HEAD_HID;
        for (int sl = 0; sl < 9; ++sl) {
            float g0 = d_logit[ACT_MOVE_BASE + sl];
            float g1 = d_logit[ACT_IC_PICK_BASE + sl];
            if (g0 == 0.0f && g1 == 0.0f) continue;
            gb_ps2[0] += g0;
            gb_ps2[1] += g1;
            const float* es = H_L[sl];
            for (int k = 0; k < MAZ2_SLOT_HEAD_HID; ++k) {
                float a = c.slot_head_act[sl][k];
                gw2_0[k] += g0 * a;
                gw2_1[k] += g1 * a;
                if (a <= 0.0f) continue;
                float d_pre = g0 * w2_0[k] + g1 * w2_1[k];
                gb_ps1[k] += d_pre;
                const float* w1_row = w_ps1 + k * MAZ2_SLOT_HEAD_IN;
                float* gw1_row = gw_ps1 + k * MAZ2_SLOT_HEAD_IN;
                for (int i = 0; i < MAZ2_D; ++i) {
                    gw1_row[i] += d_pre * es[i];
                    d_H_extra[sl][i] += d_pre * w1_row[i];
                }
                for (int i = 0; i < MAZ2_TRUNK_HID; ++i) {
                    gw1_row[MAZ2_D + i] += d_pre * c.trunk_h[i];
                    d_trunk_h[i] += d_pre * w1_row[MAZ2_D + i];
                }
            }
        }
        for (int a = 0; a < MAZ2_ACTIVE_GLOB_ACT_COUNT; ++a) {
            float ga = d_logit[18 + a];
            if (ga == 0.0f) continue;
            gb_pg[a] += ga;
            float* grow = gw_pg + a * MAZ2_TRUNK_HID;
            const float* wrow = w_pg + a * MAZ2_TRUNK_HID;
            for (int i = 0; i < MAZ2_TRUNK_HID; ++i) {
                grow[i] += ga * c.trunk_h[i];
                d_trunk_h[i] += ga * wrow[i];
            }
        }
    }

    backward_trunk(*this, feat, c, d_trunk_h, use_H_extra ? d_H_extra : nullptr, grads);
    if (out_v_loss) *out_v_loss = v_loss;
    if (out_p_loss) *out_p_loss = p_loss;
    return v_loss + aux_loss + 2.5f * p_loss;
}

bool GridResNet::export_int8_json(const std::string& path) const {
    auto mats = maz2_weight_matrices();
    std::vector<uint8_t> is_mat(PARAM_COUNT, 0);
    std::vector<float> scales;
    std::vector<uint8_t> qbytes;
    qbytes.reserve(PARAM_COUNT);

    for (const auto& m : mats) {
        for (int r = 0; r < m.rows; ++r) {
            const float* row = params.data() + m.offset + static_cast<size_t>(r) * static_cast<size_t>(m.cols);
            float max_abs = 0.0f;
            for (int c = 0; c < m.cols; ++c) {
                float a = std::fabs(row[c]);
                if (a > max_abs) max_abs = a;
            }
            float sc = (max_abs > 1e-8f) ? (max_abs / 127.0f) : 1.0f;
            float inv_sc = 1.0f / sc;
            scales.push_back(sc);
            for (int c = 0; c < m.cols; ++c) {
                int q = static_cast<int>(std::lround(row[c] * inv_sc));
                q = std::clamp(q, -127, 127);
                qbytes.push_back(static_cast<uint8_t>(static_cast<int8_t>(q)));
                is_mat[m.offset + static_cast<size_t>(r) * static_cast<size_t>(m.cols) + static_cast<size_t>(c)] = 1;
            }
        }
    }

    std::vector<float> biases;
    for (size_t i = 0; i < PARAM_COUNT; ++i) {
        if (!is_mat[i]) biases.push_back(params[i]);
    }

    std::ofstream ofs(path);
    if (!ofs) return false;
    ofs << "{\n"
        << "  \"format\": \"MAZ2_INT8\",\n"
        << "  \"dims\": {\"slot_feat\":" << SLOT_FEAT_DIM << ",\"glob_feat\":" << GLOB_FEAT_DIM
        << ",\"d\":" << MAZ2_D << ",\"blocks\":" << MAZ2_BLOCKS
        << ",\"trunk_hid\":" << MAZ2_TRUNK_HID << ",\"slot_head_hid\":" << MAZ2_SLOT_HEAD_HID
        << ",\"val_out\":" << MAZ2_VAL_OUT << ",\"glob_acts\":" << MAZ2_GLOB_ACT_COUNT
        << ",\"total_params\":" << PARAM_COUNT << "},\n"
        << "  \"scales\": [";
    ofs << std::setprecision(7);
    for (size_t i = 0; i < scales.size(); ++i) ofs << (i ? "," : "") << scales[i];
    ofs << "],\n  \"biases\": [";
    for (size_t i = 0; i < biases.size(); ++i) ofs << (i ? "," : "") << biases[i];
    ofs << "],\n  \"q_b64\": \"" << base64_encode(qbytes) << "\"\n}\n";
    return ofs.good();
}

void GridResNet::simulate_int8_quantization() {
    auto mats = maz2_weight_matrices();
    for (const auto& m : mats) {
        for (int r = 0; r < m.rows; ++r) {
            float* row = params.data() + m.offset + static_cast<size_t>(r) * static_cast<size_t>(m.cols);
            float max_abs = 0.0f;
            for (int c = 0; c < m.cols; ++c) {
                float a = std::fabs(row[c]);
                if (a > max_abs) max_abs = a;
            }
            float sc = (max_abs > 1e-8f) ? (max_abs / 127.0f) : 1.0f;
            float inv_sc = 1.0f / sc;
            for (int c = 0; c < m.cols; ++c) {
                int q = std::clamp(static_cast<int>(std::lround(row[c] * inv_sc)), -127, 127);
                row[c] = static_cast<float>(q) * sc;
            }
        }
    }
}

void AdamWState::update(
    std::vector<float>& params,
    const std::vector<float>& grads,
    float lr,
    float weight_decay,
    float max_grad_norm,
    size_t trunk_end,
    float trunk_lr_scale,
    const std::vector<float>* theta_base,
    float l2sp) noexcept {
    ++step;
    const size_t n = params.size();
    double sq_norm = 0.0;
    for (size_t i = 0; i < n; ++i) sq_norm += static_cast<double>(grads[i]) * static_cast<double>(grads[i]);
    float norm = static_cast<float>(std::sqrt(sq_norm));
    if (!std::isfinite(norm)) return;
    float clip = (norm > max_grad_norm && norm > 0.0f) ? (max_grad_norm / norm) : 1.0f;

    constexpr float beta1 = 0.9f;
    constexpr float beta2 = 0.999f;
    constexpr float eps = 1e-8f;
    float bc1 = 1.0f - std::pow(beta1, static_cast<float>(step));
    float bc2 = 1.0f - std::pow(beta2, static_cast<float>(step));
    float inv_bc1 = 1.0f / bc1;
    float inv_bc2 = 1.0f / bc2;
    const bool use_l2sp = (theta_base != nullptr && theta_base->size() == n && l2sp > 0.0f);

    for (size_t i = 0; i < n; ++i) {
        float g = grads[i] * clip;
        m[i] = beta1 * m[i] + (1.0f - beta1) * g;
        v[i] = beta2 * v[i] + (1.0f - beta2) * g * g;
        float mhat = m[i] * inv_bc1;
        float vhat = v[i] * inv_bc2;
        float lr_i = (i < trunk_end) ? (lr * trunk_lr_scale) : lr;
        float decay = use_l2sp ? (l2sp * (params[i] - (*theta_base)[i])) : (weight_decay * params[i]);
        params[i] -= lr_i * (mhat / (std::sqrt(vhat) + eps) + decay);
    }
}

namespace {
constexpr uint32_t MODEL_VERSION_V4 = 4u;

struct Maz2Layout {
    size_t w_slot_sz;
    size_t w_glob_sz;
    size_t off_b_slot;
    size_t off_w_glob;
    size_t off_b_glob;
    size_t off_b_ps2_end;  // start of W_PG
    size_t off_b_pg;
    size_t total_params;
};

Maz2Layout make_maz2_layout(int slot_dim, int glob_dim, int glob_act_count) noexcept {
    Maz2Layout l{};
    l.w_slot_sz = static_cast<size_t>(MAZ2_D) * static_cast<size_t>(slot_dim);
    l.w_glob_sz = static_cast<size_t>(MAZ2_D) * static_cast<size_t>(glob_dim);
    l.off_b_slot = l.w_slot_sz;
    l.off_w_glob = l.off_b_slot + GridResNet::B_SLOT_SZ;
    l.off_b_glob = l.off_w_glob + l.w_glob_sz;
    const size_t trunk_and_slot_heads =
        GridResNet::B_GLOB_SZ +
        static_cast<size_t>(MAZ2_BLOCKS) * GridResNet::BLOCK_SZ +
        GridResNet::W_TRUNK_SZ + GridResNet::B_TRUNK_SZ +
        GridResNet::W_VAL_SZ + GridResNet::B_VAL_SZ +
        GridResNet::W_PS1_SZ + GridResNet::B_PS1_SZ +
        GridResNet::W_PS2_SZ + GridResNet::B_PS2_SZ;
    l.off_b_ps2_end = l.off_b_glob + trunk_and_slot_heads;
    const size_t w_pg_sz = static_cast<size_t>(glob_act_count) * static_cast<size_t>(MAZ2_TRUNK_HID);
    l.off_b_pg = l.off_b_ps2_end + w_pg_sz;
    l.total_params = l.off_b_pg + static_cast<size_t>(glob_act_count);
    return l;
}
}  // namespace

size_t maz2_param_count_for_dims(int slot_dim, int glob_dim, int glob_act_count) noexcept {
    if (slot_dim < 1 || glob_dim < 1 || glob_act_count < 1) return 0;
    return make_maz2_layout(slot_dim, glob_dim, glob_act_count).total_params;
}

bool load_partial_maz2_params(
    const std::vector<float>& src,
    int src_slot,
    int src_glob,
    int src_gacts,
    std::vector<float>& dst,
    int dst_slot,
    int dst_glob,
    int dst_gacts) noexcept {
    if (src_slot < 1 || src_glob < 1 || src_gacts < 1) return false;
    if (src_slot > dst_slot || src_glob > dst_glob || src_gacts > dst_gacts) return false;
    const Maz2Layout sl = make_maz2_layout(src_slot, src_glob, src_gacts);
    const Maz2Layout dl = make_maz2_layout(dst_slot, dst_glob, dst_gacts);
    if (src.size() != sl.total_params) return false;

    dst.assign(dl.total_params, 0.0f);

    // W_SLOT row-by-row
    for (int r = 0; r < MAZ2_D; ++r) {
        std::memcpy(
            dst.data() + static_cast<size_t>(r) * static_cast<size_t>(dst_slot),
            src.data() + static_cast<size_t>(r) * static_cast<size_t>(src_slot),
            static_cast<size_t>(src_slot) * sizeof(float));
    }
    // B_SLOT
    std::memcpy(
        dst.data() + dl.off_b_slot,
        src.data() + sl.off_b_slot,
        GridResNet::B_SLOT_SZ * sizeof(float));
    // W_GLOB row-by-row
    for (int r = 0; r < MAZ2_D; ++r) {
        std::memcpy(
            dst.data() + dl.off_w_glob + static_cast<size_t>(r) * static_cast<size_t>(dst_glob),
            src.data() + sl.off_w_glob + static_cast<size_t>(r) * static_cast<size_t>(src_glob),
            static_cast<size_t>(src_glob) * sizeof(float));
    }
    // B_GLOB through end of B_PS2 (contiguous, identical shape)
    const size_t mid_count = sl.off_b_ps2_end - sl.off_b_glob;
    std::memcpy(
        dst.data() + dl.off_b_glob,
        src.data() + sl.off_b_glob,
        mid_count * sizeof(float));
    // W_PG (extra action rows remain 0.0f)
    const size_t w_pg_copy = static_cast<size_t>(src_gacts) * static_cast<size_t>(MAZ2_TRUNK_HID);
    std::memcpy(
        dst.data() + dl.off_b_ps2_end,
        src.data() + sl.off_b_ps2_end,
        w_pg_copy * sizeof(float));
    // B_PG (extra action biases remain 0.0f)
    std::memcpy(
        dst.data() + dl.off_b_pg,
        src.data() + sl.off_b_pg,
        static_cast<size_t>(src_gacts) * sizeof(float));
    return true;
}

bool save_maz2_v4_file(
    const std::string& path,
    const std::vector<float>& params,
    int slot_dim,
    int glob_dim,
    int glob_act_count) {
    if (params.size() != maz2_param_count_for_dims(slot_dim, glob_dim, glob_act_count)) return false;
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    uint32_t header[6] = {
        MODEL_MAGIC,
        MODEL_VERSION_V4,
        static_cast<uint32_t>(params.size()),
        static_cast<uint32_t>(slot_dim),
        static_cast<uint32_t>(glob_dim),
        static_cast<uint32_t>(glob_act_count),
    };
    ofs.write(reinterpret_cast<const char*>(header), sizeof(header));
    ofs.write(reinterpret_cast<const char*>(params.data()),
              static_cast<std::streamsize>(params.size() * sizeof(float)));
    return ofs.good();
}

bool MiniAlphaZeroModel::save(const std::string& path) const {
    if constexpr (SLOT_FEAT_DIM == SLOT_BASE_DIM &&
                  GLOB_FEAT_DIM == GLOB_BASE_DIM &&
                  MAZ2_GLOB_ACT_COUNT == MAZ2_ACTIVE_GLOB_ACT_COUNT) {
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs) return false;
        uint32_t header[4] = {
            MODEL_MAGIC,
            MODEL_VERSION,
            static_cast<uint32_t>(net.params.size()),
            0u,
        };
        ofs.write(reinterpret_cast<const char*>(header), sizeof(header));
        ofs.write(reinterpret_cast<const char*>(net.params.data()),
                  static_cast<std::streamsize>(net.params.size() * sizeof(float)));
        return ofs.good();
    } else {
        return save_maz2_v4_file(path, net.params, SLOT_FEAT_DIM, GLOB_FEAT_DIM, MAZ2_GLOB_ACT_COUNT);
    }
}

bool MiniAlphaZeroModel::load_partial(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    uint32_t header[4]{};
    ifs.read(reinterpret_cast<char*>(header), sizeof(header));
    if (!ifs || header[0] != MODEL_MAGIC) return false;

    int src_slot = 0;
    int src_glob = 0;
    int src_gacts = 0;
    if (header[1] == MODEL_VERSION) {
        src_slot = SLOT_BASE_DIM;
        src_glob = GLOB_BASE_DIM;
        src_gacts = MAZ2_ACTIVE_GLOB_ACT_COUNT;
    } else if (header[1] == MODEL_VERSION_V4) {
        uint32_t extra[2]{};
        ifs.read(reinterpret_cast<char*>(extra), sizeof(extra));
        if (!ifs) return false;
        src_slot = static_cast<int>(header[3]);
        src_glob = static_cast<int>(extra[0]);
        src_gacts = static_cast<int>(extra[1]);
    } else {
        return false;
    }

    const size_t expected_params = maz2_param_count_for_dims(src_slot, src_glob, src_gacts);
    if (expected_params == 0 || static_cast<size_t>(header[2]) != expected_params) return false;
    std::vector<float> raw(expected_params);
    ifs.read(reinterpret_cast<char*>(raw.data()),
             static_cast<std::streamsize>(expected_params * sizeof(float)));
    if (!ifs.good()) return false;
    // Reject trailing garbage bytes
    char extra_byte = 0;
    if (ifs.read(&extra_byte, 1)) return false;

    if (!load_partial_maz2_params(
            raw, src_slot, src_glob, src_gacts,
            net.params, SLOT_FEAT_DIM, GLOB_FEAT_DIM, MAZ2_GLOB_ACT_COUNT)) {
        return false;
    }
    initialized = true;
    return true;
}

bool MiniAlphaZeroModel::load(const std::string& path) {
    return load_partial(path);
}

}  // namespace shabbat
