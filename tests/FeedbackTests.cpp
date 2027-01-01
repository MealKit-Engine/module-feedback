// Unit tests of the feedback module, built into the engine's mealkit_tests (engine repo builds only; docs/ENGINE_MODULES.md "Tests").
//   mealkit_tests --only feedback
#include <limits>
#include <atomic>

#include "mealkit/core/SystemRegistry.h"
#include "mealkit/core/Composition.h"
#include "mealkit/core/DetMath.h"
#include "mealkit/core/Hash.h"
#include "mealkit/core/Log.h"
#include "mealkit/core/Memory.h"
#include "mealkit/core/Random.h"
#if MEALKIT_TEST_FRONT // front end (bug reports, audio): not in the Linux/macOS headless build
#include "mealkit/platform/ProcessPool.h"
#include <chrono>
#include <thread>
#endif
#include "mealkit/core/Zip.h"
#include "mealkit/jobs/Jobs.h"
#include "mealkit/core/Clock.h"
#include "mealkit/platform/Socket.h"
#include "mealkit/core/Reflect.h"
#include "mealkit/core/TextFormat.h"
#if MEALKIT_TEST_FRONT // front end (bug reports, audio): not in the Linux/macOS headless build
#include "mealkit/audio/Audio.h"
#include "mealkit/feedback/Feedback.h"
#include "mealkit/render/DrawList.h"
#include "mealkit/render/Renderer.h"
#endif
#include "mealkit/platform/Input.h"
#include "mealkit/platform/Pack.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/platform/System.h"

#include "TestRegistry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace mealkit;

