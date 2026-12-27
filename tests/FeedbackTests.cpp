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
#include "mealkit/feedback/Feedback.h"
#include "mealkit/render/DrawList.h"
#include "mealkit/render/Renderer.h"
#endif
#include "mealkit/platform/Input.h"
#include "mealkit/platform/Pack.h"
#include "mealkit/platform/Paths.h"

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
    if (std::getenv("MEALKIT_RECORD_PARTICLES")) {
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
#endif

} // namespace
