// core/config: reading mothervr.json in both layouts, sanitizing, writing
// with unknown keys kept, describe, the settings store over a file store,
// and the -vrforce* and -vrscale switches.

#include "core/config/launch_options.h"
#include "core/config/settings_json.h"
#include "core/config/settings_store.h"
#include "core/config/settings_table.h"
#include "core/config/tuning.h"
#include "fakes/fakes.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace omvr::core::config;
using nlohmann::json;
using omvr::tests::MemoryFileStore;
using omvr::tests::RecordingLog;

TEST_CASE("defaults") {
    const Settings s{};
    CHECK(s.vr_runtime == VRRuntime::OpenVR);
    CHECK(s.rendering.mirror_view_type == MirrorViewType::RightEye);
    CHECK(s.rendering.symmetric_mirror_view);
    CHECK(s.rendering.pixel_scale == 1.0f);
    CHECK(s.rendering.clipping_blinders);
    CHECK(s.rendering.stereo_aa == StereoAA::Auto);
    CHECK(s.input.snap_rotation);
    CHECK(s.input.snap_rotation_segments == 12);
    CHECK(s.input.vr_input_relative_walking);
    CHECK(s.input.vr_input_strafing);
    CHECK_FALSE(s.input.toggle_grips);
    CHECK_FALSE(s.input.toggle_crouch);
    CHECK_FALSE(s.debug.debug);
    CHECK_FALSE(s.debug.skip_startup_intro);
}

TEST_CASE("v2 comfort: defaults are v1's, each key applies on its own") {
    Settings s;
    CHECK(s.comfort.smooth_turn_speed == 0.0f);
    CHECK(s.comfort.snap_turn_repeat_ms == 300);

    s = read_config(
        json::parse(R"({"Settings": {"Comfort": {"SmoothTurnSpeed": 120, "SnapTurnRepeatMs": 0}}})"));
    CHECK(s.comfort.smooth_turn_speed == 120.0f);
    CHECK(s.comfort.snap_turn_repeat_ms == 0);

    json out = json::object();
    write_config(out, s);
    CHECK(out["Settings"]["Comfort"]["SmoothTurnSpeed"] == 120.0f);
    CHECK(out["Settings"]["Comfort"]["SnapTurnRepeatMs"] == 0);
    CHECK_FALSE(out["Settings"].contains("EnhancedMode"));
}

TEST_CASE("v2 keys: defaults give v1 (spec 22 §3.1, 21 §15)") {
    const Settings s;
    CHECK_FALSE(s.comfort.snap_turn_fade);
    CHECK(s.comfort.vignette == 0.0f);
    CHECK(s.comfort.play_mode == PlayMode::Seated);
    CHECK(s.comfort.standing_eye_height == 0.0f);
    CHECK(s.comfort.world_scale == 1.0f);
    CHECK_FALSE(s.controls.interaction_aware_turning);
    CHECK_FALSE(s.controls.turn_only_stick);
    CHECK_FALSE(s.controls.vr_off_hotkey);
    CHECK_FALSE(s.controls.crash_safe_log);
    CHECK_FALSE(s.hands.enabled);
    CHECK(s.hands.aim_from_hand);
    CHECK(s.hands.flashlight_aim == FlashlightAim::Head);
    CHECK(s.hands.throw_strength == 1.0f);
    CHECK_FALSE(s.hands.haptics.enabled);
    CHECK(s.hands.haptics.strength == 1.0f);
    CHECK(s.hands.haptics.game_rumble);
    CHECK(s.body.visible == BodyVisible::Full);
    CHECK_FALSE(s.body.real_crouch);
}