namespace {

#if MEALKIT_TEST_UI

// Flipbook clips: frame from view time (looping wraps, non-looping holds the last frame, negative time shows the first), the cell
// follows firstCell, and a sprite object names its clip in the `clip` field
MEALKIT_ENUM(FbTestKind, u8, Bump, Other);
MEALKIT_STRUCT(FbTestEvent) {
    MEALKIT_FIELD(FbTestKind, kind, FbTestKind::Bump, "kind");
    MEALKIT_FIELD(u32, id, 0, "id");
};

#if MEALKIT_TEST_FRONT
// `globalParam`: the field's value becomes a global sound parameter, which the curves of a bus go by. Read from what the mixer mixes
MEALKIT_STRUCT(FbHealthEvent) {
    MEALKIT_FIELD(FbTestKind, kind, FbTestKind::Bump, "kind");
    MEALKIT_FIELD(u32, player, 0, "player");
    MEALKIT_FIELD(f32, strength, 0.0f, "strength");
};

TEST_CASE(feedback, global_param) {
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_global_param";
    createDirectories(dir + "/assets/sounds");
    std::string wav; // a square wave: mono, 16 bit, 48 kHz
    const auto put = [&](u32 v, int bytes) {
        for (int i = 0; i < bytes; ++i) wav += static_cast<char>((v >> (8 * i)) & 0xFF);
    };
    constexpr u32 kFrames = 48000;
    wav += "RIFF";
    put(36 + kFrames * 2, 4);
    wav += "WAVEfmt ";
    put(16, 4), put(1, 2), put(1, 2), put(48000, 4), put(96000, 4), put(2, 2), put(16, 2);
    wav += "data";
    put(kFrames * 2, 4);
    for (u32 i = 0; i < kFrames; ++i) put((i / 50) % 2 ? 8000 : 0xFFFFu & static_cast<u32>(-8000), 2);
    TEST_CHECK(writeTextFile(dir + "/assets/sounds/tone.wav", wav));
    TEST_CHECK(writeTextFile(dir + "/assets/sounds.events",
                             "@format audio-events 3\n\nmixbus sfx\nparameter health\nhealth.max 100\nhealth.default 100\ncurve health volume 0:0.25 100:1\n\n"
                             "event tone\nclips sounds/tone.wav\nloop true\nspatial false\n"));
    TEST_CHECK(writeTextFile(dir + "/assets/game.feedback",
                             "@format feedback 1\nreaction Bump\n  players local\n  globalParam health\n  strengthFrom strength\n"));
    setProjectRoot(dir);
    audio::Engine audio;
    audio::EngineDesc desc;
    desc.noDevice = true;
    TEST_CHECK(audio.init(desc));
    feedback::Player player(audio);
    audio.play2D("tone");
    std::vector<f32> out(480 * audio.channels());
    const auto level = [&] { // of the last 10 ms of 300
        f32 peak = 0.0f;
        for (int i = 0; i < 30; ++i) {
            audio.update(0.01);
            audio.render(out.data(), 480);
        }
        for (const f32 v : out) peak = std::max(peak, std::abs(v));
        return peak;
    };
    const f32 full = level();
    TEST_CHECK(full > 0.2f);
    FbHealthEvent hurt;
    hurt.strength = 0.0f;
    player.trigger(hurt, 0);
    TEST_CHECK(std::abs(level() - full * 0.25f) < 0.005f);
    hurt.strength = 50.0f;
    player.trigger(hurt, 0);
    TEST_CHECK(std::abs(level() - full * 0.625f) < 0.005f);
    hurt.player = 1; // another player's: this PC doesn't hear it
    hurt.strength = 0.0f;
    player.trigger(hurt, 0);
    TEST_CHECK(std::abs(level() - full * 0.625f) < 0.005f);
    audio.resetMatch(); // the match is over: the mix of the defaults again
    TEST_CHECK(std::abs(level() - full) < 0.005f);
    setProjectRoot(oldRoot);
}

#endif

TEST_CASE(feedback, listener) { // setListener hears every tick event with its kind name and player, matching row or not
    feedback::Player player;
    std::vector<std::string> heard;
    player.setListener([&heard](std::string_view kind, int who) { heard.push_back(std::string(kind) + ":" + std::to_string(who)); });
    FbTestEvent e;
    e.kind = FbTestKind::Other;
    player.trigger(e, 0);
    e.kind = FbTestKind::Bump;
    player.trigger(e, 0);
    TEST_CHECK(heard.size() == 2 && heard[0] == "Other:-1" && heard[1] == "Bump:-1"); // FbTestEvent has no "player" field
    player.setListener({});
    player.trigger(e, 0);
    TEST_CHECK(heard.size() == 2);
}

// `rumble` rows: the strongest of what runs, for the player the event names, scaled by the player's setting, over when its time is
MEALKIT_STRUCT(FbHitEvent) {
    MEALKIT_FIELD(FbTestKind, kind, FbTestKind::Bump, "kind");
    MEALKIT_FIELD(i32, player, -1, "player");
    MEALKIT_FIELD(f32, strength, 1.0f, "strength");
    MEALKIT_FIELD(i32, attacker, -1, "attacker");
};

TEST_CASE(feedback, gamepad_rumble) {
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_rumble";
    createDirectories(dir + "/assets");
    setProjectRoot(dir);
    TEST_CHECK(writeTextFile(dir + "/assets/game.feedback",
                             "@format feedback 1\nreaction Bump\n  rumble 0.8\n  rumbleSeconds 0.5\n  strengthFrom strength\n"
                             "reaction Bump.light\n  rumbleHigh 0.4\n  rumbleSeconds 2\n  rumbleFrom attacker\n"));
    feedback::Player player;
    TEST_CHECK(player.usesRumble());
    TEST_CHECK(player.rumble(0).low == 0.0f);

    FbHitEvent hit;
    hit.player = 1;
    hit.strength = 0.5f;
    hit.attacker = 2;
    player.trigger(hit, 0);
    TEST_CHECK(std::abs(player.rumble(1).low - 0.4f) < 0.001f);
    TEST_CHECK(player.rumble(1).high == 0.0f);
    TEST_CHECK(std::abs(player.rumble(2).high - 0.4f) < 0.001f); // rumbleFrom: the attacker, at the event's full strength (its row has no strengthFrom)
    TEST_CHECK(player.rumble(2).low == 0.0f);
    TEST_CHECK(player.rumble(0).low == 0.0f);
    player.update(0.25);
    TEST_CHECK(player.rumble(1).low > 0.0f);
    player.update(0.0); // time stands still (paused): the pads too
    TEST_CHECK(player.rumble(1).low == 0.0f);
    player.update(0.3); // 0.55 s: the short one is over, the long one goes on
    TEST_CHECK(player.rumble(1).low == 0.0f);
    TEST_CHECK(player.rumble(2).high > 0.0f);

    player.setRumbleScale(0.5f);
    TEST_CHECK(std::abs(player.rumble(2).high - 0.2f) < 0.001f);
    player.setRumbleScale(0.0f); // off
    TEST_CHECK(player.rumble(2).high == 0.0f);
    player.setRumbleScale(1.0f);
    player.clear();
    TEST_CHECK(player.rumble(2).high == 0.0f);

    hit.player = -1; // an event about nobody (a rule's emit without a player), and a row played by name: every pad
    hit.strength = 1.0f;
    player.trigger(hit, 0);
    TEST_CHECK(player.rumble(0).low > 0.0f);
    TEST_CHECK(player.rumble(3).low > 0.0f);
    player.clear();
    player.play("Bump", {});
    TEST_CHECK(player.rumble(3).low > 0.0f);
    setProjectRoot(oldRoot); // after the updates above: they read the table again from the project folder
}

TEST_CASE(feedback, object_squash) { // game.feedback `squash` fields: a damped spring per target id, view side only
    feedback::Player player;
    TEST_CHECK(player.objectSquash(7) == 0.0f);
    FbTestEvent hit;
    hit.id = 7;
    player.trigger(hit, 0);
    TEST_CHECK(player.objectSquash(7) == 0.0f); // the kick is a velocity: the value starts from rest
    f32 lowest = 0.0f, highest = 0.0f;
    for (int i = 0; i < 12; ++i) {
        player.update(1.0 / 60.0);
        lowest = std::min(lowest, player.objectSquash(7));
        highest = std::max(highest, player.objectSquash(7));
    }
    TEST_CHECK(lowest < -0.03f);                  // squashes first (negative kick)
    TEST_CHECK(player.objectSquash(8) == 0.0f);   // other ids are untouched
    for (int i = 0; i < 12 * 60; ++i) {
        player.update(1.0 / 60.0);
        highest = std::max(highest, player.objectSquash(7));
        TEST_CHECK(player.objectSquash(7) >= -0.6f && player.objectSquash(7) <= 0.8f);
    }
    TEST_CHECK(highest > 0.0f);                   // under-damped: it wobbles past rest
    TEST_CHECK(player.objectSquash(7) == 0.0f);   // and settles, the spring is dropped
    const Vec3 s = feedback::squashScale(-0.5f);  // volume kept: x*y*z stays 1
    TEST_CHECK(std::abs(s.x * s.y * s.z - 1.0f) < 1e-4f && s.y == 0.5f);
    player.trigger(hit, 0);
    player.setAccessibility(1.0f, 0.0f, true);    // the flash setting scales the result
    player.update(1.0 / 60.0);
    TEST_CHECK(player.objectSquash(7) == 0.0f);
}

TEST_CASE(feedback, object_glow) { // game.feedback `emissivePulse`: rises fast, fades, gone; scaled by the flash setting
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_object_glow";
    createDirectories(dir + "/assets");
    setProjectRoot(dir);
    TEST_CHECK(writeTextFile(dir + "/assets/game.feedback",
                             "@format feedback 1\nreaction Bump\n  emissivePulse 1\n  emissivePulseSeconds 1\n  targetFrom id\n"));
    feedback::Player player;
    setProjectRoot(oldRoot);
    FbTestEvent hit;
    hit.id = 7;
    player.trigger(hit, 0);
    player.update(0.15);
    const f32 peak = player.objectGlow(7);
    TEST_CHECK(peak > 0.9f && player.objectGlow(8) == 0.0f);
    player.update(0.5);
    TEST_CHECK(player.objectGlow(7) > 0.0f && player.objectGlow(7) < peak);
    player.setAccessibility(1.0f, 0.5f, true);
    TEST_CHECK(player.objectGlow(7) < peak * 0.5f);
    player.update(0.5);
    TEST_CHECK(player.objectGlow(7) == 0.0f);
}

TEST_CASE(feedback, flash_guard) { // at most three big whole-screen flashes start in any second, whatever the rows ask for
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_flash_guard";
    createDirectories(dir + "/assets");
    setProjectRoot(dir);
    TEST_CHECK(writeTextFile(dir + "/assets/game.feedback",
                             "@format feedback 1\n\nreaction Flash\n  flash 0.5\n  flashSeconds 0.04\n  shake 1\n\nreaction Small\n  flash 0.05\n  flashSeconds 0.04\n"
                             "\nreaction Kick\n  exposureKick -1\n  kickSeconds 0.04\n\nreaction Light\n  light 2\n  lightRange 5\n  lightSeconds 0.04\n"));
    const auto tint = [](const feedback::Player& p) {
        Vec3 color;
        f32 amount = 0.0f;
        p.screenTint(color, amount);
        return amount;
    };
    const auto kick = [](const feedback::Player& p) {
        f32 bloom = 0.0f, exposure = 0.0f;
        p.postKick(bloom, exposure);
        return exposure;
    };
    const auto lit = [](const feedback::Player& p) {
        std::vector<render::PointLight> lights;
        p.addLights(lights);
        return lights.size();
    };
    {
        // Ten a second for three seconds: each flash is over before the next, and no window of a second holds more than three
        feedback::Player player;
        std::vector<int> starts;
        for (int frame = 0; frame < 180; ++frame) {
            player.update(1.0 / 60.0);
            if (frame % 6 != 0) continue;
            player.play("Flash", {});
            if (tint(player) > 0.0f) starts.push_back(frame);
            TEST_CHECK(length(player.cameraShake({})) > 0.0f); // the rest of the row plays
        }
        TEST_CHECK(starts.size() == 9 && player.limitedFlashes() == 21);
        for (size_t i = 3; i < starts.size(); ++i) TEST_CHECK(starts[i] - starts[i - 3] >= 60);
    }
    {
        // One moment is one flash, kinds count together, small ones don't count and are never held back
        feedback::Player player;
        player.update(1.0 / 60.0);
        for (int i = 0; i < 5; ++i) player.play("Flash", {});
        for (int i = 0; i < 2; ++i) player.update(0.1), player.play("Kick", {});
        TEST_CHECK(player.limitedFlashes() == 0 && kick(player) < 0.0f);
        player.update(0.1);
        player.play("Kick", {});
        TEST_CHECK(player.limitedFlashes() == 1 && kick(player) == 0.0f);
        player.clear(); // stopping play doesn't reset the count
        player.play("Flash", {});
        TEST_CHECK(player.limitedFlashes() == 2 && tint(player) == 0.0f);
        player.play("Small", {});
        TEST_CHECK(player.limitedFlashes() == 2 && tint(player) > 0.0f);
    }
    {
        // A light counts when its range holds the camera. Turned down far enough, nothing is big any more
        feedback::Player player;
        player.setEffectView({0.0f, 1.0f, 0.0f});
        for (int i = 0; i < 6; ++i) {
            player.update(0.1);
            player.play("Light", {0.0f, 0.0f, 20.0f});
            TEST_CHECK(lit(player) == 1);
        }
        TEST_CHECK(player.limitedFlashes() == 0);
        for (int i = 0; i < 6; ++i) {
            player.update(0.1);
            player.play("Light", {0.0f, 0.0f, 2.0f});
            TEST_CHECK(lit(player) == (i < 3 ? 1u : 0u));
        }
        TEST_CHECK(player.limitedFlashes() == 3);
        player.setAccessibility(1.0f, 0.1f, true);
        player.update(0.1);
        player.play("Flash", {});
        TEST_CHECK(player.limitedFlashes() == 3 && tint(player) > 0.0f && tint(player) < 0.1f);
    }
    setProjectRoot(oldRoot);
}

TEST_CASE(feedback, effect_keys) { // sizeKeys and colorKeys of a .fx: MkFx tests the same numbers (tests/EffectTests.cpp overLife)
    feedback::Effect fx;
    fx.sizeStart = 0.2f;
    fx.sizeEnd = 0.0f;
    fx.colorStart = Color::rgb(0, 0, 0);
    fx.colorEnd = Color::rgb(200, 100, 0, 0);
    std::vector<feedback::SizeKey> sizes;
    std::vector<feedback::ColorKey> colors;
    TEST_CHECK(feedback::parseSizeKeys("", sizes) && sizes.empty() && feedback::parseColorKeys("", colors) && colors.empty());
    TEST_CHECK(std::abs(feedback::sizeOverLife(fx, sizes, 0.5f) - 0.1f) < 1e-6f); // no keys: straight, as before the fields
    TEST_CHECK(feedback::colorOverLife(fx, colors, 0.5f).value == Color::rgb(100, 50, 0, 128).value);
    TEST_CHECK(feedback::parseSizeKeys("0.25 1 0.5 0.6", sizes) && sizes.size() == 2);
    TEST_CHECK(feedback::sizeOverLife(fx, sizes, 0.0f) == 0.2f && feedback::sizeOverLife(fx, sizes, 0.25f) == 1.0f && feedback::sizeOverLife(fx, sizes, 1.0f) == 0.0f);
    TEST_CHECK(std::abs(feedback::sizeOverLife(fx, sizes, 0.375f) - 0.8f) < 1e-6f && std::abs(feedback::sizeOverLife(fx, sizes, 0.75f) - 0.3f) < 1e-6f);
    TEST_CHECK(feedback::parseColorKeys("0.5 #FFFFFF", colors) && colors.size() == 1);
    TEST_CHECK(feedback::colorOverLife(fx, colors, 0.5f).value == Color::rgb(255, 255, 255).value);
    TEST_CHECK(feedback::colorOverLife(fx, colors, 1.0f).value == fx.colorEnd.value);
    for (const char* bad : {"0.5", "0 1", "1 1", "0.5 1 0.4 1", "0.5 x", "0.5 1 0.5 2"}) TEST_CHECK(!feedback::parseSizeKeys(bad, sizes) && sizes.empty());
    TEST_CHECK(!feedback::parseColorKeys("0.5 red", colors) && colors.empty());
}

// particles.golden: numbers within 1e-4 (of their size above 1), color channels within 1, every other word the same. Returns the first line that differs
bool sameWord(const std::string& a, const std::string& b) {
    if (a == b) return true;
    if (a.empty() || b.empty()) return false;
    if (a[0] == '#' && b[0] == '#' && a.size() == b.size()) {
        const unsigned long x = std::strtoul(a.c_str() + 1, nullptr, 16), y = std::strtoul(b.c_str() + 1, nullptr, 16);
        for (int shift = 0; shift < 32; shift += 8)
            if (std::abs(static_cast<int>((x >> shift) & 0xFF) - static_cast<int>((y >> shift) & 0xFF)) > 1) return false;
        return true;
    }
    char* endA = nullptr;
    char* endB = nullptr;
    const float x = std::strtof(a.c_str(), &endA), y = std::strtof(b.c_str(), &endB);
    return !*endA && !*endB && std::fabs(x - y) <= 1e-4f * std::max(1.0f, std::fabs(y));
}

std::string firstDifference(const std::string& got, const std::string& expected) {
    std::istringstream a(got), b(expected);
    std::string lineA, lineB;
    for (int number = 1;; ++number) {
        const bool moreA = static_cast<bool>(std::getline(a, lineA)), moreB = static_cast<bool>(std::getline(b, lineB));
        if (!moreA && !moreB) return {};
        std::istringstream wordsA(moreA ? lineA : ""), wordsB(moreB ? lineB : "");
        std::string wordA, wordB;
        for (;;) {
            const bool oneA = static_cast<bool>(wordsA >> wordA), oneB = static_cast<bool>(wordsB >> wordB);
            if (!oneA && !oneB) break;
            if (oneA != oneB || !sameWord(wordA, wordB)) return "line " + std::to_string(number) + ": got '" + lineA + "', expected '" + lineB + "'";
        }
    }
}

// Plays the file's cases and writes it again with what this copy of the update gives
std::string playGolden(const std::string& text) {
    std::istringstream in(text);
    std::string out, line;
    std::unique_ptr<feedback::Player> player;
    std::string name, fx;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream words(line);
        std::string word;
        words >> word;
        if (word == "default" || word == "particles" || word == "p") continue; // recorded lines are made again
        out += line + "\n";
        if (word == "defaults") {
            const feedback::Effect effect;
            reflect::TextFields fields;
            reflect::toText(reflect::typeOf<feedback::Effect>(), &effect, fields);
            for (const auto& f : fields) out += "default " + f.first + (f.second.empty() ? "" : " " + f.second) + "\n";
        } else if (word == "case") {
            words >> name;
            fx = "@format effect 1\n";
            player = std::make_unique<feedback::Player>(); // the random numbers start again
        } else if (word == "fx") {
            fx += line.substr(3) + "\n";
            writeTextFile(projectRoot() + "/assets/effects/" + name + ".fx", fx); // read at the first spawn
        } else if (word == "spawn") {
            Vec3 at;
            float strength = 0.0f;
            words >> at.x >> at.y >> at.z >> strength;
            player->playEffect(name, at, strength);
        } else if (word == "step") {
            float seconds = 0.0f;
            int times = 0;
            words >> seconds >> times;
            for (int i = 0; i < times; ++i) player->update(seconds);
            render::DrawList list;
            player->addParticles(list);
            out += "particles " + std::to_string(list.particles().size()) + "\n";
            for (size_t i = 0; i < list.particles().size() && i < 12; ++i) {
                const render::Particle& d = list.particles()[i];
                char p[200];
                std::snprintf(p, sizeof(p), "p %.7g %.7g %.7g %.7g %.7g #%02X%02X%02X%02X %.7g %d\n", d.position.x, d.position.y, d.position.z, d.size, d.rotation, d.color & 0xFF,
                              (d.color >> 8) & 0xFF, (d.color >> 16) & 0xFF, d.color >> 24, d.softness, (d.flags & render::kParticleAdditive) ? 1 : 0);
                out += p;
            }
        }
    }
    return out;
}

