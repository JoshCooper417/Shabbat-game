#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <string>
#include <vector>

#include "cards.hpp"
#include "json_min.hpp"
#include "prng.hpp"

namespace shabbat::gaz {

constexpr int GAZ2_SLOT_DIM = 32;
constexpr int GAZ2_GLOB_DIM = 96;
constexpr int GAZ2_CFEAT_DIM = 16;
constexpr int GAZ2_D = 80;
constexpr int GAZ2_BLOCKS = 3;
constexpr int GAZ2_TRUNK_IN = GAZ2_D * 4;             // 320
constexpr int GAZ2_TRUNK_HID = 128;
constexpr int GAZ2_VAL_OUT = 4;                       // win + 3 aux (mleft, spare_clk, blocked)
constexpr int GAZ2_T_GLOB_ACTS = 55;                  // actions 18..72
constexpr int GAZ2_T_SLOT_IN = GAZ2_D + GAZ2_TRUNK_HID; // 208
constexpr int GAZ2_T_POL_SHID = 48;
constexpr int GAZ2_G_POL_IN = GAZ2_D + GAZ2_TRUNK_HID + GAZ2_CFEAT_DIM; // 224
constexpr int GAZ2_G_POL_HID = 48;
constexpr float GAZ2_RMS_EPS = 1e-5f;

struct ObsFeat {
    alignas(64) float slot[9][GAZ2_SLOT_DIM]{};
    alignas(64) float glob[GAZ2_GLOB_DIM]{};
    uint8_t room_zones[9]{};
    uint8_t active_slot = 0;
};

struct GazAux {
    float missions_left_frac = 0.0f;
    float spare_clocks_frac = 0.0f;
    float blocked_frac = 0.0f;
};

struct AdamW {
    std::vector<float> m, v;
    uint32_t step = 0;
    void init(size_t n) { m.assign(n, 0.0f); v.assign(n, 0.0f); step = 0; }
    void update(std::vector<float>& p, const std::vector<float>& g, float lr, float wd = 1e-4f, float clip = 2.0f) noexcept {
        double n2 = 0.0;
        for (float x : g) n2 += static_cast<double>(x) * x;
        float norm = static_cast<float>(std::sqrt(n2));
        if (!std::isfinite(norm)) return;
        float sc = (norm > clip && norm > 0.0f) ? (clip / norm) : 1.0f;
        ++step;
        constexpr float b1 = 0.9f, b2 = 0.999f, eps = 1e-8f;
        float bc1 = 1.0f - std::pow(b1, static_cast<float>(step));
        float bc2 = 1.0f - std::pow(b2, static_cast<float>(step));
        float inv_bc1 = 1.0f / bc1, inv_bc2 = 1.0f / bc2;
        for (size_t i = 0; i < p.size(); ++i) {
            float gi = g[i] * sc;
            m[i] = b1 * m[i] + (1.0f - b1) * gi;
            v[i] = b2 * v[i] + (1.0f - b2) * gi * gi;
            float mh = m[i] * inv_bc1;
            float vh = v[i] * inv_bc2;
            p[i] -= lr * (mh / (std::sqrt(vh) + eps) + wd * p[i]);
        }
    }
};

namespace detail {

inline float rand_norm(FastRng& rng) noexcept {
    float u1 = std::max(1e-7f, rng.next_float());
    float u2 = rng.next_float();
    return std::sqrt(-2.0f * std::log(u1)) * std::cos(6.28318530718f * u2);
}

inline void kaiming(float* w, size_t n, int fan_in, FastRng& rng, float sc = 1.0f) noexcept {
    float sd = sc * std::sqrt(2.0f / static_cast<float>(fan_in));
    for (size_t i = 0; i < n; ++i) w[i] = rand_norm(rng) * sd;
}

inline float sigm(float x) noexcept {
    if (x >= 0.0f) { float z = std::exp(-x); return 1.0f / (1.0f + z); }
    float z = std::exp(x);
    return z / (1.0f + z);
}

inline float rms_fwd(const float* x, const float* gamma, float* y, int D) noexcept {
    float ss = 0.0f;
    for (int i = 0; i < D; ++i) ss += x[i] * x[i];
    float ir = 1.0f / std::sqrt(ss * (1.0f / static_cast<float>(D)) + GAZ2_RMS_EPS);
    for (int i = 0; i < D; ++i) y[i] = x[i] * ir * gamma[i];
    return ir;
}

inline void rms_bwd(const float* x, const float* gamma, float ir, const float* dy, float* dx, float* dg, int D) noexcept {
    float dot = 0.0f;
    for (int i = 0; i < D; ++i) {
        dg[i] += dy[i] * (x[i] * ir);
        dot += (dy[i] * gamma[i]) * x[i];
    }
    float coeff = (ir * ir) * (1.0f / static_cast<float>(D)) * dot;
    for (int i = 0; i < D; ++i) {
        dx[i] += ir * (dy[i] * gamma[i] - coeff * x[i]);
    }
}

inline std::string b64_enc(const std::vector<uint8_t>& data) {
    static constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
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

}  // namespace detail

// Shared Grid-ResNet trunk layout constants for both TeamNet and GremNet
struct GazTrunkLayout {
    static constexpr size_t W_SLOT_SZ = GAZ2_D * GAZ2_SLOT_DIM;
    static constexpr size_t B_SLOT_SZ = GAZ2_D;
    static constexpr size_t W_GLOB_SZ = GAZ2_D * GAZ2_GLOB_DIM;
    static constexpr size_t B_GLOB_SZ = GAZ2_D;

    static constexpr size_t BLK_W1_SZ = GAZ2_D * (3 * GAZ2_D);
    static constexpr size_t BLK_WG_SZ = GAZ2_D * GAZ2_D;
    static constexpr size_t BLK_B1_SZ = GAZ2_D;
    static constexpr size_t BLK_W2_SZ = GAZ2_D * GAZ2_D;
    static constexpr size_t BLK_B2_SZ = GAZ2_D;
    static constexpr size_t BLK_GS_SZ = GAZ2_D;
    static constexpr size_t BLK_WGU_SZ = GAZ2_D * (3 * GAZ2_D);
    static constexpr size_t BLK_BGU_SZ = GAZ2_D;
    static constexpr size_t BLK_GG_SZ = GAZ2_D;

    static constexpr size_t BLK_OFF_W1 = 0;
    static constexpr size_t BLK_OFF_WG = BLK_OFF_W1 + BLK_W1_SZ;
    static constexpr size_t BLK_OFF_B1 = BLK_OFF_WG + BLK_WG_SZ;
    static constexpr size_t BLK_OFF_W2 = BLK_OFF_B1 + BLK_B1_SZ;
    static constexpr size_t BLK_OFF_B2 = BLK_OFF_W2 + BLK_W2_SZ;
    static constexpr size_t BLK_OFF_GS = BLK_OFF_B2 + BLK_B2_SZ;
    static constexpr size_t BLK_OFF_WGU = BLK_OFF_GS + BLK_GS_SZ;
    static constexpr size_t BLK_OFF_BGU = BLK_OFF_WGU + BLK_WGU_SZ;
    static constexpr size_t BLK_OFF_GG = BLK_OFF_BGU + BLK_BGU_SZ;
    static constexpr size_t BLOCK_SZ = BLK_OFF_GG + BLK_GG_SZ;

    static constexpr size_t W_TRUNK_SZ = GAZ2_TRUNK_HID * GAZ2_TRUNK_IN;
    static constexpr size_t B_TRUNK_SZ = GAZ2_TRUNK_HID;
    static constexpr size_t W_VAL_SZ = GAZ2_VAL_OUT * GAZ2_TRUNK_HID;
    static constexpr size_t B_VAL_SZ = GAZ2_VAL_OUT;