TEST_CASE("v2 keys: nested Hands.Haptics and string enums round trip") {
    const Settings s = read_config(json::parse(R"({"Settings": {
        "Comfort": {"PlayMode": "Standing", "Vignette": 0.5},
        "Controls": {"VrOffHotkey": true},
        "Hands": {"Enabled": true, "FlashlightAim": "LeftHand", "Haptics": {"Enabled": true, "Firing": false}},
        "Body": {"Visible": "HandsOnly", "EyeForward": 0.1}}})"));
    CHECK(s.comfort.play_mode == PlayMode::Standing);
    CHECK(s.comfort.vignette == 0.5f);
    CHECK(s.controls.vr_off_hotkey);
    CHECK(s.hands.enabled);
    CHECK(s.hands.flashlight_aim == FlashlightAim::LeftHand);
    CHECK(s.hands.haptics.enabled);
    CHECK_FALSE(s.hands.haptics.firing);
    CHECK(s.hands.haptics.damage); // missing: default
    CHECK(s.body.visible == BodyVisible::HandsOnly);
    CHECK(s.body.eye_forward == doctest::Approx(0.1f));

    json out = json::parse(R"({"Settings": {"Hands": {"Haptics": {"Mine": 1}}}})");
    write_config(out, s);
    CHECK(out["Settings"]["Hands"]["Haptics"]["Firing"] == false);
    CHECK(out["Settings"]["Hands"]["Haptics"]["Mine"] == 1); // unknown key kept
    CHECK(out["Settings"]["Hands"]["FlashlightAim"] == "LeftHand");
    CHECK(out["Settings"]["Comfort"]["PlayMode"] == "Standing");
    CHECK(out["Settings"]["Body"]["Visible"] == "HandsOnly");
    CHECK(read_config(out).hands.haptics.enabled);

    // Case-sensitive: anything else is the default.
    CHECK(read_config(json::parse(R"({"Settings": {"Comfort": {"PlayMode": "standing"}}})"))
              .comfort.play_mode == PlayMode::Seated);
    // Hands.Haptics that is not an object reads as defaults.
    CHECK(read_config(json::parse(R"({"Settings": {"Hands": {"Haptics": 3}}})")).hands.haptics.game_rumble);
}

TEST_CASE("sanitize: v2 ranges (spec 22 §3.1, 21 §15)") {
    Settings s;
    s.comfort.vignette            = 1.5f;
    s.comfort.standing_eye_height = 0.8f;
    s.comfort.world_scale         = 2.0f;
    s.hands.throw_strength        = 3.0f;
    s.hands.smoothing             = -0.1f;
    s.hands.haptics.strength      = std::numeric_limits<float>::quiet_NaN();
    s.body.eye_forward            = 0.5f;
    s.body.seated_eye_raise       = -0.9f;
    sanitize(s);
    CHECK(s.comfort.vignette == 0.0f);
    CHECK(s.comfort.standing_eye_height == 0.0f);
    CHECK(s.comfort.world_scale == 1.0f);
    CHECK(s.hands.throw_strength == 1.0f);
    CHECK(s.hands.smoothing == 0.0f);
    CHECK(s.hands.haptics.strength == 1.0f);
    CHECK(s.body.eye_forward == doctest::Approx(0.2f)); // clamped
    CHECK(s.body.seated_eye_raise == doctest::Approx(-0.5f));

    s.comfort.standing_eye_height = 1.75f;
    s.comfort.vignette            = 0.4f;
    s.body.eye_forward            = std::numeric_limits<float>::quiet_NaN();
    sanitize(s);
    CHECK(s.comfort.standing_eye_height == 1.75f);
    CHECK(s.comfort.vignette == 0.4f);
    CHECK(s.body.eye_forward == 0.0f);
}

// Spec 24 §10 r11: the keys of §15 and §16, file only (items 15 to 17 are
// not shown).
TEST_CASE("Graphics r11 keys: defaults, the brightness's range, the file") {
    const Settings defaults{};
    CHECK_FALSE(defaults.graphics.constant_smoke_lighting);
    CHECK(defaults.graphics.constant_smoke_brightness == 0.15f);
    CHECK_FALSE(defaults.graphics.full_shadow_detail);

    Settings s;
    for (const auto& [in, out] : std::vector<std::pair<float, float>>{
             {0.0f, 0.0f}, {0.4f, 0.4f}, {1.0f, 1.0f}, {-0.5f, 0.0f}, {7.0f, 1.0f}, {std::nanf(""), 0.15f}}) {
        s.graphics.constant_smoke_brightness = in;
        sanitize(s);
        CHECK(s.graphics.constant_smoke_brightness == out);
    }

    json root                    = json::object();
    root["Settings"]["Graphics"] = {{"ConstantSmokeLighting", true},
                                    {"ConstantSmokeBrightness", 0.3},
                                    {"FullShadowDetail", 1},
                                    {"Unknown", "kept"}};
    Settings read                = read_config(root);
    CHECK(read.graphics.constant_smoke_lighting);
    CHECK(read.graphics.constant_smoke_brightness == doctest::Approx(0.3f));
    CHECK_FALSE(read.graphics.full_shadow_detail); // non-bool: default

    root["Settings"]["Graphics"]["ConstantSmokeBrightness"] = "bright";
    root["Settings"]["Graphics"]["ConstantSmokeLighting"]   = "on";
    read                                                    = read_config(root);
    CHECK(read.graphics.constant_smoke_brightness == 0.15f); // non-number: default
    CHECK_FALSE(read.graphics.constant_smoke_lighting);

    read.graphics.full_shadow_detail = true;
    write_config(root, read);
    CHECK(root["Settings"]["Graphics"]["Unknown"] == "kept");
    CHECK(root["Settings"]["Graphics"]["ConstantSmokeLighting"] == false);
    CHECK(root["Settings"]["Graphics"]["ConstantSmokeBrightness"] == doctest::Approx(0.15));
    CHECK(root["Settings"]["Graphics"]["FullShadowDetail"] == true);

    for (const char* name :
         {"mvr_constantsmokelighting", "mvr_constantsmokebrightness", "mvr_fullshadowdetail"})
        CHECK(find_command(name) == nullptr);
}

