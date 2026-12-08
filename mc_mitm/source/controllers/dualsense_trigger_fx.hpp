/*
 * DualSense adaptive-trigger helpers (DSX / Nielk1 encodings) + ini profile loader.
 */
#pragma once
#include <stratosphere.hpp>

namespace ams::controller::dualsense_fx {

    constexpr size_t FxBlockSize = 11;
    constexpr size_t MaxParams = 6;

    struct SideConfig {
        char preset[32];
        u8 params[MaxParams];
        bool has_params;
    };

    struct LightConfig {
        bool enabled;       /* true => override DualSense lightbar colour */
        char named[24];     /* player | off | blue | red | ... | custom */
        u8 r;
        u8 g;
        u8 b;
    };

    struct EffectConfig {
        char mode[16];      /* both | split */
        char seq[32];
        SideConfig both;
        SideConfig left;
        SideConfig right;
        LightConfig light;
        char path[0x120];
        bool valid;
    };

    /* Build 11-byte trigger program for a preset (+ optional DSX-style params). */
    void BuildFx(const char *preset, const u8 *params, bool has_params, u8 travel_pos, u8 out[FxBlockSize]);

    /* Resolve named/custom light into RGB. Returns false for player-default (no override). */
    bool ResolveLightRgb(const LightConfig &light, u8 *out_r, u8 *out_g, u8 *out_b);

    /* Resolve active profile: per-game if present, else global. */
    bool LoadActiveEffectConfig(EffectConfig *out);

    /* True if config fingerprint differs from previous (path/seq/contents). */
    bool ConfigChanged(const EffectConfig &cfg, const char *prev_path, const char *prev_seq, const char *prev_fp, char *out_fp, size_t out_fp_size);

    void MakeConfigFingerprint(const EffectConfig &cfg, char *out_fp, size_t out_fp_size);

}