    static constexpr size_t OFF_W_SLOT = 0;
    static constexpr size_t OFF_B_SLOT = OFF_W_SLOT + W_SLOT_SZ;
    static constexpr size_t OFF_W_GLOB = OFF_B_SLOT + B_SLOT_SZ;
    static constexpr size_t OFF_B_GLOB = OFF_W_GLOB + W_GLOB_SZ;
    static constexpr size_t OFF_BLOCKS = OFF_B_GLOB + B_GLOB_SZ;
    static constexpr size_t OFF_W_TRUNK = OFF_BLOCKS + GAZ2_BLOCKS * BLOCK_SZ;
    static constexpr size_t OFF_B_TRUNK = OFF_W_TRUNK + W_TRUNK_SZ;
    static constexpr size_t OFF_W_VAL = OFF_B_TRUNK + B_TRUNK_SZ;
    static constexpr size_t OFF_B_VAL = OFF_W_VAL + W_VAL_SZ;
    static constexpr size_t OFF_POL_HEAD = OFF_B_VAL + B_VAL_SZ;
};

struct GazBlkCache {
    float z1[9][GAZ2_D];
    float res_s[9][GAZ2_D];
    float inv_rms_s[9];
    float H_out[9][GAZ2_D];
    uint8_t pool_max_idx[GAZ2_D];
    float g_pool[3 * GAZ2_D];
    float g_act[GAZ2_D];
    float res_g[GAZ2_D];
    float inv_rms_g;
    float g_out[GAZ2_D];
};

struct GazTrunkCache {
    uint8_t zone_counts[4]{};
    float H0[9][GAZ2_D];
    float g0[GAZ2_D];
    GazBlkCache blk[GAZ2_BLOCKS];
    uint8_t final_max_idx[GAZ2_D];
    float trunk_in[GAZ2_TRUNK_IN];
    float trunk_h[GAZ2_TRUNK_HID];
};

inline void init_gaz_trunk(std::vector<float>& params, FastRng& rng) noexcept {
    using L = GazTrunkLayout;
    constexpr int D = GAZ2_D;
    float rs = 1.0f / std::sqrt(static_cast<float>(GAZ2_BLOCKS));
    detail::kaiming(params.data() + L::OFF_W_SLOT, L::W_SLOT_SZ, GAZ2_SLOT_DIM, rng);
    detail::kaiming(params.data() + L::OFF_W_GLOB, L::W_GLOB_SZ, GAZ2_GLOB_DIM, rng);
    for (int b = 0; b < GAZ2_BLOCKS; ++b) {
        size_t bo = L::OFF_BLOCKS + static_cast<size_t>(b) * L::BLOCK_SZ;
        detail::kaiming(params.data() + bo + L::BLK_OFF_W1, L::BLK_W1_SZ, 4 * D, rng);
        detail::kaiming(params.data() + bo + L::BLK_OFF_WG, L::BLK_WG_SZ, 4 * D, rng);
        detail::kaiming(params.data() + bo + L::BLK_OFF_W2, L::BLK_W2_SZ, D, rng, rs);
        detail::kaiming(params.data() + bo + L::BLK_OFF_WGU, L::BLK_WGU_SZ, 3 * D, rng, rs);
        for (int i = 0; i < D; ++i) {
            params[bo + L::BLK_OFF_GS + i] = 1.0f;
            params[bo + L::BLK_OFF_GG + i] = 1.0f;
        }
    }
    detail::kaiming(params.data() + L::OFF_W_TRUNK, L::W_TRUNK_SZ, GAZ2_TRUNK_IN, rng);
    detail::kaiming(params.data() + L::OFF_W_VAL, L::W_VAL_SZ, GAZ2_TRUNK_HID, rng, 0.1f);
}

inline void gaz_trunk_forward(const float* p, const ObsFeat& f, GazTrunkCache& c) noexcept {
    using L = GazTrunkLayout;
    constexpr int D = GAZ2_D;
    constexpr float inv9 = 1.0f / 9.0f;
    for (int z = 0; z < 4; ++z) c.zone_counts[z] = 0;
    for (int sl = 0; sl < 9; ++sl) ++c.zone_counts[f.room_zones[sl] & 3u];

    const float* ws = p + L::OFF_W_SLOT;
    const float* bs = p + L::OFF_B_SLOT;
    for (int sl = 0; sl < 9; ++sl) {
        const float* x = f.slot[sl];
        for (int o = 0; o < D; ++o) {
            const float* row = ws + o * GAZ2_SLOT_DIM;
            float s = bs[o];
            for (int i = 0; i < GAZ2_SLOT_DIM; ++i) s += row[i] * x[i];
            c.H0[sl][o] = s > 0.0f ? s : 0.0f;
        }
    }
    const float* wg0 = p + L::OFF_W_GLOB;
    const float* bg0 = p + L::OFF_B_GLOB;
    for (int o = 0; o < D; ++o) {
        const float* row = wg0 + o * GAZ2_GLOB_DIM;
        float s = bg0[o];
        for (int i = 0; i < GAZ2_GLOB_DIM; ++i) s += row[i] * f.glob[i];
        c.g0[o] = s > 0.0f ? s : 0.0f;
    }

    const float (*H_in)[D] = c.H0;
    const float* g_in = c.g0;
    for (int b = 0; b < GAZ2_BLOCKS; ++b) {
        const float* bp = p + L::OFF_BLOCKS + static_cast<size_t>(b) * L::BLOCK_SZ;
        const float* w1 = bp + L::BLK_OFF_W1;
        const float* wg = bp + L::BLK_OFF_WG;
        const float* b1 = bp + L::BLK_OFF_B1;
        const float* w2 = bp + L::BLK_OFF_W2;
        const float* b2 = bp + L::BLK_OFF_B2;
        const float* gs = bp + L::BLK_OFF_GS;
        const float* wgu = bp + L::BLK_OFF_WGU;
        const float* bgu = bp + L::BLK_OFF_BGU;
        const float* gg = bp + L::BLK_OFF_GG;
        GazBlkCache& bc = c.blk[b];

        float g_proj[D];
        for (int o = 0; o < D; ++o) {
            const float* row = wg + o * D;
            float s = b1[o];
            for (int i = 0; i < D; ++i) s += row[i] * g_in[i];
            g_proj[o] = s;
        }
        float z_mean[4][D]{};
        for (int sl = 0; sl < 9; ++sl) {
            uint8_t z = f.room_zones[sl] & 3u;
            for (int i = 0; i < D; ++i) z_mean[z][i] += H_in[sl][i];
        }
        for (int z = 0; z < 4; ++z) {
            if (c.zone_counts[z] > 0) {
                float iz = 1.0f / static_cast<float>(c.zone_counts[z]);
                for (int i = 0; i < D; ++i) z_mean[z][i] *= iz;
            }
        }
        float mean_h[D]{}, max_h[D];
        for (int i = 0; i < D; ++i) { max_h[i] = -1e30f; bc.pool_max_idx[i] = 0; }
        for (int sl = 0; sl < 9; ++sl) {
            float cat[3 * D];
            std::memcpy(cat, H_in[sl], D * sizeof(float));
            const auto& nb = shabbat::ORTHO_NEIGHBORS[sl];
            float inv_nb = 1.0f / static_cast<float>(nb.count);
            for (int i = 0; i < D; ++i) cat[D + i] = 0.0f;
            for (uint8_t ni = 0; ni < nb.count; ++ni) {
                const float* hn = H_in[nb.slots[ni]];
                for (int i = 0; i < D; ++i) cat[D + i] += hn[i];
            }
            for (int i = 0; i < D; ++i) cat[D + i] *= inv_nb;
            std::memcpy(cat + 2 * D, z_mean[f.room_zones[sl] & 3u], D * sizeof(float));

            for (int o = 0; o < D; ++o) {
                const float* row = w1 + o * (3 * D);
                float s = g_proj[o];
                for (int i = 0; i < 3 * D; ++i) s += row[i] * cat[i];
                bc.z1[sl][o] = s > 0.0f ? s : 0.0f;
            }
            for (int o = 0; o < D; ++o) {
                const float* row = w2 + o * D;
                float s = b2[o];
                for (int i = 0; i < D; ++i) s += row[i] * bc.z1[sl][i];
                bc.res_s[sl][o] = H_in[sl][o] + s;
            }
            bc.inv_rms_s[sl] = detail::rms_fwd(bc.res_s[sl], gs, bc.H_out[sl], D);
            for (int i = 0; i < D; ++i) {
                float v = bc.H_out[sl][i];
                mean_h[i] += v;
                if (v > max_h[i]) { max_h[i] = v; bc.pool_max_idx[i] = static_cast<uint8_t>(sl); }
            }
        }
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
        bc.inv_rms_g = detail::rms_fwd(bc.res_g, gg, bc.g_out, D);
        H_in = bc.H_out;
        g_in = bc.g_out;
    }

    float mean_f[D]{}, max_f[D];
    for (int i = 0; i < D; ++i) { max_f[i] = -1e30f; c.final_max_idx[i] = 0; }
    for (int sl = 0; sl < 9; ++sl) {
        for (int i = 0; i < D; ++i) {
            float v = H_in[sl][i];
            mean_f[i] += v;
            if (v > max_f[i]) { max_f[i] = v; c.final_max_idx[i] = static_cast<uint8_t>(sl); }
        }
    }
    for (int i = 0; i < D; ++i) {
        c.trunk_in[i] = mean_f[i] * inv9;
        c.trunk_in[D + i] = max_f[i];
    }
    std::memcpy(c.trunk_in + 2 * D, g_in, D * sizeof(float));
    uint8_t asl = f.active_slot < 9 ? f.active_slot : 0;
    std::memcpy(c.trunk_in + 3 * D, H_in[asl], D * sizeof(float));

    const float* wt = p + L::OFF_W_TRUNK;
    const float* bt = p + L::OFF_B_TRUNK;
    for (int o = 0; o < GAZ2_TRUNK_HID; ++o) {
        const float* row = wt + o * GAZ2_TRUNK_IN;
        float s = bt[o];
        for (int i = 0; i < GAZ2_TRUNK_IN; ++i) s += row[i] * c.trunk_in[i];
        c.trunk_h[o] = s > 0.0f ? s : 0.0f;
    }
}

inline void gaz_trunk_backward(
    const float* p, const ObsFeat& f, const GazTrunkCache& c,
    const float d_th[GAZ2_TRUNK_HID], const float d_H_extra[9][GAZ2_D], float* grads) noexcept {
    using L = GazTrunkLayout;
    constexpr int D = GAZ2_D;
    constexpr float inv9 = 1.0f / 9.0f;

    const float* wt = p + L::OFF_W_TRUNK;
    float* gwt = grads + L::OFF_W_TRUNK;
    float* gbt = grads + L::OFF_B_TRUNK;
    float d_tin[GAZ2_TRUNK_IN]{};
    for (int o = 0; o < GAZ2_TRUNK_HID; ++o) {
        if (c.trunk_h[o] <= 0.0f) continue;
        float g = d_th[o];
        if (g == 0.0f) continue;
        gbt[o] += g;
        float* grow = gwt + o * GAZ2_TRUNK_IN;
        const float* wrow = wt + o * GAZ2_TRUNK_IN;
        for (int i = 0; i < GAZ2_TRUNK_IN; ++i) {
            grow[i] += g * c.trunk_in[i];
            d_tin[i] += g * wrow[i];
        }
    }

    float dH[9][D]{}, dg[D]{};
    for (int i = 0; i < D; ++i) {
        float dm = d_tin[i] * inv9;
        for (int sl = 0; sl < 9; ++sl) dH[sl][i] += dm;
        dH[c.final_max_idx[i]][i] += d_tin[D + i];
        dg[i] += d_tin[2 * D + i];
    }
    uint8_t asl = f.active_slot < 9 ? f.active_slot : 0;
    for (int i = 0; i < D; ++i) dH[asl][i] += d_tin[3 * D + i];
    if (d_H_extra) {
        for (int sl = 0; sl < 9; ++sl)
            for (int i = 0; i < D; ++i) dH[sl][i] += d_H_extra[sl][i];
    }

    for (int b = GAZ2_BLOCKS - 1; b >= 0; --b) {
        size_t bo = L::OFF_BLOCKS + static_cast<size_t>(b) * L::BLOCK_SZ;
        const float* bp = p + bo;
        float* gp = grads + bo;
        const GazBlkCache& bc = c.blk[b];
        const float (*H_in)[D] = (b == 0) ? c.H0 : c.blk[b - 1].H_out;
        const float* g_in = (b == 0) ? c.g0 : c.blk[b - 1].g_out;

        const float* w1 = bp + L::BLK_OFF_W1;
        const float* wg = bp + L::BLK_OFF_WG;
        const float* w2 = bp + L::BLK_OFF_W2;
        const float* gs = bp + L::BLK_OFF_GS;
        const float* wgu = bp + L::BLK_OFF_WGU;
        const float* gg = bp + L::BLK_OFF_GG;

        float* gw1 = gp + L::BLK_OFF_W1;
        float* gwg = gp + L::BLK_OFF_WG;
        float* gb1 = gp + L::BLK_OFF_B1;
        float* gw2 = gp + L::BLK_OFF_W2;
        float* gb2 = gp + L::BLK_OFF_B2;
        float* ggs = gp + L::BLK_OFF_GS;
        float* gwgu = gp + L::BLK_OFF_WGU;
        float* gbgu = gp + L::BLK_OFF_BGU;
        float* ggg = gp + L::BLK_OFF_GG;

        float d_res_g[D]{};
        detail::rms_bwd(bc.res_g, gg, bc.inv_rms_g, dg, d_res_g, ggg, D);
        float dg_prev[D]{};
        for (int i = 0; i < D; ++i) dg_prev[i] = d_res_g[i];
        float d_gp[3 * D]{};
        for (int o = 0; o < D; ++o) {
            if (bc.g_act[o] <= 0.0f) continue;
            float g = d_res_g[o];
            gbgu[o] += g;
            float* grow = gwgu + o * (3 * D);
            const float* wrow = wgu + o * (3 * D);
            for (int i = 0; i < 3 * D; ++i) {
                grow[i] += g * bc.g_pool[i];
                d_gp[i] += g * wrow[i];
            }
        }
        for (int i = 0; i < D; ++i) {
            dg_prev[i] += d_gp[i];
            float dm = d_gp[D + i] * inv9;
            for (int sl = 0; sl < 9; ++sl) dH[sl][i] += dm;
            dH[bc.pool_max_idx[i]][i] += d_gp[2 * D + i];
        }

        float z_mean[4][D]{};
        for (int sl = 0; sl < 9; ++sl) {
            uint8_t z = f.room_zones[sl] & 3u;
            for (int i = 0; i < D; ++i) z_mean[z][i] += H_in[sl][i];
        }
        for (int z = 0; z < 4; ++z) {
            if (c.zone_counts[z] > 0) {
                float iz = 1.0f / static_cast<float>(c.zone_counts[z]);
                for (int i = 0; i < D; ++i) z_mean[z][i] *= iz;
            }
        }

        float dH_prev[9][D]{}, d_gproj[D]{}, d_zm[4][D]{};
        for (int sl = 0; sl < 9; ++sl) {
            float d_res_s[D]{};
            detail::rms_bwd(bc.res_s[sl], gs, bc.inv_rms_s[sl], dH[sl], d_res_s, ggs, D);
            for (int i = 0; i < D; ++i) dH_prev[sl][i] += d_res_s[i];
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
            float cat[3 * D];
            std::memcpy(cat, H_in[sl], D * sizeof(float));
            const auto& nb = shabbat::ORTHO_NEIGHBORS[sl];
            float inv_nb = 1.0f / static_cast<float>(nb.count);
            for (int i = 0; i < D; ++i) cat[D + i] = 0.0f;
            for (uint8_t ni = 0; ni < nb.count; ++ni) {
                const float* hn = H_in[nb.slots[ni]];
                for (int i = 0; i < D; ++i) cat[D + i] += hn[i];
            }
            for (int i = 0; i < D; ++i) cat[D + i] *= inv_nb;
            uint8_t z = f.room_zones[sl] & 3u;
            std::memcpy(cat + 2 * D, z_mean[z], D * sizeof(float));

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
            for (int i = 0; i < D; ++i) dH_prev[sl][i] += d_cat[i];
            for (uint8_t ni = 0; ni < nb.count; ++ni) {
                float* dhn = dH_prev[nb.slots[ni]];
                for (int i = 0; i < D; ++i) dhn[i] += d_cat[D + i] * inv_nb;
            }
            for (int i = 0; i < D; ++i) d_zm[z][i] += d_cat[2 * D + i];
        }
        for (int sl = 0; sl < 9; ++sl) {
            uint8_t z = f.room_zones[sl] & 3u;
            if (c.zone_counts[z] == 0) continue;
            float iz = 1.0f / static_cast<float>(c.zone_counts[z]);
            for (int i = 0; i < D; ++i) dH_prev[sl][i] += d_zm[z][i] * iz;
        }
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

    float* gws = grads + L::OFF_W_SLOT;
    float* gbs = grads + L::OFF_B_SLOT;
    for (int sl = 0; sl < 9; ++sl) {
        const float* x = f.slot[sl];
        for (int o = 0; o < D; ++o) {
            if (c.H0[sl][o] <= 0.0f) continue;
            float g = dH[sl][o];
            if (g == 0.0f) continue;
            gbs[o] += g;
            float* grow = gws + o * GAZ2_SLOT_DIM;
            for (int i = 0; i < GAZ2_SLOT_DIM; ++i) grow[i] += g * x[i];
        }
    }
    float* gwg0 = grads + L::OFF_W_GLOB;
    float* gbg0 = grads + L::OFF_B_GLOB;
    for (int o = 0; o < D; ++o) {
        if (c.g0[o] <= 0.0f) continue;
        float g = dg[o];
        if (g == 0.0f) continue;
        gbg0[o] += g;
        float* grow = gwg0 + o * GAZ2_GLOB_DIM;
        for (int i = 0; i < GAZ2_GLOB_DIM; ++i) grow[i] += g * f.glob[i];
    }
}

inline void fill_card_feat16(uint8_t card_ec, float cf[GAZ2_CFEAT_DIM]) noexcept {
    std::memset(cf, 0, sizeof(float) * GAZ2_CFEAT_DIM);
    uint8_t si = static_cast<uint8_t>(card_ec - 10);
    uint8_t z1 = shabbat::SLOW_ZONE1_BY_IDX[si];
    uint8_t sk = shabbat::SLOW_KIND_BY_IDX[si];
    cf[z1] = 1.0f;
    cf[10 + z1] = 1.0f;
    if (sk == shabbat::SLOW_DOUBLE_TROUBLE) {
        uint8_t z2 = static_cast<uint8_t>(shabbat::SLOW_ZONE2_BY_IDX[si]);
        cf[4 + z2] = 1.0f;
        cf[10 + z2] = 1.0f;
        cf[8] = 1.0f;
    } else if (sk == shabbat::SLOW_TIME_FLIES) {
        cf[9] = 1.0f;
    } else {
        cf[14] = 1.0f;
    }
    cf[15] = 1.0f;
}

struct GazMatSpan { size_t off; int rows; int cols; };

inline void append_trunk_mats(std::vector<GazMatSpan>& m) {
    using L = GazTrunkLayout;
    m.push_back({L::OFF_W_SLOT, GAZ2_D, GAZ2_SLOT_DIM});
    m.push_back({L::OFF_W_GLOB, GAZ2_D, GAZ2_GLOB_DIM});
    for (int b = 0; b < GAZ2_BLOCKS; ++b) {
        size_t bo = L::OFF_BLOCKS + static_cast<size_t>(b) * L::BLOCK_SZ;
        m.push_back({bo + L::BLK_OFF_W1, GAZ2_D, 3 * GAZ2_D});
        m.push_back({bo + L::BLK_OFF_WG, GAZ2_D, GAZ2_D});
        m.push_back({bo + L::BLK_OFF_W2, GAZ2_D, GAZ2_D});
        m.push_back({bo + L::BLK_OFF_WGU, GAZ2_D, 3 * GAZ2_D});
    }
    m.push_back({L::OFF_W_TRUNK, GAZ2_TRUNK_HID, GAZ2_TRUNK_IN});
    m.push_back({L::OFF_W_VAL, GAZ2_VAL_OUT, GAZ2_TRUNK_HID});
}

inline void quantize_params(
    const std::vector<float>& params,
    const std::vector<GazMatSpan>& mats,
    std::vector<float>& scales,
    std::vector<float>& biases,
    std::vector<uint8_t>& qbytes) {
    std::vector<uint8_t> is_mat(params.size(), 0);
    for (const auto& m : mats) {
        for (int r = 0; r < m.rows; ++r) {
            const float* row = params.data() + m.off + static_cast<size_t>(r) * static_cast<size_t>(m.cols);
            float mx = 0.0f;
            for (int c = 0; c < m.cols; ++c) { float a = std::fabs(row[c]); if (a > mx) mx = a; }
            float sc = (mx > 1e-8f) ? (mx / 127.0f) : 1.0f;
            float isc = 1.0f / sc;
            scales.push_back(sc);
            for (int c = 0; c < m.cols; ++c) {
                int q = std::clamp(static_cast<int>(std::lround(row[c] * isc)), -127, 127);
                qbytes.push_back(static_cast<uint8_t>(static_cast<int8_t>(q)));
                is_mat[m.off + static_cast<size_t>(r) * static_cast<size_t>(m.cols) + static_cast<size_t>(c)] = 1;
            }
        }
    }
    for (size_t i = 0; i < params.size(); ++i) if (!is_mat[i]) biases.push_back(params[i]);
}

inline void sim_quant_inplace(std::vector<float>& params, const std::vector<GazMatSpan>& mats) {
    for (const auto& m : mats) {
        for (int r = 0; r < m.rows; ++r) {
            float* row = params.data() + m.off + static_cast<size_t>(r) * static_cast<size_t>(m.cols);
            float mx = 0.0f;
            for (int c = 0; c < m.cols; ++c) { float a = std::fabs(row[c]); if (a > mx) mx = a; }
            float sc = (mx > 1e-8f) ? (mx / 127.0f) : 1.0f;
            float isc = 1.0f / sc;
            for (int c = 0; c < m.cols; ++c) {
                int q = std::clamp(static_cast<int>(std::lround(row[c] * isc)), -127, 127);
                row[c] = static_cast<float>(q) * sc;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Shared-Trunk TeamNet (~224K params)
// ---------------------------------------------------------------------------
struct Gaz2TeamNet {
    using L = GazTrunkLayout;
    static constexpr size_t W_PS1_SZ = GAZ2_T_POL_SHID * GAZ2_T_SLOT_IN;
    static constexpr size_t B_PS1_SZ = GAZ2_T_POL_SHID;
    static constexpr size_t W_PS2_SZ = 2 * GAZ2_T_POL_SHID;
    static constexpr size_t B_PS2_SZ = 2;
    static constexpr size_t W_PG_SZ = GAZ2_T_GLOB_ACTS * GAZ2_TRUNK_HID;
    static constexpr size_t B_PG_SZ = GAZ2_T_GLOB_ACTS;

    static constexpr size_t OFF_PS1 = L::OFF_POL_HEAD;
    static constexpr size_t OFF_BS1 = OFF_PS1 + W_PS1_SZ;
    static constexpr size_t OFF_PS2 = OFF_BS1 + B_PS1_SZ;
    static constexpr size_t OFF_BS2 = OFF_PS2 + W_PS2_SZ;
    static constexpr size_t OFF_PG = OFF_BS2 + B_PS2_SZ;
    static constexpr size_t OFF_BG = OFF_PG + W_PG_SZ;
    static constexpr size_t PARAM_COUNT = OFF_BG + B_PG_SZ;  // 224,029

    std::vector<float> params;

    void init(FastRng& rng) {
        params.assign(PARAM_COUNT, 0.0f);
        init_gaz_trunk(params, rng);
        detail::kaiming(params.data() + OFF_PS1, W_PS1_SZ, GAZ2_T_SLOT_IN, rng);
        detail::kaiming(params.data() + OFF_PS2, W_PS2_SZ, GAZ2_T_POL_SHID, rng, 0.1f);
        detail::kaiming(params.data() + OFF_PG, W_PG_SZ, GAZ2_TRUNK_HID, rng, 0.1f);
    }

    static std::vector<GazMatSpan> mats() {
        std::vector<GazMatSpan> m;
        append_trunk_mats(m);
        m.push_back({OFF_PS1, GAZ2_T_POL_SHID, GAZ2_T_SLOT_IN});
        m.push_back({OFF_PS2, 2, GAZ2_T_POL_SHID});
        m.push_back({OFF_PG, GAZ2_T_GLOB_ACTS, GAZ2_TRUNK_HID});
        return m;
    }

    float eval_value(const ObsFeat& f) const noexcept {
        GazTrunkCache c; gaz_trunk_forward(params.data(), f, c);
        const float* wv = params.data() + L::OFF_W_VAL;
        float z = params[L::OFF_B_VAL];
        for (int i = 0; i < GAZ2_TRUNK_HID; ++i) z += wv[i] * c.trunk_h[i];
        return detail::sigm(z);
    }

    void eval_logits(const ObsFeat& f, float& out_val, float out_logits[73], GazTrunkCache* c_out = nullptr, float sh_out[9][GAZ2_T_POL_SHID] = nullptr) const noexcept {
        GazTrunkCache loc; GazTrunkCache& c = c_out ? *c_out : loc;
        gaz_trunk_forward(params.data(), f, c);
        const float* wv = params.data() + L::OFF_W_VAL;
        float vz = params[L::OFF_B_VAL];
        for (int i = 0; i < GAZ2_TRUNK_HID; ++i) vz += wv[i] * c.trunk_h[i];
        out_val = detail::sigm(vz);

        const float (*H_L)[GAZ2_D] = c.blk[GAZ2_BLOCKS - 1].H_out;
        const float* ps1 = params.data() + OFF_PS1;
        const float* bs1 = params.data() + OFF_BS1;
        const float* ps2 = params.data() + OFF_PS2;
        const float* bs2 = params.data() + OFF_BS2;
        float h_part[GAZ2_T_POL_SHID];
        for (int k = 0; k < GAZ2_T_POL_SHID; ++k) {
            const float* w1h = ps1 + k * GAZ2_T_SLOT_IN + GAZ2_D;
            float s = bs1[k];
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) s += w1h[i] * c.trunk_h[i];
            h_part[k] = s;
        }
        const float* w2_0 = ps2;
        const float* w2_1 = ps2 + GAZ2_T_POL_SHID;
        for (int sl = 0; sl < 9; ++sl) {
            const float* es = H_L[sl];
            float s0 = bs2[0], s1 = bs2[1];
            for (int k = 0; k < GAZ2_T_POL_SHID; ++k) {
                const float* w1e = ps1 + k * GAZ2_T_SLOT_IN;
                float pre = h_part[k];
                for (int i = 0; i < GAZ2_D; ++i) pre += w1e[i] * es[i];
                float a = pre > 0.0f ? pre : 0.0f;
                if (sh_out) sh_out[sl][k] = a;
                s0 += w2_0[k] * a;
                s1 += w2_1[k] * a;
            }
            out_logits[sl] = s0;
            out_logits[9 + sl] = s1;
        }
        const float* pg = params.data() + OFF_PG;
        const float* bg = params.data() + OFF_BG;
        for (int a = 0; a < GAZ2_T_GLOB_ACTS; ++a) {
            const float* row = pg + a * GAZ2_TRUNK_HID;
            float s = bg[a];
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) s += row[i] * c.trunk_h[i];
            out_logits[18 + a] = s;
        }
    }

    template <typename MaskT>
    void eval_both(const ObsFeat& f, const MaskT& legal, float& out_val, float out_probs[73]) const noexcept {
        float logits[73];
        eval_logits(f, out_val, logits);
        float mx = -1e30f;
        for (uint8_t a = 0; a < 73; ++a) if (legal.test(a) && logits[a] > mx) mx = logits[a];
        float sum = 0.0f;
        for (uint8_t a = 0; a < 73; ++a) {
            if (!legal.test(a)) { out_probs[a] = 0.0f; continue; }
            float e = std::exp(std::clamp(logits[a] - mx, -30.0f, 0.0f));
            out_probs[a] = e; sum += e;
        }
        float inv = (sum > 0.0f) ? (1.0f / sum) : 0.0f;
        for (uint8_t a = 0; a < 73; ++a) out_probs[a] *= inv;
    }

    template <typename MaskT>
    float forward_backward(
        const ObsFeat& f, float target_v, const GazAux& aux,
        bool has_pol, const MaskT& legal, const float target_pi[73],
        float* g, float aux_w = 0.25f, float* out_vl = nullptr, float* out_pl = nullptr) const noexcept {
        GazTrunkCache c; float sh[9][GAZ2_T_POL_SHID]; float logits[73]; float dummy_v = 0.0f;
        eval_logits(f, dummy_v, logits, &c, has_pol ? sh : nullptr);

        float d_th[GAZ2_TRUNK_HID]{};
        float d_H_ex[9][GAZ2_D]{};

        // Value + 3 Aux
        const float* wv = params.data() + L::OFF_W_VAL;
        const float* bv = params.data() + L::OFF_B_VAL;
        float* gwv = g + L::OFF_W_VAL;
        float* gbv = g + L::OFF_B_VAL;
        float vt[GAZ2_VAL_OUT] = {target_v, aux.missions_left_frac, aux.spare_clocks_frac, aux.blocked_frac};
        float v_loss = 0.0f, a_loss = 0.0f, aw = aux_w / 3.0f;
        for (int j = 0; j < GAZ2_VAL_OUT; ++j) {
            const float* row = wv + j * GAZ2_TRUNK_HID;
            float* grow = gwv + j * GAZ2_TRUNK_HID;
            float z = bv[j];
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) z += row[i] * c.trunk_h[i];
            float pr = detail::sigm(z);
            float dz = 0.0f;
            if (j == 0) {
                float al = std::fabs(z);
                v_loss = std::max(z, 0.0f) - z * vt[0] + std::log1p(std::exp(-al));
                dz = pr - vt[0];
            } else {
                float df = pr - vt[j];
                a_loss += aw * df * df;
                dz = 2.0f * aw * df * pr * (1.0f - pr);
            }
            gbv[j] += dz;
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) {
                grow[i] += dz * c.trunk_h[i];
                d_th[i] += dz * row[i];
            }
        }

        // Policy
        float p_loss = 0.0f;
        if (has_pol && target_pi) {
            float mx = -1e30f;
            for (uint8_t a = 0; a < 73; ++a) if (legal.test(a) && logits[a] > mx) mx = logits[a];
            float probs[73]{}, sum = 0.0f;
            for (uint8_t a = 0; a < 73; ++a) {
                if (!legal.test(a)) continue;
                probs[a] = std::exp(logits[a] - mx);
                sum += probs[a];
            }
            float log_z = mx + std::log(std::max(1e-30f, sum));
            float inv = (sum > 0.0f) ? (1.0f / sum) : 0.0f;
            float dl[73]{};
            for (uint8_t a = 0; a < 73; ++a) {
                if (!legal.test(a)) continue;
                probs[a] *= inv;
                if (target_pi[a] > 0.0f) p_loss -= target_pi[a] * (logits[a] - log_z);
                dl[a] = probs[a] - target_pi[a];
            }
            const float (*H_L)[GAZ2_D] = c.blk[GAZ2_BLOCKS - 1].H_out;
            const float* ps1 = params.data() + OFF_PS1;
            const float* ps2 = params.data() + OFF_PS2;
            const float* w2_0 = ps2;
            const float* w2_1 = ps2 + GAZ2_T_POL_SHID;
            float* gps1 = g + OFF_PS1;
            float* gbs1 = g + OFF_BS1;
            float* gps2 = g + OFF_PS2;
            float* gbs2 = g + OFF_BS2;
            for (int sl = 0; sl < 9; ++sl) {
                float g0 = dl[sl], g1 = dl[9 + sl];
                if (g0 == 0.0f && g1 == 0.0f) continue;
                gbs2[0] += g0; gbs2[1] += g1;
                const float* es = H_L[sl];
                for (int k = 0; k < GAZ2_T_POL_SHID; ++k) {
                    float a = sh[sl][k];
                    gps2[k] += g0 * a;
                    gps2[GAZ2_T_POL_SHID + k] += g1 * a;
                    if (a <= 0.0f) continue;
                    float dpre = g0 * w2_0[k] + g1 * w2_1[k];
                    gbs1[k] += dpre;
                    const float* w1r = ps1 + k * GAZ2_T_SLOT_IN;
                    float* gw1r = gps1 + k * GAZ2_T_SLOT_IN;
                    for (int i = 0; i < GAZ2_D; ++i) { gw1r[i] += dpre * es[i]; d_H_ex[sl][i] += dpre * w1r[i]; }
                    for (int i = 0; i < GAZ2_TRUNK_HID; ++i) { gw1r[GAZ2_D + i] += dpre * c.trunk_h[i]; d_th[i] += dpre * w1r[GAZ2_D + i]; }
                }
            }
            const float* pg = params.data() + OFF_PG;
            float* gpg = g + OFF_PG;
            float* gbg = g + OFF_BG;
            for (int a = 0; a < GAZ2_T_GLOB_ACTS; ++a) {
                float ga = dl[18 + a];
                if (ga == 0.0f) continue;
                gbg[a] += ga;
                float* grow = gpg + a * GAZ2_TRUNK_HID;
                const float* wrow = pg + a * GAZ2_TRUNK_HID;
                for (int i = 0; i < GAZ2_TRUNK_HID; ++i) { grow[i] += ga * c.trunk_h[i]; d_th[i] += ga * wrow[i]; }
            }
        }
        gaz_trunk_backward(params.data(), f, c, d_th, has_pol ? d_H_ex : nullptr, g);
        if (out_vl) *out_vl = v_loss;
        if (out_pl) *out_pl = p_loss;
        return v_loss + a_loss + p_loss;
    }
};

// ---------------------------------------------------------------------------
// Shared-Trunk GremNet (~218K params)
// ---------------------------------------------------------------------------
struct Gaz2GremNet {
    using L = GazTrunkLayout;
    static constexpr size_t W_P1_SZ = GAZ2_G_POL_HID * GAZ2_G_POL_IN;
    static constexpr size_t B_P1_SZ = GAZ2_G_POL_HID;
    static constexpr size_t W_P2_SZ = GAZ2_G_POL_HID;
    static constexpr size_t B_P2_SZ = 1;

    static constexpr size_t OFF_P1 = L::OFF_POL_HEAD;
    static constexpr size_t OFF_BP1 = OFF_P1 + W_P1_SZ;
    static constexpr size_t OFF_P2 = OFF_BP1 + B_P1_SZ;
    static constexpr size_t OFF_BP2 = OFF_P2 + W_P2_SZ;
    static constexpr size_t PARAM_COUNT = OFF_BP2 + B_P2_SZ;  // 217,653

    std::vector<float> params;

    void init(FastRng& rng) {
        params.assign(PARAM_COUNT, 0.0f);
        init_gaz_trunk(params, rng);
        detail::kaiming(params.data() + OFF_P1, W_P1_SZ, GAZ2_G_POL_IN, rng);
        detail::kaiming(params.data() + OFF_P2, W_P2_SZ, GAZ2_G_POL_HID, rng, 0.1f);
    }

    static std::vector<GazMatSpan> mats() {
        std::vector<GazMatSpan> m;
        append_trunk_mats(m);
        m.push_back({OFF_P1, GAZ2_G_POL_HID, GAZ2_G_POL_IN});
        m.push_back({OFF_P2, 1, GAZ2_G_POL_HID});
        return m;
    }

    float eval_value(const ObsFeat& f) const noexcept {
        GazTrunkCache c; gaz_trunk_forward(params.data(), f, c);
        const float* wv = params.data() + L::OFF_W_VAL;
        float z = params[L::OFF_B_VAL];
        for (int i = 0; i < GAZ2_TRUNK_HID; ++i) z += wv[i] * c.trunk_h[i];
        return detail::sigm(z);
    }

    template <typename HandVec, typename ActVec>
    void eval_logits(const ObsFeat& f, const HandVec& hand, const ActVec& acts, float& out_val, float out_logits[27]) const noexcept {
        GazTrunkCache c; gaz_trunk_forward(params.data(), f, c);
        const float* wv = params.data() + L::OFF_W_VAL;
        float vz = params[L::OFF_B_VAL];
        for (int i = 0; i < GAZ2_TRUNK_HID; ++i) vz += wv[i] * c.trunk_h[i];
        out_val = detail::sigm(vz);

        float cfeat[3][GAZ2_CFEAT_DIM];
        for (uint8_t ci = 0; ci < hand.sz; ++ci) fill_card_feat16(hand.d[ci], cfeat[ci]);
        const float (*H_L)[GAZ2_D] = c.blk[GAZ2_BLOCKS - 1].H_out;
        const float* p1 = params.data() + OFF_P1;
        const float* bp1 = params.data() + OFF_BP1;
        const float* p2 = params.data() + OFF_P2;
        float bp2 = params[OFF_BP2];

        float h_part[GAZ2_G_POL_HID];
        for (int j = 0; j < GAZ2_G_POL_HID; ++j) {
            const float* w1h = p1 + j * GAZ2_G_POL_IN + GAZ2_D;
            float s = bp1[j];
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) s += w1h[i] * c.trunk_h[i];
            h_part[j] = s;
        }
        for (uint8_t k = 0; k < acts.sz; ++k) {
            uint8_t a = acts.d[k], ci = a / 9, sl = a % 9;
            float l = bp2;
            const float* es = H_L[sl];
            const float* cf = cfeat[ci];
            for (int j = 0; j < GAZ2_G_POL_HID; ++j) {
                const float* w1 = p1 + j * GAZ2_G_POL_IN;
                float z = h_part[j];
                for (int i = 0; i < GAZ2_D; ++i) z += w1[i] * es[i];
                for (int i = 0; i < GAZ2_CFEAT_DIM; ++i) z += w1[GAZ2_D + GAZ2_TRUNK_HID + i] * cf[i];
                if (z > 0.0f) l += z * p2[j];
            }
            out_logits[k] = l;
        }
    }

    template <typename HandVec, typename ActVec>
    void eval_both(const ObsFeat& f, const HandVec& hand, const ActVec& acts, float& out_val, float out_probs[27]) const noexcept {
        std::memset(out_probs, 0, sizeof(float) * 27);
        float logits[27];
        eval_logits(f, hand, acts, out_val, logits);
        if (acts.empty()) return;
        float mx = -1e30f;
        for (uint8_t k = 0; k < acts.sz; ++k) if (logits[k] > mx) mx = logits[k];
        float sum = 0.0f;
        for (uint8_t k = 0; k < acts.sz; ++k) {
            out_probs[k] = std::exp(std::clamp(logits[k] - mx, -30.0f, 0.0f));
            sum += out_probs[k];
        }
        float inv = (sum > 0.0f) ? (1.0f / sum) : 0.0f;
        for (uint8_t k = 0; k < acts.sz; ++k) out_probs[k] *= inv;
    }

    template <typename HandVec, typename ActVec>
    float forward_backward(
        const ObsFeat& f, float target_v, const GazAux& aux,
        bool has_pol, const HandVec& hand, const ActVec& acts, const float target_pi[27],
        float* g, float aux_w = 0.25f, float* out_vl = nullptr, float* out_pl = nullptr) const noexcept {
        GazTrunkCache c; gaz_trunk_forward(params.data(), f, c);
        float d_th[GAZ2_TRUNK_HID]{};
        float d_H_ex[9][GAZ2_D]{};

        // Value + 3 Aux
        const float* wv = params.data() + L::OFF_W_VAL;
        const float* bv = params.data() + L::OFF_B_VAL;
        float* gwv = g + L::OFF_W_VAL;
        float* gbv = g + L::OFF_B_VAL;
        float vt[GAZ2_VAL_OUT] = {target_v, aux.missions_left_frac, aux.spare_clocks_frac, aux.blocked_frac};
        float v_loss = 0.0f, a_loss = 0.0f, aw = aux_w / 3.0f;
        for (int j = 0; j < GAZ2_VAL_OUT; ++j) {
            const float* row = wv + j * GAZ2_TRUNK_HID;
            float* grow = gwv + j * GAZ2_TRUNK_HID;
            float z = bv[j];
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) z += row[i] * c.trunk_h[i];
            float pr = detail::sigm(z);
            float dz = 0.0f;
            if (j == 0) {
                float al = std::fabs(z);
                v_loss = std::max(z, 0.0f) - z * vt[0] + std::log1p(std::exp(-al));
                dz = pr - vt[0];
            } else {
                float df = pr - vt[j];
                a_loss += aw * df * df;
                dz = 2.0f * aw * df * pr * (1.0f - pr);
            }
            gbv[j] += dz;
            for (int i = 0; i < GAZ2_TRUNK_HID; ++i) { grow[i] += dz * c.trunk_h[i]; d_th[i] += dz * row[i]; }
        }

        // Policy
        float p_loss = 0.0f;
        if (has_pol && !acts.empty() && target_pi) {
            float cfeat[3][GAZ2_CFEAT_DIM];
            for (uint8_t ci = 0; ci < hand.sz; ++ci) fill_card_feat16(hand.d[ci], cfeat[ci]);
            const float (*H_L)[GAZ2_D] = c.blk[GAZ2_BLOCKS - 1].H_out;
            const float* p1 = params.data() + OFF_P1;
            const float* bp1 = params.data() + OFF_BP1;
            const float* p2 = params.data() + OFF_P2;
            float bp2 = params[OFF_BP2];

            float hid[27][GAZ2_G_POL_HID]{}, logits[27], mx = -1e30f;
            for (uint8_t k = 0; k < acts.sz; ++k) {
                uint8_t a = acts.d[k], ci = a / 9, sl = a % 9;
                float l = bp2;
                for (int j = 0; j < GAZ2_G_POL_HID; ++j) {
                    const float* w1 = p1 + j * GAZ2_G_POL_IN;
                    float z = bp1[j];
                    for (int i = 0; i < GAZ2_D; ++i) z += w1[i] * H_L[sl][i];
                    for (int i = 0; i < GAZ2_TRUNK_HID; ++i) z += w1[GAZ2_D + i] * c.trunk_h[i];
                    for (int i = 0; i < GAZ2_CFEAT_DIM; ++i) z += w1[GAZ2_D + GAZ2_TRUNK_HID + i] * cfeat[ci][i];
                    float hv = z > 0.0f ? z : 0.0f;
                    hid[k][j] = hv; l += hv * p2[j];
                }
                logits[k] = l;
                if (l > mx) mx = l;
            }
            float probs[27]{}, sum = 0.0f;
            for (uint8_t k = 0; k < acts.sz; ++k) { probs[k] = std::exp(logits[k] - mx); sum += probs[k]; }
            float log_z = mx + std::log(std::max(1e-30f, sum));
            float inv = (sum > 0.0f) ? (1.0f / sum) : 0.0f;
            for (uint8_t k = 0; k < acts.sz; ++k) {
                probs[k] *= inv;
                float dl = probs[k] - target_pi[k];
                if (target_pi[k] > 0.0f) p_loss -= target_pi[k] * (logits[k] - log_z);
                uint8_t a = acts.d[k], ci = a / 9, sl = a % 9;
                g[OFF_BP2] += dl;
                for (int j = 0; j < GAZ2_G_POL_HID; ++j) {
                    g[OFF_P2 + j] += dl * hid[k][j];
                    if (hid[k][j] <= 0.0f) continue;
                    float dz = dl * p2[j];
                    g[OFF_BP1 + j] += dz;
                    const float* w1 = p1 + j * GAZ2_G_POL_IN;
                    float* gw1 = g + OFF_P1 + j * GAZ2_G_POL_IN;
                    for (int i = 0; i < GAZ2_D; ++i) { gw1[i] += dz * H_L[sl][i]; d_H_ex[sl][i] += dz * w1[i]; }
                    for (int i = 0; i < GAZ2_TRUNK_HID; ++i) { gw1[GAZ2_D + i] += dz * c.trunk_h[i]; d_th[i] += dz * w1[GAZ2_D + i]; }
                    for (int i = 0; i < GAZ2_CFEAT_DIM; ++i) { gw1[GAZ2_D + GAZ2_TRUNK_HID + i] += dz * cfeat[ci][i]; }
                }
            }
        }
        gaz_trunk_backward(params.data(), f, c, d_th, has_pol ? d_H_ex : nullptr, g);
        if (out_vl) *out_vl = v_loss;
        if (out_pl) *out_pl = p_loss;
        return v_loss + a_loss + p_loss;
    }
};

struct GremAZModel {
    Gaz2TeamNet team;
    Gaz2GremNet grem;