TEST_CASE("sanitize: comfort ranges (spec 22 §3.1)") {
    const auto speed = [](float v) {
        Settings s;
        s.comfort.smooth_turn_speed = v;
        sanitize(s);
        return s.comfort.smooth_turn_speed;
    };
    CHECK(speed(0.0f) == 0.0f);
    CHECK(speed(10.0f) == 30.0f);
    CHECK(speed(90.0f) == 90.0f);
    CHECK(speed(500.0f) == 360.0f);
    CHECK(speed(-45.0f) == 0.0f);
    CHECK(speed(std::numeric_limits<float>::quiet_NaN()) == 0.0f);

    const auto repeat = [](int v) {
        Settings s;
        s.comfort.snap_turn_repeat_ms = v;
        sanitize(s);
        return s.comfort.snap_turn_repeat_ms;
    };
    CHECK(repeat(0) == 0);
    CHECK(repeat(100) == 150);
    CHECK(repeat(450) == 450);
    CHECK(repeat(5000) == 1000);
    CHECK(repeat(-1) == 300);
}

TEST_CASE("read_config reads every key of the original layout") {
    const json root  = json::parse(R"({"Settings": {
        "VRRuntime": "OpenXR", "DebugOptions": true, "SkipStartupIntro": true,
        "Rendering": {"MirrorViewType": "LeftEye", "SymmetricMirrorView": false, "PixelScale": 1.5,
                      "ClippingBlinders": false, "StereoAntiAliasing": "On"},
        "Input": {"SnapRotation": false, "SnapRotationSegments": 24, "VRInputRelativeWalking": false,
                  "VRInputStrafing": false, "ToggleGrips": true, "ToggleCrouch": true}}})");
    const Settings s = read_config(root);
    CHECK(s.vr_runtime == VRRuntime::OpenXR);
    CHECK(s.debug.debug);
    CHECK(s.debug.skip_startup_intro);
    CHECK(s.rendering.mirror_view_type == MirrorViewType::LeftEye);
    CHECK_FALSE(s.rendering.symmetric_mirror_view);
    CHECK(s.rendering.pixel_scale == 1.5f);
    CHECK_FALSE(s.rendering.clipping_blinders);
    CHECK(s.rendering.stereo_aa == StereoAA::On);
    CHECK_FALSE(s.input.snap_rotation);
    CHECK(s.input.snap_rotation_segments == 24);
    CHECK_FALSE(s.input.vr_input_relative_walking);
    CHECK_FALSE(s.input.vr_input_strafing);
    CHECK(s.input.toggle_grips);
    CHECK(s.input.toggle_crouch);
}

TEST_CASE("read_config takes the original's integers for enums") {
    const Settings s = read_config(json::parse(R"({"Settings": {"VRRuntime": 3,
        "Rendering": {"MirrorViewType": 0, "StereoAntiAliasing": 2}}})"));
    CHECK(s.vr_runtime == VRRuntime::OpenXR);
    CHECK(s.rendering.mirror_view_type == MirrorViewType::BothEyes);
    CHECK(s.rendering.stereo_aa == StereoAA::Off);

    const Settings out_of_range =
        read_config(json::parse(R"({"Settings": {"VRRuntime": 4, "Rendering": {"MirrorViewType": -1}}})"));
    CHECK(out_of_range.vr_runtime == VRRuntime::OpenVR);
    CHECK(out_of_range.rendering.mirror_view_type == MirrorViewType::RightEye);
}