TEST_CASE(feedback, particles_golden) { // MkFx's copy of the particle update gives the same (its tests/EffectTests.cpp, the same file)
    const std::string path = std::string(MEALKIT_ENGINE_DIR) + "/modules/feedback/tests/data/particles.golden";
    std::string expected;
    TEST_CHECK(readTextFile(path, expected) && !expected.empty());
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_feedback";
    createDirectories(dir + "/assets/effects");
    setProjectRoot(dir);
    const std::string got = playGolden(expected);
    setProjectRoot(oldRoot);
    if (!environmentVariable("MEALKIT_RECORD_PARTICLES").empty()) {
        TEST_CHECK(writeTextFile(path, got));
        return;
    }
    const std::string different = firstDifference(got, expected);
    if (!different.empty()) std::printf("  particles.golden %s\n", different.c_str());
    TEST_CHECK(different.empty());
}

TEST_CASE(feedback, effect_format2) { // several emitters, a delay, blending per emitter; the file read again while the game runs
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_feedback";
    createDirectories(dir + "/assets/effects");
    setProjectRoot(dir);
    const std::string path = dir + "/assets/effects/two.fx";
    TEST_CHECK(writeTextFile(path, "@format effect 2\nparam power 2\n\nemitter smoke\n  count 3 * power\n  delay 0.1\n  lifetime 5\n  blend alpha\n  softDepth 0.5\n\nemitter sparks\n  count 4\n  lifetime 5\n"));
    feedback::Player player;
    player.playEffect("two", {1.0f, 2.0f, 3.0f});
    TEST_CHECK(player.particleCount() == 4); // the smoke waits
    for (int i = 0; i < 12; ++i) player.update(1.0 / 60.0);
    TEST_CHECK(player.particleCount() == 10);
    render::DrawList list;
    player.addParticles(list);
    size_t glowing = 0;
    for (const render::Particle& p : list.particles()) glowing += (p.flags & render::kParticleAdditive) != 0;
    TEST_CHECK(list.particles().size() == 10 && glowing == 4);
    TEST_CHECK(!(list.particles()[0].flags & render::kParticleAdditive) && (list.particles()[0].flags & ~render::kParticleAdditive) == render::particleSoftFlags(0.5f)); // in the file's order
    player.clear();
    player.playEffect("missing", {});
    TEST_CHECK(player.particleCount() == 0);
    setProjectRoot(oldRoot);
}