    void init(uint64_t seed) {
        FastRng rng(seed);
        team.init(rng);
        grem.init(rng);
    }

    bool save(const std::string& path) const {
        std::ofstream os(path, std::ios::binary);
        if (!os) return false;
        uint32_t hdr[3] = {0x47415A32u, static_cast<uint32_t>(team.params.size()), static_cast<uint32_t>(grem.params.size())};
        os.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
        os.write(reinterpret_cast<const char*>(team.params.data()), static_cast<std::streamsize>(team.params.size() * 4));
        os.write(reinterpret_cast<const char*>(grem.params.data()), static_cast<std::streamsize>(grem.params.size() * 4));
        return os.good();
    }

    bool load(const std::string& path) {
        std::ifstream is(path, std::ios::binary);
        if (!is) return false;
        uint32_t hdr[3]{};
        is.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
        if (hdr[0] != 0x47415A32u || hdr[1] != Gaz2TeamNet::PARAM_COUNT || hdr[2] != Gaz2GremNet::PARAM_COUNT) return false;
        team.params.resize(hdr[1]);
        grem.params.resize(hdr[2]);
        is.read(reinterpret_cast<char*>(team.params.data()), static_cast<std::streamsize>(hdr[1] * 4));
        is.read(reinterpret_cast<char*>(grem.params.data()), static_cast<std::streamsize>(hdr[2] * 4));
        return is.good();
    }

