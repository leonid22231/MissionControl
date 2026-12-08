#include "dualsense_trigger_fx.hpp"
#include "../mcmitm_process_monitor.hpp"
#include <cctype>
#include <cstring>

namespace ams::controller::dualsense_fx {

    namespace {

        constexpr u8 FxOff       = 0x05;
        constexpr u8 FxFeedback  = 0x21;
        constexpr u8 FxWeapon    = 0x25;
        constexpr u8 FxVibration = 0x26;
        constexpr u8 FxBow       = 0x22;
        constexpr u8 FxGalloping = 0x23;
        constexpr u8 FxMachine   = 0x27;
        constexpr u8 FxSimpleFb  = 0x01;

        constexpr const char *GlobalEffectPath = "sdmc:/config/MissionControl/trigger_effect.ini";

        void ClearFx(u8 out[FxBlockSize]) {
            std::memset(out, 0, FxBlockSize);
        }

        void NormalizeName(const char *in, char *out, size_t out_size) {
            size_t i = 0;
            if (in == nullptr) {
                out[0] = '\0';
                return;
            }
            while (in[i] && i + 1 < out_size) {
                out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(in[i])));
                ++i;
            }
            out[i] = '\0';
        }

        u8 ParamOr(const u8 *params, bool has_params, size_t idx, u8 fallback) {
            if (has_params && params != nullptr) {
                return params[idx];
            }
            return fallback;
        }

        void DsxGameCube(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = 0x02; out[1] = 144; out[2] = 160; out[3] = 255;
        }
        void DsxVerySoft(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = 0x02; out[1] = 128; out[2] = 160; out[3] = 255;
        }
        void DsxSoft(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = 0x21; out[1] = 69; out[2] = 160; out[3] = 255;
        }
        void DsxHard(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = 0x21; out[1] = 32; out[2] = 160; out[3] = 255;
            out[4] = 255; out[5] = 255; out[6] = 255; out[7] = 255;
        }
        void DsxVeryHard(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = 0x21; out[1] = 16; out[2] = 160; out[3] = 255;
            out[4] = 255; out[5] = 255; out[6] = 255; out[7] = 255;
        }
        void DsxHardest(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = 0x02; out[1] = 0; out[2] = 255; out[3] = 255;
            out[4] = 255; out[5] = 255; out[6] = 255; out[7] = 255;
        }
        void DsxRigid(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = 0x01; out[1] = 0; out[2] = 255;
        }
        void DsxChoppy(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = 0x21; out[1] = 2; out[2] = 39; out[3] = 33; out[4] = 39; out[5] = 38; out[6] = 2;
        }
        void DsxMedium(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = 0x22; out[1] = 2; out[2] = 35; out[3] = 1; out[4] = 6; out[5] = 6; out[6] = 1; out[7] = 33;
        }
        void DsxVibrateTrigger(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = 0x27; out[1] = 37; out[2] = 35; out[3] = 6; out[4] = 39; out[5] = 33; out[6] = 35; out[7] = 34;
        }

        void FxMakeOff(u8 out[FxBlockSize]) {
            ClearFx(out); out[0] = FxOff;
        }

        void FxMakeFeedback(u8 out[FxBlockSize], u8 position, u8 strength) {
            ClearFx(out);
            if (position > 9 || strength == 0 || strength > 8) { FxMakeOff(out); return; }
            const u8 force_value = static_cast<u8>((strength - 1) & 0x07);
            u32 force_zones = 0;
            u16 active_zones = 0;
            for (int i = position; i < 10; ++i) {
                force_zones |= static_cast<u32>(force_value) << (3 * i);
                active_zones |= static_cast<u16>(1 << i);
            }
            out[0] = FxFeedback;
            out[1] = static_cast<u8>(active_zones & 0xff);
            out[2] = static_cast<u8>((active_zones >> 8) & 0xff);
            out[3] = static_cast<u8>(force_zones & 0xff);
            out[4] = static_cast<u8>((force_zones >> 8) & 0xff);
            out[5] = static_cast<u8>((force_zones >> 16) & 0xff);
            out[6] = static_cast<u8>((force_zones >> 24) & 0xff);
        }

        void FxMakeWeapon(u8 out[FxBlockSize], u8 start_pos, u8 end_pos, u8 strength) {
            ClearFx(out);
            if (start_pos < 2 || start_pos > 7 || end_pos > 8 || end_pos <= start_pos || strength == 0 || strength > 8) {
                FxMakeOff(out); return;
            }
            const u16 zones = static_cast<u16>((1 << start_pos) | (1 << end_pos));
            out[0] = FxWeapon;
            out[1] = static_cast<u8>(zones & 0xff);
            out[2] = static_cast<u8>((zones >> 8) & 0xff);
            out[3] = static_cast<u8>(strength - 1);
        }

        void FxMakeVibration(u8 out[FxBlockSize], u8 position, u8 amplitude, u8 frequency) {
            ClearFx(out);
            if (position > 9 || amplitude == 0 || amplitude > 8 || frequency == 0) { FxMakeOff(out); return; }
            const u8 strength_value = static_cast<u8>((amplitude - 1) & 0x07);
            u32 amp_zones = 0;
            u16 active_zones = 0;
            for (int i = position; i < 10; ++i) {
                amp_zones |= static_cast<u32>(strength_value) << (3 * i);
                active_zones |= static_cast<u16>(1 << i);
            }
            out[0] = FxVibration;
            out[1] = static_cast<u8>(active_zones & 0xff);
            out[2] = static_cast<u8>((active_zones >> 8) & 0xff);
            out[3] = static_cast<u8>(amp_zones & 0xff);
            out[4] = static_cast<u8>((amp_zones >> 8) & 0xff);
            out[5] = static_cast<u8>((amp_zones >> 16) & 0xff);
            out[6] = static_cast<u8>((amp_zones >> 24) & 0xff);
            out[9] = frequency;
        }

        void FxMakeBow(u8 out[FxBlockSize], u8 start_pos, u8 end_pos, u8 strength, u8 snap_force) {
            ClearFx(out);
            if (start_pos > 8 || end_pos > 8 || start_pos >= end_pos || strength == 0 || strength > 8 || snap_force == 0 || snap_force > 8) {
                FxMakeOff(out); return;
            }
            const u16 zones = static_cast<u16>((1 << start_pos) | (1 << end_pos));
            const u32 force_pair = static_cast<u32>((((strength - 1) & 0x07)) | (((snap_force - 1) & 0x07) << 3));
            out[0] = FxBow;
            out[1] = static_cast<u8>(zones & 0xff);
            out[2] = static_cast<u8>((zones >> 8) & 0xff);
            out[3] = static_cast<u8>(force_pair & 0xff);
            out[4] = static_cast<u8>((force_pair >> 8) & 0xff);
        }

        void FxMakeGalloping(u8 out[FxBlockSize], u8 start_pos, u8 end_pos, u8 first_foot, u8 second_foot, u8 frequency) {
            ClearFx(out);
            if (start_pos > 8 || end_pos > 9 || start_pos >= end_pos || first_foot > 6 || second_foot > 7 || first_foot >= second_foot || frequency == 0) {
                FxMakeOff(out); return;
            }
            const u16 zones = static_cast<u16>((1 << start_pos) | (1 << end_pos));
            const u32 time_ratio = static_cast<u32>((second_foot & 0x07) | ((first_foot & 0x07) << 3));
            out[0] = FxGalloping;
            out[1] = static_cast<u8>(zones & 0xff);
            out[2] = static_cast<u8>((zones >> 8) & 0xff);
            out[3] = static_cast<u8>(time_ratio & 0xff);
            out[4] = frequency;
        }

        void FxMakeMachine(u8 out[FxBlockSize], u8 start_pos, u8 end_pos, u8 amp_a, u8 amp_b, u8 frequency, u8 period) {
            ClearFx(out);
            if (start_pos > 8 || end_pos > 9 || end_pos <= start_pos || amp_a > 7 || amp_b > 7 || frequency == 0) {
                FxMakeOff(out); return;
            }
            const u16 zones = static_cast<u16>((1 << start_pos) | (1 << end_pos));
            const u32 strength_pair = static_cast<u32>((amp_a & 0x07) | ((amp_b & 0x07) << 3));
            out[0] = FxMachine;
            out[1] = static_cast<u8>(zones & 0xff);
            out[2] = static_cast<u8>((zones >> 8) & 0xff);
            out[3] = static_cast<u8>(strength_pair & 0xff);
            out[4] = frequency;
            out[5] = period;
        }

        void FxMakeSimpleFeedback(u8 out[FxBlockSize], u8 position, u8 strength) {
            ClearFx(out);
            out[0] = FxSimpleFb;
            out[1] = position;
            out[2] = strength;
        }

        bool ReadIniKey(const char *buf, const char *section, const char *key, char *out, size_t out_size) {
            const size_t key_len = std::strlen(key);
            const char *p = buf;
            bool in_section = (section == nullptr || section[0] == '\0');

            while (*p) {
                while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
                    ++p;
                }
                if (*p == '\0') {
                    break;
                }
                if (*p == ';' || *p == '#') {
                    while (*p && *p != '\n') ++p;
                    continue;
                }
                if (*p == '[') {
                    ++p;
                    char name[32] = {};
                    size_t i = 0;
                    while (*p && *p != ']' && *p != '\r' && *p != '\n' && i + 1 < sizeof(name)) {
                        name[i++] = static_cast<char>(std::tolower(static_cast<unsigned char>(*p++)));
                    }
                    name[i] = '\0';
                    while (*p && *p != '\n') ++p;
                    if (section == nullptr || section[0] == '\0') {
                        in_section = true;
                    } else {
                        char want[32] = {};
                        NormalizeName(section, want, sizeof(want));
                        in_section = (std::strcmp(name, want) == 0);
                    }
                    continue;
                }
                if (!in_section) {
                    while (*p && *p != '\n') ++p;
                    continue;
                }
                if (strncasecmp(p, key, key_len) == 0) {
                    const char *after = p + key_len;
                    while (*after == ' ' || *after == '\t') ++after;
                    if (*after == '=') {
                        ++after;
                        while (*after == ' ' || *after == '\t') ++after;
                        size_t i = 0;
                        while (*after && *after != '\r' && *after != '\n' && *after != ';' && i + 1 < out_size) {
                            if (*after == ' ' || *after == '\t') break;
                            out[i++] = static_cast<char>(std::tolower(static_cast<unsigned char>(*after++)));
                        }
                        out[i] = '\0';
                        return out[0] != '\0';
                    }
                }
                while (*p && *p != '\n') ++p;
            }
            return false;
        }

        bool ReadIniU8(const char *buf, const char *section, const char *key, u8 *out_val) {
            char tmp[16] = {};
            if (!ReadIniKey(buf, section, key, tmp, sizeof(tmp))) {
                return false;
            }
            unsigned int v = 0;
            for (const char *c = tmp; *c; ++c) {
                if (*c < '0' || *c > '9') return false;
                v = v * 10u + static_cast<unsigned int>(*c - '0');
                if (v > 255u) return false;
            }
            *out_val = static_cast<u8>(v);
            return true;
        }

        void ClearSide(SideConfig *side) {
            std::memset(side, 0, sizeof(*side));
            std::strncpy(side->preset, "off", sizeof(side->preset) - 1);
        }

        void ParseSide(const char *buf, const char *section, const char *fallback_preset, SideConfig *side) {
            ClearSide(side);
            char preset[32] = {};
            if (ReadIniKey(buf, section, "preset", preset, sizeof(preset))) {
                std::strncpy(side->preset, preset, sizeof(side->preset) - 1);
            } else if (fallback_preset && fallback_preset[0]) {
                std::strncpy(side->preset, fallback_preset, sizeof(side->preset) - 1);
            }

            bool any = false;
            for (size_t i = 0; i < MaxParams; ++i) {
                char key[8];
                util::SNPrintf(key, sizeof(key), "p%zu", i);
                u8 v = 0;
                if (ReadIniU8(buf, section, key, std::addressof(v))) {
                    side->params[i] = v;
                    any = true;
                }
            }
            side->has_params = any;
        }

        bool ReadFileToBuffer(const char *path, char *buf, size_t buf_size, size_t *out_len) {
            fs::FileHandle file;
            if (R_FAILED(fs::OpenFile(std::addressof(file), path, fs::OpenMode_Read))) {
                return false;
            }
            ON_SCOPE_EXIT { fs::CloseFile(file); };

            s64 size = 0;
            if (R_FAILED(fs::GetFileSize(std::addressof(size), file)) || size <= 0 || static_cast<size_t>(size) >= buf_size) {
                return false;
            }
            if (R_FAILED(fs::ReadFile(file, 0, buf, static_cast<size_t>(size)))) {
                return false;
            }
            buf[size] = '\0';
            if (out_len) *out_len = static_cast<size_t>(size);
            return true;
        }

        bool ParseEffectFile(const char *path, EffectConfig *out) {
            char buf[4096] = {};
            if (!ReadFileToBuffer(path, buf, sizeof(buf), nullptr)) {
                return false;
            }

            std::memset(out, 0, sizeof(*out));
            std::strncpy(out->path, path, sizeof(out->path) - 1);
            std::strncpy(out->mode, "both", sizeof(out->mode) - 1);

            char mode[16] = {};
            if (ReadIniKey(buf, "effect", "mode", mode, sizeof(mode))) {
                std::strncpy(out->mode, mode, sizeof(out->mode) - 1);
            }
            ReadIniKey(buf, "effect", "seq", out->seq, sizeof(out->seq));

            char preset[32] = {};
            if (!ReadIniKey(buf, "effect", "preset", preset, sizeof(preset))) {
                std::strncpy(preset, "off", sizeof(preset) - 1);
            }

            ParseSide(buf, "params", preset, std::addressof(out->both));
            if (out->both.preset[0] == '\0') {
                std::strncpy(out->both.preset, preset, sizeof(out->both.preset) - 1);
            }
            /* effect.preset wins as the shared preset name */
            std::strncpy(out->both.preset, preset, sizeof(out->both.preset) - 1);

            ParseSide(buf, "left", preset, std::addressof(out->left));
            ParseSide(buf, "right", preset, std::addressof(out->right));

            /* Lightbar override: [light] enable/color/r/g/b */
            out->light.enabled = false;
            std::strncpy(out->light.named, "player", sizeof(out->light.named) - 1);
            char enable[8] = {};
            if (ReadIniKey(buf, "light", "enable", enable, sizeof(enable))) {
                out->light.enabled = (std::strcmp(enable, "1") == 0) || (std::strcmp(enable, "true") == 0) || (std::strcmp(enable, "on") == 0);
            }
            char color[24] = {};
            if (ReadIniKey(buf, "light", "color", color, sizeof(color))) {
                std::strncpy(out->light.named, color, sizeof(out->light.named) - 1);
                if (std::strcmp(color, "player") != 0 && std::strcmp(color, "default") != 0) {
                    out->light.enabled = true;
                }
                if (std::strcmp(color, "player") == 0 || std::strcmp(color, "default") == 0) {
                    out->light.enabled = false;
                }
            }
            u8 r = 0, g = 0, b = 0;
            const bool has_r = ReadIniU8(buf, "light", "r", std::addressof(r));
            const bool has_g = ReadIniU8(buf, "light", "g", std::addressof(g));
            const bool has_b = ReadIniU8(buf, "light", "b", std::addressof(b));
            if (has_r || has_g || has_b) {
                out->light.r = r;
                out->light.g = g;
                out->light.b = b;
                if (out->light.named[0] == '\0' || std::strcmp(out->light.named, "player") == 0) {
                    std::strncpy(out->light.named, "custom", sizeof(out->light.named) - 1);
                }
                if (out->light.enabled || has_r || has_g || has_b) {
                    if (std::strcmp(out->light.named, "custom") == 0 || has_r || has_g || has_b) {
                        if (ReadIniKey(buf, "light", "enable", enable, sizeof(enable))) {
                            /* keep explicit enable */
                        } else if (std::strcmp(out->light.named, "player") != 0) {
                            out->light.enabled = true;
                        }
                    }
                }
            }

            out->valid = true;
            return true;
        }

    }

    bool ResolveLightRgb(const LightConfig &light, u8 *out_r, u8 *out_g, u8 *out_b) {
        if (!light.enabled) {
            return false;
        }

        char named[24] = {};
        NormalizeName(light.named, named, sizeof(named));

        if ((std::strcmp(named, "player") == 0) || (std::strcmp(named, "default") == 0)) {
            return false;
        }
        if ((std::strcmp(named, "off") == 0) || (std::strcmp(named, "black") == 0)) {
            *out_r = 0; *out_g = 0; *out_b = 0; return true;
        }
        if (std::strcmp(named, "blue") == 0)    { *out_r = 0;   *out_g = 0;   *out_b = 64;  return true; }
        if (std::strcmp(named, "red") == 0)     { *out_r = 64;  *out_g = 0;   *out_b = 0;   return true; }
        if (std::strcmp(named, "green") == 0)   { *out_r = 0;   *out_g = 64;  *out_b = 0;   return true; }
        if (std::strcmp(named, "pink") == 0)    { *out_r = 64;  *out_g = 0;   *out_b = 48;  return true; }
        if (std::strcmp(named, "cyan") == 0)    { *out_r = 0;   *out_g = 48;  *out_b = 64;  return true; }
        if (std::strcmp(named, "orange") == 0)  { *out_r = 64;  *out_g = 24;  *out_b = 0;   return true; }
        if (std::strcmp(named, "yellow") == 0)  { *out_r = 64;  *out_g = 48;  *out_b = 0;   return true; }
        if (std::strcmp(named, "purple") == 0)  { *out_r = 40;  *out_g = 0;   *out_b = 64;  return true; }
        if (std::strcmp(named, "white") == 0)   { *out_r = 48;  *out_g = 48;  *out_b = 48;  return true; }
        if (std::strcmp(named, "ps5") == 0)     { *out_r = 0;   *out_g = 24;  *out_b = 64;  return true; }

        /* custom / unknown with RGB fields */
        *out_r = light.r;
        *out_g = light.g;
        *out_b = light.b;
        return true;
    }

    void BuildFx(const char *preset_in, const u8 *params, bool has_params, u8 travel_pos, u8 out[FxBlockSize]) {
        char preset[32] = {};
        NormalizeName(preset_in, preset, sizeof(preset));
        if (preset[0] == '\0') {
            std::strncpy(preset, "off", sizeof(preset) - 1);
        }

        if ((std::strcmp(preset, "off") == 0) || (std::strcmp(preset, "normal") == 0)) {
            FxMakeOff(out);
            return;
        }
        if (std::strcmp(preset, "travel") == 0) {
            const u8 pos = has_params ? ParamOr(params, true, 0, travel_pos) : ((travel_pos > 0) ? travel_pos : 0x59);
            const u8 strength = ParamOr(params, has_params, 1, 0xFF);
            FxMakeSimpleFeedback(out, pos, strength);
            return;
        }
        if (std::strcmp(preset, "gamecube") == 0) { DsxGameCube(out); return; }
        if (std::strcmp(preset, "verysoft") == 0) { DsxVerySoft(out); return; }
        if (std::strcmp(preset, "soft") == 0) { DsxSoft(out); return; }
        if (std::strcmp(preset, "hard") == 0) { DsxHard(out); return; }
        if (std::strcmp(preset, "veryhard") == 0) { DsxVeryHard(out); return; }
        if (std::strcmp(preset, "hardest") == 0) { DsxHardest(out); return; }
        if (std::strcmp(preset, "rigid") == 0) { DsxRigid(out); return; }
        if (std::strcmp(preset, "choppy") == 0) { DsxChoppy(out); return; }
        if ((std::strcmp(preset, "medium") == 0) || (std::strcmp(preset, "pulse") == 0)) { DsxMedium(out); return; }
        if ((std::strcmp(preset, "vibratetrigger") == 0) || (std::strcmp(preset, "vibratetriggerpulse") == 0)) {
            DsxVibrateTrigger(out); return;
        }
        if ((std::strcmp(preset, "resistance") == 0) || (std::strcmp(preset, "feedback") == 0)) {
            FxMakeFeedback(out, ParamOr(params, has_params, 0, 0), ParamOr(params, has_params, 1, 7));
            return;
        }
        if (std::strcmp(preset, "bow") == 0) {
            FxMakeBow(out,
                ParamOr(params, has_params, 0, 1),
                ParamOr(params, has_params, 1, 7),
                ParamOr(params, has_params, 2, 5),
                ParamOr(params, has_params, 3, 5));
            return;
        }
        if (std::strcmp(preset, "galloping") == 0) {
            FxMakeGalloping(out,
                ParamOr(params, has_params, 0, 0),
                ParamOr(params, has_params, 1, 8),
                ParamOr(params, has_params, 2, 2),
                ParamOr(params, has_params, 3, 5),
                ParamOr(params, has_params, 4, 4));
            return;
        }
        if ((std::strcmp(preset, "gun") == 0) || (std::strcmp(preset, "semiautomaticgun") == 0) || (std::strcmp(preset, "weapon") == 0)) {
            FxMakeWeapon(out,
                ParamOr(params, has_params, 0, 2),
                ParamOr(params, has_params, 1, 6),
                ParamOr(params, has_params, 2, 8));
            return;
        }
        if ((std::strcmp(preset, "automaticgun") == 0) || (std::strcmp(preset, "shoot") == 0) || (std::strcmp(preset, "machinegun") == 0)) {
            FxMakeVibration(out,
                ParamOr(params, has_params, 0, 0),
                ParamOr(params, has_params, 1, 8),
                ParamOr(params, has_params, 2, 20));
            return;
        }
        if (std::strcmp(preset, "machine") == 0) {
            FxMakeMachine(out,
                ParamOr(params, has_params, 0, 1),
                ParamOr(params, has_params, 1, 9),
                ParamOr(params, has_params, 2, 6),
                ParamOr(params, has_params, 3, 3),
                ParamOr(params, has_params, 4, 20),
                ParamOr(params, has_params, 5, 4));
            return;
        }

        FxMakeOff(out);
    }

    bool LoadActiveEffectConfig(EffectConfig *out) {
        /* Always re-query foreground title — cached id can lag across game switches. */
        mc::CheckForProcessSwitch();
        const ncm::ProgramId program_id = mc::QueryForegroundProgramId();

        char game_path[0x120] = {};
        util::SNPrintf(game_path, sizeof(game_path),
            "sdmc:/config/MissionControl/games/%016lX/trigger_effect.ini",
            static_cast<unsigned long>(program_id.value));

        /* 1 game = 1 ini under games/<TID>/; else fall back to global. */
        if (ParseEffectFile(game_path, out)) {
            return true;
        }
        return ParseEffectFile(GlobalEffectPath, out);
    }

    void MakeConfigFingerprint(const EffectConfig &cfg, char *out_fp, size_t out_fp_size) {
        util::SNPrintf(out_fp, out_fp_size,
            "%s|%s|%s|%s|%d:%u,%u,%u,%u,%u,%u|%s|%d:%u,%u,%u,%u,%u,%u|%s|%d:%u,%u,%u,%u,%u,%u|L%d:%s:%u,%u,%u",
            cfg.path,
            cfg.seq,
            cfg.mode,
            cfg.both.preset, cfg.both.has_params ? 1 : 0,
            cfg.both.params[0], cfg.both.params[1], cfg.both.params[2],
            cfg.both.params[3], cfg.both.params[4], cfg.both.params[5],
            cfg.left.preset, cfg.left.has_params ? 1 : 0,
            cfg.left.params[0], cfg.left.params[1], cfg.left.params[2],
            cfg.left.params[3], cfg.left.params[4], cfg.left.params[5],
            cfg.right.preset, cfg.right.has_params ? 1 : 0,
            cfg.right.params[0], cfg.right.params[1], cfg.right.params[2],
            cfg.right.params[3], cfg.right.params[4], cfg.right.params[5],
            cfg.light.enabled ? 1 : 0, cfg.light.named,
            cfg.light.r, cfg.light.g, cfg.light.b);
    }

    bool ConfigChanged(const EffectConfig &cfg, const char *prev_path, const char *prev_seq, const char *prev_fp, char *out_fp, size_t out_fp_size) {
        MakeConfigFingerprint(cfg, out_fp, out_fp_size);
        if (prev_fp == nullptr || prev_fp[0] == '\0') {
            return true;
        }
        AMS_UNUSED(prev_path);
        AMS_UNUSED(prev_seq);
        return std::strcmp(out_fp, prev_fp) != 0;
    }

}