TEST_CASE("read_config: legacy spellings and layout") {
    CHECK(read_config(json::parse(R"({"Settings": {"VRRuntime": "Disabled"}})")).vr_runtime ==
          VRRuntime::None);
    CHECK(read_config(json::parse(R"({"Settings": {"VRRuntime": "Oculus"}})")).vr_runtime ==
          VRRuntime::Oculus);

    const Settings legacy =
        read_config(json::parse(R"({"DebugOptions": {"SkipStartupIntro": true, "DevDebugOptions": true}})"));
    CHECK(legacy.debug.skip_startup_intro);
    CHECK(legacy.debug.debug);

    // The original's keys win over the legacy object.
    const Settings both = read_config(
        json::parse(R"({"DebugOptions": {"DevDebugOptions": true}, "Settings": {"DebugOptions": false}})"));
    CHECK_FALSE(both.debug.debug);
}

TEST_CASE("read_config: wrong types and missing parts give defaults") {
    const Settings s = read_config(json::parse(R"({"Settings": {"VRRuntime": "SteamVR",
        "Rendering": {"PixelScale": "big"}, "Input": {"SnapRotation": 1, "SnapRotationSegments": "6"}}})"));
    CHECK(s.vr_runtime == VRRuntime::OpenVR);
    CHECK(s.rendering.pixel_scale == 1.0f);
    CHECK(s.input.snap_rotation);
    CHECK(s.input.snap_rotation_segments == 12);

    CHECK(read_config(json::parse("[]")).vr_runtime == VRRuntime::OpenVR);
    CHECK(read_config(json::parse(R"({"Settings": 3})")).input.snap_rotation_segments == 12);
    CHECK(read_config(json::parse(R"({"Settings": {"Rendering": 3}})")).rendering.pixel_scale == 1.0f);
}

TEST_CASE("read_config: numbers outside int or float end at the setting's range") {
    Settings s = read_config(json::parse(R"({"Settings": {
        "Rendering": {"PixelScale": 1e39},
        "Input": {"SnapRotationSegments": 1e10},
        "Graphics": {"StreamingTextureHeapMB": 3e9, "StreamingModelHeapMB": -3e9}}})"));
    sanitize(s);
    CHECK(s.graphics.streaming_texture_heap_mb == kTextureHeapMbMax); // clamped, not 0
    CHECK(s.graphics.streaming_model_heap_mb == 0);                   // the game's own size
    CHECK(s.input.snap_rotation_segments == 24);                      // as any large count
    CHECK(s.rendering.pixel_scale == 1.0f);                           // out of range: default

    // A 64-bit integer and a fraction: held to int, and truncated as before.
    s = read_config(json::parse(R"({"Settings": {"Graphics": {"StreamingTextureHeapMB": 9223372036854775807,
        "StreamingModelHeapMB": 512.9}}})"));
    CHECK(s.graphics.streaming_texture_heap_mb == std::numeric_limits<int>::max());
    CHECK(s.graphics.streaming_model_heap_mb == 512);
    // A boolean still reads as 0 or 1, as nlohmann reads it.
    s = read_config(json::parse(R"({"Settings": {"Input": {"SnapRotationSegments": true}}})"));
    CHECK(s.input.snap_rotation_segments == 1);
}

TEST_CASE("sanitize: Oculus is OpenXR, pixel scale range, snap segment steps") {
    Settings s;
    s.vr_runtime                   = VRRuntime::Oculus;
    s.rendering.pixel_scale        = 10.0f;
    s.input.snap_rotation_segments = 13;
    sanitize(s);
    CHECK(s.vr_runtime == VRRuntime::OpenXR);
    CHECK(s.rendering.pixel_scale == 1.0f);
    CHECK(s.input.snap_rotation_segments == 12);

    s.rendering.pixel_scale = std::numeric_limits<float>::quiet_NaN();
    sanitize(s);
    CHECK(s.rendering.pixel_scale == 1.0f);
    s.rendering.pixel_scale = kPixelScaleMin;
    sanitize(s);
    CHECK(s.rendering.pixel_scale == kPixelScaleMin);
    s.rendering.pixel_scale = kPixelScaleMax;
    sanitize(s);
    CHECK(s.rendering.pixel_scale == kPixelScaleMax);

    CHECK(snap_segments(100) == 24);
    CHECK(snap_segments(24) == 24);
    CHECK(snap_segments(11) == 6);
    CHECK(snap_segments(5) == 4);
    CHECK(snap_segments(3) == 3);
    CHECK(snap_segments(2) == 2);
    CHECK(snap_segments(1) == 12);
    CHECK(snap_segments(-5) == 12);
}