    bool export_int8_json(const std::string& path) const {
        std::vector<float> ts, tb, gs, gb;
        std::vector<uint8_t> tq, gq;
        quantize_params(team.params, Gaz2TeamNet::mats(), ts, tb, tq);
        quantize_params(grem.params, Gaz2GremNet::mats(), gs, gb, gq);
        std::ofstream os(path);
        if (!os) return false;
        auto wrf = [&](const char* k, const std::vector<float>& v, bool comma) {
            os << "  \"" << k << "\": [";
            os << std::setprecision(7);
            for (size_t i = 0; i < v.size(); ++i) os << (i ? "," : "") << v[i];
            os << "]" << (comma ? "," : "") << "\n";
        };
        os << "{\n"
           << "  \"format\": \"GAZ2_INT8\",\n"
           << "  \"dims\": {\"slot\":" << GAZ2_SLOT_DIM << ",\"glob\":" << GAZ2_GLOB_DIM
           << ",\"cfeat\":" << GAZ2_CFEAT_DIM << ",\"d\":" << GAZ2_D << ",\"blocks\":" << GAZ2_BLOCKS
           << ",\"trunk_hid\":" << GAZ2_TRUNK_HID << ",\"val_out\":" << GAZ2_VAL_OUT
           << ",\"t_pol_shid\":" << GAZ2_T_POL_SHID << ",\"g_pol_hid\":" << GAZ2_G_POL_HID
           << ",\"team_acts\":73,\"t_glob_acts\":" << GAZ2_T_GLOB_ACTS
           << ",\"total_params\":" << (Gaz2TeamNet::PARAM_COUNT + Gaz2GremNet::PARAM_COUNT) << "},\n";
        wrf("team_scales", ts, true);
        wrf("team_biases", tb, true);
        os << "  \"team_q_b64\": \"" << detail::b64_enc(tq) << "\",\n";
        wrf("grem_scales", gs, true);
        wrf("grem_biases", gb, true);
        os << "  \"grem_q_b64\": \"" << detail::b64_enc(gq) << "\"\n}\n";
        return os.good();
    }
};

// ---------------------------------------------------------------------------
// Legacy Wave 9 GAZ1 Model Loader (for 200-seed head-to-head duplicate benchmarks!)
// ---------------------------------------------------------------------------
struct Gaz1Model {
    static constexpr int S_DIM = 20, G_DIM = 48, C_DIM = 10, SHID = 24, TIN = 96, H1 = 64, H2 = 32;
    static constexpr size_t O_WS = 0, O_BS = 480, O_W1 = 504, O_B1 = 6648, O_W2 = 6712, O_B2 = 8760, O_HD = 8792;
    std::vector<float> team_v, team_p, grem_v, grem_p;
    bool loaded = false;

