/*
 * Copyright (c) 2020-2026 ndeadly
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 *
 * This program is distributed in the hope it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#include "dualsense_controller.hpp"
#include "../mcmitm_config.hpp"
#include "../mcmitm_process_monitor.hpp"
#include <stratosphere.hpp>
#include <cstring>

namespace ams::controller {

    namespace {

        constexpr u8 TriggerMax = UINT8_MAX;

        constexpr u16 TouchpadWidth = 1920;
        constexpr u16 TouchpadHeight = 1080;

        constinit const u8 PlayerLedFlags[] = {
            // Mimic the Switch's player LEDs
            0x01,
            0x03,
            0x0B,
            0x1B,
            0x11,
            0x09,
            0x19,
            0x0A
        };

        constinit const u8 NewPlayerLedFlags[] = {
            0x04,
            0x02,
            0x05,
            0x03,
            0x07,
            0x07,
            0x07,
            0x07
        };

        constinit const RGBColour PlayerLedBaseColours[] = {
            // Same colours used by PS4
            {0x00, 0x00, 0x04}, // blue
            {0x04, 0x00, 0x00}, // red
            {0x00, 0x04, 0x00}, // green
            {0x02, 0x00, 0x02}, // pink
            // New colours for controllers 5-8
            {0x00, 0x02, 0x02}, // cyan
            {0x03, 0x01, 0x00}, // orange
            {0x02, 0x02, 0x00}, // yellow
            {0x01, 0x00, 0x03}  // purple
        };

        constexpr u8 Step = 4;
        constinit const u8 LedBrightnessMultipliers[] = { 0, 1, 1 * Step, 2 * Step, 3 * Step, 4 * Step, 5 * Step, 6 * Step, 7 * Step, 8 * Step };

        constexpr u32 CrcSeed = 0x8C36CCAE; // CRC32 of {0xa2, 0x31} bytes at beginning of output report

        constexpr const char *DualsensePresentPath = "sdmc:/config/MissionControl/dualsense_connected";
        constexpr size_t MaxTrackedDualsense = 8;
        constexpr s32 WatcherThreadPriority = 20;
        constexpr size_t WatcherThreadStackSize = 0x4000;

        constinit os::SdkMutex g_fx_lock;
        constinit DualsenseController *g_fx_controllers[MaxTrackedDualsense] = {};
        constinit char g_fx_fp[256] = {};
        constinit bool g_fx_fp_valid = false;
        constinit bool g_fx_watcher_started = false;
        alignas(os::ThreadStackAlignment) constinit u8 g_fx_watcher_stack[WatcherThreadStackSize];
        constinit os::ThreadType g_fx_watcher_thread;

        void UpdateDualsensePresenceFlag(bool present) {
            if (present) {
                fs::CreateFile(DualsensePresentPath, 1);
                fs::FileHandle file;
                if (R_SUCCEEDED(fs::OpenFile(std::addressof(file), DualsensePresentPath, fs::OpenMode_Write))) {
                    const char mark = '1';
                    fs::SetFileSize(file, 1);
                    fs::WriteFile(file, 0, std::addressof(mark), 1, fs::WriteOption::Flush);
                    fs::CloseFile(file);
                }
            } else {
                fs::DeleteFile(DualsensePresentPath);
            }
        }

        size_t CountTrackedDualsenseLocked() {
            size_t count = 0;
            for (size_t i = 0; i < MaxTrackedDualsense; ++i) {
                if (g_fx_controllers[i] != nullptr) {
                    ++count;
                }
            }
            return count;
        }

        void MakeDefaultOffConfig(dualsense_fx::EffectConfig *out) {
            *out = {};
            std::strncpy(out->mode, "both", sizeof(out->mode) - 1);
            std::strncpy(out->both.preset, "off", sizeof(out->both.preset) - 1);
            out->light.enabled = false;
            std::strncpy(out->light.named, "player", sizeof(out->light.named) - 1);
            out->valid = true;
        }

        /* Hold g_fx_lock for the whole apply so Unregister/destructor cannot free under us. */
        void ApplyConfigToTrackedControllers(const dualsense_fx::EffectConfig &cfg, const char *fp) {
            std::scoped_lock lk(g_fx_lock);
            std::strncpy(g_fx_fp, fp, sizeof(g_fx_fp) - 1);
            g_fx_fp[sizeof(g_fx_fp) - 1] = '\0';
            g_fx_fp_valid = true;
            for (size_t i = 0; i < MaxTrackedDualsense; ++i) {
                if (g_fx_controllers[i] != nullptr) {
                    g_fx_controllers[i]->ApplyLiveEffectConfig(cfg, fp);
                }
            }
        }

        void TriggerFxWatcherThreadFunc(void *) {
            os::SleepThread(ams::TimeSpan::FromSeconds(2));

            bool presence = false;
            u64 last_program = 0;

            for (;;) {
                size_t tracked = 0;
                {
                    std::scoped_lock lk(g_fx_lock);
                    tracked = CountTrackedDualsenseLocked();
                }

                const bool want_presence = (tracked > 0);
                if (want_presence != presence) {
                    UpdateDualsensePresenceFlag(want_presence);
                    presence = want_presence;
                }

                const u64 now_program = mc::QueryForegroundProgramId().value;
                if (now_program != last_program) {
                    last_program = now_program;
                    std::scoped_lock lk(g_fx_lock);
                    g_fx_fp_valid = false;
                    g_fx_fp[0] = '\0';
                }

                if (tracked > 0) {
                    dualsense_fx::EffectConfig cfg = {};
                    if (!dualsense_fx::LoadActiveEffectConfig(std::addressof(cfg))) {
                        MakeDefaultOffConfig(std::addressof(cfg));
                    }
                    char fp[256] = {};
                    bool changed = false;
                    {
                        std::scoped_lock lk(g_fx_lock);
                        changed = dualsense_fx::ConfigChanged(cfg, nullptr, nullptr, g_fx_fp_valid ? g_fx_fp : "", fp, sizeof(fp));
                    }
                    if (changed) {
                        ApplyConfigToTrackedControllers(cfg, fp);
                    }
                }

                os::SleepThread(ams::TimeSpan::FromMilliSeconds(400));
            }
        }

        void EnsureTriggerFxWatcher() {
            bool need_start = false;
            {
                std::scoped_lock lk(g_fx_lock);
                if (!g_fx_watcher_started) {
                    g_fx_watcher_started = true;
                    need_start = true;
                }
            }
            if (!need_start) {
                return;
            }

            if (R_SUCCEEDED(os::CreateThread(std::addressof(g_fx_watcher_thread),
                TriggerFxWatcherThreadFunc,
                nullptr,
                g_fx_watcher_stack,
                WatcherThreadStackSize,
                WatcherThreadPriority
            ))) {
                os::SetThreadNamePointer(std::addressof(g_fx_watcher_thread), "mc::DsFxWatcher");
                os::StartThread(std::addressof(g_fx_watcher_thread));
            } else {
                std::scoped_lock lk(g_fx_lock);
                g_fx_watcher_started = false;
            }
        }

        void RegisterDualsenseForLiveFx(DualsenseController *controller) {
            {
                std::scoped_lock lk(g_fx_lock);
                for (size_t i = 0; i < MaxTrackedDualsense; ++i) {
                    if (g_fx_controllers[i] == controller) {
                        return;
                    }
                }
                for (size_t i = 0; i < MaxTrackedDualsense; ++i) {
                    if (g_fx_controllers[i] == nullptr) {
                        g_fx_controllers[i] = controller;
                        break;
                    }
                }
            }
            EnsureTriggerFxWatcher();
        }

        void UnregisterDualsenseForLiveFx(DualsenseController *controller) {
            std::scoped_lock lk(g_fx_lock);
            for (size_t i = 0; i < MaxTrackedDualsense; ++i) {
                if (g_fx_controllers[i] == controller) {
                    g_fx_controllers[i] = nullptr;
                }
            }
        }

    }

    DualsenseController::~DualsenseController() {
        UnregisterDualsenseForLiveFx(this);
    }

    Result DualsenseController::Initialize() {
        /* Stock order: wake report, Emulated init, feature reads. Live profiles from watcher. */
        R_TRY(this->PushRumbleLedState());
        R_TRY(EmulatedSwitchController::Initialize());

        R_TRY(this->GetVersionInfo(&m_version_info));
        R_TRY(this->GetCalibrationData(&m_motion_calibration));

        m_feature_flags0 = 0x03;
        m_feature_flags1 = 0x54;

        auto config = mitm::GetGlobalConfig();
        m_lightbar_brightness = config->misc.dualsense_lightbar_brightness;
        m_rumble_intensity    = static_cast<u8>(0x08 - config->misc.dualsense_vibration_intensity);
        if (config->misc.dualsense_adaptive_trigger_travel > 0) {
            m_feature_flags0 = 0x0F;
            m_adaptive_trigger_travel = static_cast<u8>(UINT8_MAX * config->misc.dualsense_adaptive_trigger_travel / 100.0f);
            m_trigger_threshold = (config->misc.analog_trigger_activation_threshold / 100.0f) * (config->misc.dualsense_adaptive_trigger_travel / 100.0f);
            u8 fx[11] = {};
            dualsense_fx::BuildFx("travel", nullptr, false, m_adaptive_trigger_travel, fx);
            std::memcpy(m_left_fx.data, fx, sizeof(m_left_fx.data));
            std::memcpy(m_right_fx.data, fx, sizeof(m_right_fx.data));
            std::strncpy(m_effect_preset, "travel", sizeof(m_effect_preset) - 1);
        } else {
            u8 fx[11] = {};
            dualsense_fx::BuildFx("off", nullptr, false, 0, fx);
            std::memcpy(m_left_fx.data, fx, sizeof(m_left_fx.data));
            std::memcpy(m_right_fx.data, fx, sizeof(m_right_fx.data));
            std::strncpy(m_effect_preset, "off", sizeof(m_effect_preset) - 1);
        }

        RegisterDualsenseForLiveFx(this);
        R_SUCCEED();
    }

    Result DualsenseController::SetVibration(const SwitchMotorData *motor_data) {
        m_rumble_state.amp_motor_left  = static_cast<u8>(255 * std::max(motor_data->left_motor.low_band_amp, motor_data->right_motor.low_band_amp));
        m_rumble_state.amp_motor_right = static_cast<u8>(255 * std::max(motor_data->left_motor.high_band_amp, motor_data->right_motor.high_band_amp));
        return this->PushRumbleLedState();
    }

    Result DualsenseController::CancelVibration() {
        m_rumble_state.amp_motor_left = 0;
        m_rumble_state.amp_motor_right = 0;
        return this->PushRumbleLedState();
    }

    void DualsenseController::ApplyEffectConfig(const dualsense_fx::EffectConfig &cfg) {
        std::scoped_lock lk(m_output_mutex);

        u8 left[11] = {};
        u8 right[11] = {};

        const bool split = (strcasecmp(cfg.mode, "split") == 0);
        if (split) {
            dualsense_fx::BuildFx(cfg.left.preset, cfg.left.params, cfg.left.has_params, m_adaptive_trigger_travel, left);
            dualsense_fx::BuildFx(cfg.right.preset, cfg.right.params, cfg.right.has_params, m_adaptive_trigger_travel, right);
            std::strncpy(m_effect_preset, "split", sizeof(m_effect_preset) - 1);
        } else {
            dualsense_fx::BuildFx(cfg.both.preset, cfg.both.params, cfg.both.has_params, m_adaptive_trigger_travel, left);
            std::memcpy(right, left, sizeof(right));
            std::strncpy(m_effect_preset, cfg.both.preset, sizeof(m_effect_preset) - 1);
        }

        std::memcpy(m_left_fx.data, left, sizeof(m_left_fx.data));
        std::memcpy(m_right_fx.data, right, sizeof(m_right_fx.data));
        m_feature_flags0 = 0x0F;

        u8 lr = 0, lg = 0, lb = 0;
        if (dualsense_fx::ResolveLightRgb(cfg.light, std::addressof(lr), std::addressof(lg), std::addressof(lb))) {
            m_light_override = true;
            m_lightbar_colour = { lr, lg, lb };
        } else {
            m_light_override = false;
            const SwitchPlayerNumber player_number = LedMaskToPlayerNumber(m_player_led_mask);
            if (player_number != SwitchPlayerNumber_Unknown) {
                RGBColour colour = PlayerLedBaseColours[player_number];
                const u8 multiplier = LedBrightnessMultipliers[m_lightbar_brightness];
                colour.r = static_cast<u8>(colour.r * multiplier);
                colour.g = static_cast<u8>(colour.g * multiplier);
                colour.b = static_cast<u8>(colour.b * multiplier);
                m_lightbar_colour = colour;
            } else {
                m_lightbar_colour = { 0, 0, 0 };
            }
        }
    }

    void DualsenseController::ApplyLiveEffectConfig(const dualsense_fx::EffectConfig &cfg, const char *fingerprint) {
        if (fingerprint != nullptr && fingerprint[0] != '\0' && std::strcmp(fingerprint, m_applied_fp) == 0) {
            return;
        }
        this->ApplyEffectConfig(cfg);
        if (R_SUCCEEDED(this->PushRumbleLedState())) {
            if (fingerprint != nullptr) {
                std::strncpy(m_applied_fp, fingerprint, sizeof(m_applied_fp) - 1);
                m_applied_fp[sizeof(m_applied_fp) - 1] = '\0';
            }
        } else {
            m_applied_fp[0] = '\0';
        }
    }

    Result DualsenseController::SetPlayerLed(u8 led_mask) {
        m_player_led_mask = led_mask;
        SwitchPlayerNumber player_number = LedMaskToPlayerNumber(led_mask);

        u16 fw_version = *reinterpret_cast<u16 *>(&m_version_info.data[43]);

        auto config = mitm::GetGlobalConfig();
        if (!config->misc.dualsense_enable_player_leds || (player_number == SwitchPlayerNumber_Unknown)) {
            m_led_flags = 0x00;
        } else if (fw_version < 0x0282) {
            m_led_flags = PlayerLedFlags[player_number];
        } else {
            m_led_flags = NewPlayerLedFlags[player_number];
        }

        // Disable LED fade-in
        m_led_flags |= 0x20;

        if (m_light_override) {
            R_RETURN(this->PushRumbleLedState());
        }

        RGBColour colour  = { 0, 0, 0 };
        if (player_number != SwitchPlayerNumber_Unknown) {
            colour = PlayerLedBaseColours[player_number];
            u8 multiplier = LedBrightnessMultipliers[m_lightbar_brightness];
            colour.r *= multiplier;
            colour.g *= multiplier;
            colour.b *= multiplier;
        }

        R_RETURN(this->SetLightbarColour(colour));
    }

    Result DualsenseController::SetLightbarColour(RGBColour colour) {
        m_lightbar_colour = colour;
        R_RETURN(this->PushRumbleLedState());
    }

    void DualsenseController::ProcessInputData(const bluetooth::HidReport *report) {
        auto dualsense_report = reinterpret_cast<const DualsenseReportData *>(&report->data);

        switch(dualsense_report->id) {
            case 0x01:
                this->MapInputReport0x01(dualsense_report); break;
            case 0x31:
                this->MapInputReport0x31(dualsense_report); break;
            default:
                break;
        }
    }

    void DualsenseController::MapInputReport0x01(const DualsenseReportData *src) {
        m_left_stick  = PackAnalogStickValues(src->input0x01.left_stick.x,  InvertAnalogStickValue(src->input0x01.left_stick.y));
        m_right_stick = PackAnalogStickValues(src->input0x01.right_stick.x, InvertAnalogStickValue(src->input0x01.right_stick.y));

        this->MapButtons(&src->input0x01.buttons);

        m_buttons.ZR = src->input0x01.right_trigger > (m_trigger_threshold * TriggerMax);
        m_buttons.ZL = src->input0x01.left_trigger  > (m_trigger_threshold * TriggerMax);
    }

    void DualsenseController::MapInputReport0x31(const DualsenseReportData *src) {
        m_ext_power = src->input0x31.usb;

        if (!src->input0x31.usb || src->input0x31.full) {
            m_charging = false;
        } else {
            m_charging = true;
        }

        u8 battery_level = src->input0x31.battery_level;
        if (!src->input0x31.usb) {
            battery_level++;
        }
        if (battery_level > 10) {
            battery_level = 10;
        }

        m_battery = static_cast<u8>(8 * (battery_level + 2) / 10) & 0x0e;

        m_left_stick  = PackAnalogStickValues(src->input0x31.left_stick.x,  InvertAnalogStickValue(src->input0x31.left_stick.y));
        m_right_stick = PackAnalogStickValues(src->input0x31.right_stick.x, InvertAnalogStickValue(src->input0x31.right_stick.y));

        this->MapButtons(&src->input0x31.buttons);

        m_buttons.ZR = src->input0x31.right_trigger > (m_trigger_threshold * TriggerMax);
        m_buttons.ZL = src->input0x31.left_trigger  > (m_trigger_threshold * TriggerMax);

        if (src->input0x31.buttons.touchpad) {
            for (int i = 0; i < 2; ++i) {
                const DualsenseTouchpadPoint *point = &src->input0x31.touch_points[i];

                bool active = point->contact & BIT(7) ? false : true;;
                if (active) {
                    u16 x = (point->x_hi << 8) | point->x_lo;

                    if (x < (0.15 * TouchpadWidth)) {
                        m_buttons.minus = 1;
                    } else if (x > (0.85 * TouchpadWidth)) {
                        m_buttons.plus = 1;
                    } else {
                        m_buttons.capture = 1;
                    }
                }
            }
        }

        m_accel.x = -src->input0x31.acc_z / float(m_motion_calibration.acc.z_max);
        m_accel.y = -src->input0x31.acc_x / float(m_motion_calibration.acc.x_max);
        m_accel.z =  src->input0x31.acc_y / float(m_motion_calibration.acc.y_max);

        m_gyro.x = -(float(src->input0x31.vel_z) - m_motion_calibration.gyro.roll_bias)  / ((m_motion_calibration.gyro.roll_max  - m_motion_calibration.gyro.roll_bias)  / m_motion_calibration.gyro.speed_max);
        m_gyro.y = -(float(src->input0x31.vel_x) - m_motion_calibration.gyro.pitch_bias) / ((m_motion_calibration.gyro.pitch_max - m_motion_calibration.gyro.pitch_bias) / m_motion_calibration.gyro.speed_max);
        m_gyro.z =  (float(src->input0x31.vel_y) - m_motion_calibration.gyro.yaw_bias) / ((m_motion_calibration.gyro.yaw_max - m_motion_calibration.gyro.yaw_bias) / m_motion_calibration.gyro.speed_max);
    }

    void DualsenseController::MapButtons(const DualsenseButtonData *buttons) {
        m_buttons.dpad_down  = (buttons->dpad == DualsenseDPad_S)  ||
                               (buttons->dpad == DualsenseDPad_SE) ||
                               (buttons->dpad == DualsenseDPad_SW);
        m_buttons.dpad_up    = (buttons->dpad == DualsenseDPad_N)  ||
                               (buttons->dpad == DualsenseDPad_NE) ||
                               (buttons->dpad == DualsenseDPad_NW);
        m_buttons.dpad_right = (buttons->dpad == DualsenseDPad_E)  ||
                               (buttons->dpad == DualsenseDPad_NE) ||
                               (buttons->dpad == DualsenseDPad_SE);
        m_buttons.dpad_left  = (buttons->dpad == DualsenseDPad_W)  ||
                               (buttons->dpad == DualsenseDPad_NW) ||
                               (buttons->dpad == DualsenseDPad_SW);

        m_buttons.A = buttons->circle;
        m_buttons.B = buttons->cross;
        m_buttons.X = buttons->triangle;
        m_buttons.Y = buttons->square;

        m_buttons.R  = buttons->R1;
        m_buttons.L  = buttons->L1;

        m_buttons.minus = buttons->share;
        m_buttons.plus  = buttons->options;

        m_buttons.lstick_press = buttons->L3;
        m_buttons.rstick_press = buttons->R3;

        m_buttons.capture = buttons->mute;
        m_buttons.home    = buttons->ps;
    }

    Result DualsenseController::GetVersionInfo(DualsenseVersionInfo *version_info) {
        bluetooth::HidReport output;
        R_TRY(this->GetReport(0x20, BtdrvBluetoothHhReportType_Feature, &output));

        auto response = reinterpret_cast<DualsenseReportData *>(&output.data);
        std::memcpy(version_info, &response->feature0x20.version_info, sizeof(DualsenseVersionInfo));

        R_SUCCEED();
    }

    Result DualsenseController::GetCalibrationData(DualsenseImuCalibrationData *calibration) {
        bluetooth::HidReport output;
        R_TRY(this->GetReport(0x05, BtdrvBluetoothHhReportType_Feature, &output));

        auto response = reinterpret_cast<DualsenseReportData *>(&output.data);
        std::memcpy(calibration, &response->feature0x05.calibration, sizeof(DualsenseImuCalibrationData));

        R_SUCCEED();
    }

    void DualsenseController::WriteTriggerFx(u8 *dst, const TriggerFx &fx) const {
        std::memcpy(dst, fx.data, sizeof(fx.data));
    }

    Result DualsenseController::PushRumbleLedState() {
        std::scoped_lock lk(m_output_mutex);

        DualsenseReportData report = {};
        report.id = 0x31;
        report.output0x31.data[0] = 0x02;
        report.output0x31.data[1] = m_feature_flags0;
        report.output0x31.data[2] = m_feature_flags1;
        report.output0x31.data[3] = m_rumble_state.amp_motor_right;
        report.output0x31.data[4] = m_rumble_state.amp_motor_left;

        this->WriteTriggerFx(&report.output0x31.data[11], m_right_fx);
        this->WriteTriggerFx(&report.output0x31.data[22], m_left_fx);

        report.output0x31.data[37] = m_rumble_intensity;
        report.output0x31.data[39] = 0x02 | 0x01;
        report.output0x31.data[42] = 0x02;
        report.output0x31.data[43] = 0x02;
        report.output0x31.data[44] = m_led_flags;
        report.output0x31.data[45] = m_lightbar_colour.r;
        report.output0x31.data[46] = m_lightbar_colour.g;
        report.output0x31.data[47] = m_lightbar_colour.b;
        report.output0x31.crc = crc32CalculateWithSeed(CrcSeed, report.output0x31.data, sizeof(report.output0x31.data));

        m_output_report.size = sizeof(report.output0x31) + sizeof(report.id);
        std::memcpy(m_output_report.data, &report, m_output_report.size);

        R_RETURN(this->WriteDataReport(&m_output_report));
    }

}