TEST_CASE(feedback, effect_handles) { // an effect the view holds: moved, changed, stopped; what it meets; what doesn't fit
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_feedback";
    createDirectories(dir + "/assets/effects");
    setProjectRoot(dir);
    const std::string name = "held", path = dir + "/assets/effects/held.fx";
    TEST_CHECK(writeTextFile(path, "@format effect 2\nparam power 1\n\nemitter a\n  count 0\n  rate 20 * power\n  loop yes\n  lifetime 1\n  lifetimeRandom 0\n  speed 0\n  gravity 0\n  drag 0\n  radius 0\n"));
    feedback::Player player;
    const feedback::EffectHandle torch = player.startEffect(name, {0.0f, 0.0f, 0.0f});
    TEST_CHECK(torch && player.effectAlive(torch) && !player.effectAlive({}));
    for (int i = 0; i < 10; ++i) {
        player.moveEffect(torch, {static_cast<f32>(i + 1), 0.0f, 0.0f});
        player.update(0.05);
    }
    TEST_CHECK(player.particleCount() == 10);
    render::DrawList list;
    player.addParticles(list);
    TEST_CHECK(list.particles().size() == 10 && std::abs(list.particles()[9].position.x - 10.0f) < 1e-3f);
    list.clear();
    player.addParticles(list, [](Vec3, f32) { return false; });
    TEST_CHECK(list.particles().empty());
    TEST_CHECK(player.setEffectParam(torch, "power", 0.0f) && !player.setEffectParam(torch, "nothing", 1.0f) && !player.setEffectParam(torch, "power", Color::rgb(1, 2, 3)));
    for (int i = 0; i < 10; ++i) player.update(0.05);
    TEST_CHECK(player.particleCount() <= 10 && player.effectAlive(torch));
    player.stopEffect(torch);
    for (int i = 0; i < 22; ++i) player.update(0.05);
    TEST_CHECK(!player.effectAlive(torch) && player.particleCount() == 0 && player.droppedParticles() == 0);
    player.playEffect(name, {}); // not held: one round, no endless leftovers
    for (int i = 0; i < 45; ++i) player.update(0.05);
    TEST_CHECK(player.particleCount() == 0);

    // The world's surfaces, and more than fits
    TEST_CHECK(writeTextFile(path, "@format effect 2\nemitter a\n  count 16000\n  lifetime 5\n  collide world\n  direction 0 -1 0\n  spread 0\n  radius 0\n  speed 5\n"));
    feedback::Player other;
    int rays = 0;
    other.setEffectWorld([&](Vec3 from, Vec3 to, Vec3& position, Vec3& normal) {
        ++rays;
        if (from.y < 0.0f || to.y >= 0.0f) return false;
        position = {to.x, 0.0f, to.z};
        normal = {0.0f, 1.0f, 0.0f};
        return true;
    });
    other.playEffect(name, {0.0f, 1.0f, 0.0f});
    other.playEffect(name, {0.0f, 1.0f, 0.0f});
    TEST_CHECK(other.droppedParticles() == 32000u - render::kMaxParticlesPerFrame);
    for (int i = 0; i < 40; ++i) other.update(0.02);
    list.clear();
    other.addParticles(list);
    TEST_CHECK(rays > 0 && !list.particles().empty());
    for (const render::Particle& p : list.particles()) TEST_CHECK(p.position.y >= 0.0f);
    setProjectRoot(oldRoot);
}