TEST_CASE("write_config keeps unknown keys, drops the legacy object, never writes Oculus") {
    json root = json::parse(R"({"DebugOptions": {"DevDebugOptions": true}, "Other": 1,
        "Settings": {"Custom": "x", "Rendering": {"Extra": 2}}})");
    Settings s;
    s.vr_runtime                 = VRRuntime::Oculus;
    s.rendering.mirror_view_type = MirrorViewType::BothEyes;
    write_config(root, s);
    CHECK_FALSE(root.contains("DebugOptions"));
    CHECK(root["Other"] == 1);
    CHECK(root["Settings"]["Custom"] == "x");
    CHECK(root["Settings"]["Rendering"]["Extra"] == 2);
    CHECK(root["Settings"]["VRRuntime"] == "OpenXR");
    CHECK(root["Settings"]["Rendering"]["MirrorViewType"] == "BothEyes");
    CHECK(root["Settings"]["Rendering"]["StereoAntiAliasing"] == "Auto");
    CHECK(root["Settings"]["Input"]["SnapRotationSegments"] == 12);
    CHECK(root["Settings"]["DebugOptions"] == false);
    CHECK(root["Settings"]["SkipStartupIntro"] == false);

    // Every row is written, and reading it back gives the same settings.
    Settings back = read_config(root);
    CHECK(back.rendering.mirror_view_type == MirrorViewType::BothEyes);
    CHECK(back.vr_runtime == VRRuntime::OpenXR);

    json not_object = json::array();
    write_config(not_object, Settings{});
    CHECK(not_object.is_object());
}

TEST_CASE("describe names each setting by its key path") {
    const std::string d = describe(Settings{});
    CHECK(d.front() == '{');
    CHECK(d.find(R"("VRRuntime":"OpenVR")") != std::string::npos);
    CHECK(d.find(R"("Rendering.PixelScale":1.0)") != std::string::npos);
    CHECK(d.find(R"("Input.SnapRotationSegments":12)") != std::string::npos);
    CHECK(d.find(R"("DebugOptions":false)") != std::string::npos);
    CHECK(d.find(R"("DiscordRichPresence":true)") != std::string::npos);
    CHECK(json::parse(d).size() == settings_table().size());
}

TEST_CASE("the settings table: commands and their rules") {
    // 15 of v1 and Discord, 39 of the v2 pages, 8 Graphics, 13 Interaction and
    // Hud, and the 3 file-only Graphics keys of spec 24 r11
    CHECK(settings_table().size() == 78);
    const SettingRow* row = find_command("mvr_pixelscale");
    REQUIRE(row != nullptr);
    CHECK(row->rule == CommandRule::PixelScale);
    CHECK(row->path == "Rendering.PixelScale");
    CHECK(find_command("mvr_vrruntime")->effect == CommandEffect::QuitGame);
    CHECK(find_command("mvr_clipblinding")->effect == CommandEffect::ApplyBlinders);
    CHECK(find_command("mvr_lensflares")->effect == CommandEffect::ApplyPostFx);
    CHECK(find_command("mvr_chromaticaberration")->effect == CommandEffect::ApplyPostFx);
    CHECK(find_command("mvr_filmgrain")->effect == CommandEffect::ApplyPostFx);
    CHECK(find_command("mvr_enginesettingsoverride")->effect == CommandEffect::None);
    CHECK(find_command("mvr_nothing") == nullptr);
    CHECK(find_command("") == nullptr); // the AA row has no command
}

