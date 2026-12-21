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
#endif
#include "mealkit/platform/Input.h"
#include "mealkit/platform/Pack.h"
#include "mealkit/platform/Paths.h"

#include "TestRegistry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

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
#endif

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

} // namespace