TEST_CASE(feedback, effect_preview_and_base) { // a tool's unsaved text for a while; an effect that starts from another follows it
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_feedback";
    createDirectories(dir + "/assets/effects/fire");
    setProjectRoot(dir);
    TEST_CHECK(writeTextFile(dir + "/assets/effects/plain.fx", "@format effect 2\nemitter a\n  count 3\n  lifetime 0.1\n"));
    TEST_CHECK(writeTextFile(dir + "/assets/effects/fire/more.fx", "@format effect 2\nbase plain\nemitter b\n  count 10\n  lifetime 0.1\n"));
    feedback::Player player;
    const auto born = [&](const char* name) {
        player.clear();
        player.playEffect(name, {});
        return player.particleCount();
    };
    std::string error;
    TEST_CHECK(born("plain") == 3 && born("fire/more") == 13);
    TEST_CHECK(player.previewEffect("plain", "@format effect 2\nemitter a\n  count 7\n", error) && born("plain") == 7);
    TEST_CHECK(player.previewEffect("fire/more", "@format effect 2\nbase plain\n", error) && born("fire/more") == 3); // the base as it is on disk
    TEST_CHECK(player.previewEffect("plain", "", error) && born("plain") == 3);
    TEST_CHECK(!player.previewEffect("plain", "@format feedback 1\n", error) && !error.empty() && !player.previewEffect("../x", "", error));
    for (int i = 0; i < 52; ++i) player.update(0.1); // the tool is gone
    TEST_CHECK(born("fire/more") == 13);
    setProjectRoot(oldRoot);
}