// Spec 22 §3.3, 21 §15.3, 23 §8, 24 §10: every v2 key has a command
// beginning with mvr_ and a push to the options page; no command is a v1
// name or another's.
TEST_CASE("the settings table: every v2 key has its own command and push") {
    const std::set<std::string_view> v1{
        "mvr_vrruntime",     "mvr_mirrorview",   "mvr_mirrorviewsym",        "mvr_pixelscale",
        "mvr_clipblinding",  "mvr_snaprotation", "mvr_snaprotationsegments", "mvr_inputrelativewalking",
        "mvr_inputstrafing", "mvr_togglegrips",  "mvr_togglecrouch",         "mvr_debug",
        "mvr_skipintro"};
    std::set<std::string_view> commands;
    std::set<std::string_view> pushes;
    int v2_rows = 0;
    for (const SettingRow& row : settings_table()) {
        // Interaction.FastAnimations is reserved: file only (spec 23 §4.6).
        // Graphics items 15 to 17 are not shown yet (spec 24 §10 r11): file
        // only.
        const bool hidden_graphics = row.path == "Graphics.ConstantSmokeLighting" ||
                                     row.path == "Graphics.ConstantSmokeBrightness" ||
                                     row.path == "Graphics.FullShadowDetail";
        const bool v2              = row.section == Section::Comfort || row.section == Section::Controls ||
                                     row.section == Section::Hands || row.section == Section::HandsHaptics ||
                                     row.section == Section::Body ||
                                     (row.section == Section::Graphics && !hidden_graphics) ||
                                     ((row.section == Section::Interaction || row.section == Section::Hud) &&
                                      key(row) != "FastAnimations");
        if (!row.command.empty()) CHECK(commands.insert(row.command).second);
        if (!v2) {
            CHECK(row.push.empty());
            continue;
        }
        ++v2_rows;
        CHECK(row.command.starts_with("mvr_"));
        CHECK_FALSE(v1.contains(row.command));
        CHECK(row.rule != CommandRule::None);
        CHECK(row.push.starts_with("setMother"));
        CHECK(pushes.insert(row.push).second);
    }
    CHECK(v2_rows == 59);
    CHECK(find_command("mvr_streamingtextureheap")->rule == CommandRule::Integer);
    CHECK(find_command("mvr_streamingmodelheap")->path == "Graphics.StreamingModelHeapMB");
    CHECK(find_command("mvr_smoothturnspeed")->rule == CommandRule::Number);
    CHECK(find_command("mvr_snapturnrepeat")->rule == CommandRule::Integer);
    CHECK(find_command("mvr_playmode")->rule == CommandRule::Choice);
    CHECK(find_command("mvr_hands")->path == "Hands.Enabled");
    CHECK(find_command("mvr_haptics")->path == "Hands.Haptics.Enabled");
}

TEST_CASE("enum names round trip") {
    CHECK(to_string(VRRuntime::None) == "None");
    CHECK(to_string(VRRuntime::Oculus) == "Oculus");
    CHECK(to_string(MirrorViewType::LeftEye) == "LeftEye");
    CHECK(to_string(StereoAA::Off) == "Off");
    CHECK(parse_enum<VRRuntime>("OpenVR") == VRRuntime::OpenVR);
    CHECK_FALSE(parse_enum<VRRuntime>("openvr").has_value());
    CHECK(parse_enum<MirrorViewType>("BothEyes") == MirrorViewType::BothEyes);
    CHECK(parse_enum<StereoAA>("Auto") == StereoAA::Auto);
    CHECK(parse_enum<VRRuntime>("Disabled") == VRRuntime::None);
    CHECK(parse_enum<BodyVisible>("None") == BodyVisible::None);
    CHECK(parse_enum<HudPlacement>("Follow") == HudPlacement::Follow);
    CHECK_FALSE(parse_enum<CrosshairMode>("").has_value());
    CHECK(to_string(BodyVisible::HandsOnly) == "HandsOnly");
    CHECK(to_string(CameraTakeovers::Reduced) == "Reduced");
    // A value outside the enum (an integer cast from the game) has a name.
    CHECK(to_string(static_cast<VRRuntime>(7)) == "OpenVR");
    CHECK(to_string(static_cast<MirrorViewType>(-1)) == "RightEye");
    CHECK(to_string(static_cast<PlayMode>(2)) == "Seated");
    CHECK(to_string(static_cast<HudPlacement>(5)) == "HeadLocked");
    CHECK(kLast<VRRuntime> == VRRuntime::OpenXR);
    CHECK(kLast<BodyVisible> == BodyVisible::None);
    CHECK(kLast<CrosshairMode> == CrosshairMode::Auto);
}