    bool load_json(const std::string& path) {
        std::ifstream ifs(path);
        if (!ifs) return false;
        std::ostringstream oss; oss << ifs.rdbuf();
        shabbat::JsonValue j = shabbat::parse_json(oss.str());
        if (j.at("format").as_string() != "GAZ1") return false;
        auto rd = [&](const char* k, std::vector<float>& out) {
            const auto& arr = j.at(k).as_array();
            out.resize(arr.size());
            for (size_t i = 0; i < arr.size(); ++i) out[i] = static_cast<float>(arr[i].as_double());
        };
        rd("team_v", team_v); rd("team_p", team_p); rd("grem_v", grem_v); rd("grem_p", grem_p);
        loaded = true;
        return true;
    }

    static void trunk(const std::vector<float>& p, const ObsFeat& f, float se[9][SHID], float h2[H2]) noexcept {
        const float* ws = p.data() + O_WS; const float* bs = p.data() + O_BS;
        for (int sl = 0; sl < 9; ++sl) {
            for (int j = 0; j < SHID; ++j) {
                float a = bs[j];
                for (int i = 0; i < S_DIM; ++i) a += f.slot[sl][i] * ws[j * S_DIM + i];
                se[sl][j] = a > 0.0f ? a : 0.0f;
            }
        }
        float ti[TIN];
        for (int j = 0; j < SHID; ++j) {
            float sum = 0.0f, mx = se[0][j];
            for (int sl = 0; sl < 9; ++sl) { float v = se[sl][j]; sum += v; if (v > mx) mx = v; }
            ti[j] = sum * (1.0f / 9.0f);
            ti[SHID + j] = mx;
        }
        std::memcpy(ti + 48, f.glob, sizeof(float) * G_DIM);
        float h1[H1];
        const float* w1 = p.data() + O_W1; const float* b1 = p.data() + O_B1;
        for (int j = 0; j < H1; ++j) {
            float a = b1[j];
            for (int i = 0; i < TIN; ++i) a += ti[i] * w1[j * TIN + i];
            h1[j] = a > 0.0f ? a : 0.0f;
        }
        const float* w2 = p.data() + O_W2; const float* b2 = p.data() + O_B2;
        for (int j = 0; j < H2; ++j) {
            float a = b2[j];
            for (int i = 0; i < H1; ++i) a += h1[i] * w2[j * H1 + i];
            h2[j] = a > 0.0f ? a : 0.0f;
        }
    }