TEST_CASE(feedback, effect_looks) { // pictures, ribbons, models, distortion and light reach the renderer, in one order; plain effects stay as cheap as they were
    const std::string oldRoot = projectRoot();
    const std::string dir = executableDirectory() + "/test_feedback";
    createDirectories(dir + "/assets/effects");
    setProjectRoot(dir);
    TEST_CHECK(writeTextFile(dir + "/assets/effects/looks.fx",
                             "@format effect 2\n\nemitter plain\n  count 2\n  lifetime 5\n\nemitter picture\n  count 3\n  lifetime 5\n  texture fx/a.png\n  blend multiply\n  shader rings\n"
                             "\nemitter rock\n  count 4\n  lifetime 5\n  draw mesh\n  model rock.glb\n  size 0.5\n\nemitter heat\n  count 1\n  lifetime 5\n  draw distortion\n  size 2\n  color #FFFFFF\n"
                             "\nemitter glow\n  count 40\n  lifetime 5\n  light 3\n  lightRange 7\n\nemitter many\n  gpu yes\n  count 5\n  lifetime 5\n"));
    feedback::Player player;
    std::vector<std::string> pictures;
    player.setDecalTextures([&](const std::string& image) {
        pictures.push_back(image);
        return 77u;
    });
    u32 models = 0;
    player.setEffectModels([&](render::DrawList&, const std::string& file, Vec3, Quat, f32 size, Color) { models += file == "rock.glb" && std::abs(size - 0.5f) < 1e-5f; });
    player.playEffect("looks", {});
    player.update(1.0 / 60.0);
    render::DrawList list;
    player.addParticles(list);
    TEST_CHECK(list.particles().empty() && list.particleLooks().size() == 2 + 3 + 40 + 5 && list.gpuParticles().empty()); // no renderer: moved here
    TEST_CHECK(list.particleLooks()[1].texture == ~0u && list.particleLooks()[2].texture == 77u && (list.particleLooks()[2].flags & render::kLookMultiply));
    TEST_CHECK(pictures.size() == 1 && models == 4 && list.distortions().size() == 1 && std::abs(list.distortions()[0].radius - 1.0f) < 1e-5f);
    std::vector<render::PointLight> lights;
    player.addLights(lights);
    TEST_CHECK(lights.size() == feedback::Player::kMaxParticleLights && lights[0].range == 7.0f);
    setProjectRoot(oldRoot);
}
#endif

} // namespace