const std::filesystem::path kDir  = L"C:\\game";
const std::filesystem::path kFile = kDir / kSettingsFileName;

TEST_CASE("settings store: first launch, a byte-order mark, an unusable file") {
    MemoryFileStore files;
    RecordingLog log;
    SettingsStore store(files, log);
    CHECK(store.initialize(kDir)); // absent: the caller writes the template
    CHECK(store.load_source() == "defaults, first launch");

    files.files[kFile] =
        "\xEF\xBB\xBF"
        R"({"Settings": {"VRRuntime": "OpenXR"}})";
    SettingsStore bom(files, log);
    CHECK_FALSE(bom.initialize(kDir));
    CHECK(bom.current().vr_runtime == VRRuntime::OpenXR);
    CHECK(bom.load_source() == "file");

    files.files[kFile] = "{ not json";
    SettingsStore broken(files, log);
    CHECK_FALSE(broken.initialize(kDir)); // there, but unusable: kept until a change
    CHECK(broken.load_source() == "defaults, file unusable");
    CHECK(broken.current().vr_runtime == VRRuntime::OpenVR);
}

TEST_CASE("settings store: save keeps unknown keys and writes four-space JSON") {
    MemoryFileStore files;
    RecordingLog log;
    files.files[kFile] = R"({"Mine": true, "Settings": {"VRRuntime": "Oculus"}})";
    SettingsStore store(files, log);
    store.initialize(kDir);
    CHECK(store.current().vr_runtime == VRRuntime::OpenXR); // sanitized
    store.current().rendering.pixel_scale = 2.0f;
    store.save_current();
    CHECK(files.writes == 1);
    const std::string text = files.files[kFile];
    CHECK(text.find("\n    \"Mine\": true") != std::string::npos);
    const json back = json::parse(text);
    CHECK(back["Settings"]["Rendering"]["PixelScale"] == 2.0);
    CHECK(back["Settings"]["VRRuntime"] == "OpenXR");
    CHECK(log.contains("config: settings saved to"));
}

TEST_CASE("-vrforce* switches: exact tokens, any case, the last wins") {
    CHECK_FALSE(forced_runtime_in(L"AI.exe").has_value());
    CHECK(forced_runtime_in(L"AI.exe -vrforceopenvr") == VRRuntime::OpenVR);
    CHECK(forced_runtime_in(L"AI.exe -vrforceopenvr -VRFORCEOCULUS") == VRRuntime::OpenXR);
    CHECK(forced_runtime_in(L"AI.exe -vrforceopenxr -vrforcenone") == VRRuntime::None);
    CHECK(forced_runtime_in(L"AI.exe \"-vrforceopenvr\"") == VRRuntime::OpenVR);
    CHECK_FALSE(forced_runtime_in(L"AI.exe -vrforceopenvrx").has_value());
    CHECK_FALSE(forced_runtime_in(L"\"C:\\Games\\-vrforcenone\\AI.exe\"").has_value());
}

TEST_CASE("-vrscale: the next argument, within range, the last wins") {
    using Args                = std::vector<std::wstring>;
    const auto world_scale_in = [](const Args& args) {
        return world_scale_switch_in(args).value_or(kWorldScaleDefault);
    };
    CHECK(world_scale_in(Args{L"AI.exe"}) == kWorldScaleDefault);
    CHECK(world_scale_in(Args{L"AI.exe", L"-vrscale", L"1.2"}) == 1.2f);
    CHECK(world_scale_in(Args{L"AI.exe", L"-VRScale", L"0.5"}) == 0.5f);
    CHECK(world_scale_in(Args{L"AI.exe", L"-vrscale", L"2.0"}) == kWorldScaleDefault);
    CHECK(world_scale_in(Args{L"AI.exe", L"-vrscale", L"abc"}) == kWorldScaleDefault);
    CHECK(world_scale_in(Args{L"AI.exe", L"-vrscale"}) == kWorldScaleDefault);
    CHECK(world_scale_in(Args{L"AI.exe", L"-vrscale", L"1.2", L"-vrscale", L"0.8"}) == 0.8f);
    CHECK(world_scale_in(Args{L"AI.exe", L"-vrscale", L"1.2", L"-vrscale", L"9"}) == kWorldScaleDefault);
    CHECK(world_scale_in(Args{L"-vrscale", L"1.2"}) == kWorldScaleDefault); // args[0] is the program
}

} // namespace