    float eval_val(const std::vector<float>& p, const ObsFeat& f) const noexcept {
        float se[9][SHID], h2[H2]; trunk(p, f, se, h2);
        float z = p[O_HD + H2];
        for (int i = 0; i < H2; ++i) z += h2[i] * p[O_HD + i];
        return detail::sigm(z);
    }

    template <typename MaskT>
    void eval_team(const ObsFeat& f, const MaskT& legal, float& out_v, float out_p[73]) const noexcept {
        out_v = eval_val(team_v, f);
        float se[9][SHID], h2[H2]; trunk(team_p, f, se, h2);
        constexpr int SIN = 56, TSH = 16;
        const float* ps1 = team_p.data() + O_HD;
        const float* bs1 = ps1 + SIN * TSH;
        const float* ps2 = bs1 + TSH;
        const float* bs2 = ps2 + TSH * 2;
        const float* pg = bs2 + 2;
        const float* bg = pg + H2 * 55;
        float logits[73];
        for (int sl = 0; sl < 9; ++sl) {
            float sh[TSH];
            for (int j = 0; j < TSH; ++j) {
                float a = bs1[j];
                for (int i = 0; i < SHID; ++i) a += se[sl][i] * ps1[j * SIN + i];
                for (int i = 0; i < H2; ++i) a += h2[i] * ps1[j * SIN + SHID + i];
                sh[j] = a > 0.0f ? a : 0.0f;
            }
            for (int k = 0; k < 2; ++k) {
                float l = bs2[k];
                for (int j = 0; j < TSH; ++j) l += sh[j] * ps2[k * TSH + j];
                logits[k * 9 + sl] = l;
            }
        }
        for (int a = 0; a < 55; ++a) {
            float l = bg[a];
            for (int i = 0; i < H2; ++i) l += h2[i] * pg[a * H2 + i];
            logits[18 + a] = l;
        }
        float mx = -1e30f;
        for (uint8_t a = 0; a < 73; ++a) if (legal.test(a) && logits[a] > mx) mx = logits[a];
        float sum = 0.0f;
        for (uint8_t a = 0; a < 73; ++a) {
            if (!legal.test(a)) { out_p[a] = 0.0f; continue; }
            out_p[a] = std::exp(std::clamp(logits[a] - mx, -30.0f, 0.0f)); sum += out_p[a];
        }
        float inv = sum > 0.0f ? (1.0f / sum) : 0.0f;
        for (uint8_t a = 0; a < 73; ++a) out_p[a] *= inv;
    }

    template <typename HandVec, typename ActVec>
    void eval_grem(const ObsFeat& f, const HandVec& hand, const ActVec& acts, float& out_v, float out_p[27]) const noexcept {
        out_v = eval_val(grem_v, f);
        std::memset(out_p, 0, sizeof(float) * 27);
        if (acts.empty()) return;
        float se[9][SHID], h2[H2]; trunk(grem_p, f, se, h2);
        float cfeat[3][C_DIM]{};
        for (uint8_t ci = 0; ci < hand.sz; ++ci) {
            uint8_t si = static_cast<uint8_t>(hand.d[ci] - 10);
            cfeat[ci][shabbat::SLOW_ZONE1_BY_IDX[si]] = 1.0f;
            if (shabbat::SLOW_KIND_BY_IDX[si] == shabbat::SLOW_DOUBLE_TROUBLE) {
                cfeat[ci][4 + shabbat::SLOW_ZONE2_BY_IDX[si]] = 1.0f;
                cfeat[ci][8] = 1.0f;
            }
            if (shabbat::SLOW_KIND_BY_IDX[si] == shabbat::SLOW_TIME_FLIES) cfeat[ci][9] = 1.0f;
        }
        constexpr int PIN = 66, GH = 16;
        const float* p1 = grem_p.data() + O_HD;
        const float* bp1 = p1 + PIN * GH;
        const float* p2 = bp1 + GH;
        float bp2 = p2[GH];
        float logits[27], mx = -1e30f;
        for (uint8_t k = 0; k < acts.sz; ++k) {
            uint8_t a = acts.d[k], ci = a / 9, sl = a % 9;
            float l = bp2;
            for (int j = 0; j < GH; ++j) {
                float z = bp1[j];
                for (int i = 0; i < SHID; ++i) z += se[sl][i] * p1[j * PIN + i];
                for (int i = 0; i < H2; ++i) z += h2[i] * p1[j * PIN + SHID + i];
                for (int i = 0; i < C_DIM; ++i) z += cfeat[ci][i] * p1[j * PIN + SHID + H2 + i];
                if (z > 0.0f) l += z * p2[j];
            }
            logits[k] = l;
            if (l > mx) mx = l;
        }
        float sum = 0.0f;
        for (uint8_t k = 0; k < acts.sz; ++k) { out_p[k] = std::exp(std::clamp(logits[k] - mx, -30.0f, 0.0f)); sum += out_p[k]; }
        float inv = sum > 0.0f ? (1.0f / sum) : 0.0f;
        for (uint8_t k = 0; k < acts.sz; ++k) out_p[k] *= inv;
    }
};

}  // namespace shabbat::gaz
