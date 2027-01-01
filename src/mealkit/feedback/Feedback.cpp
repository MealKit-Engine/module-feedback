#include "mealkit/feedback/Feedback.h"

#if MEALKIT_HAS_AUDIO
#include "mealkit/audio/Audio.h"
#endif
#include "mealkit/core/Log.h"
#include "mealkit/core/Random.h"
#include "mealkit/core/TextFormat.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/render/DrawList.h"
#include "mealkit/render/Renderer.h"

#include "mkfx/Render.h"
#include "mkfx/Sim.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <utility>

namespace mealkit::feedback {
namespace {

constexpr f64 kTableCheckSeconds = 0.25;
constexpr f32 kTwoPi = 6.28318531f;

// Photosensitivity guard (WCAG 2.3.1 "three flashes or below threshold"): at most this many big whole-screen flashes start in any window of this length.
// Smaller changes than these are not a flash there (about 10 % of the brightness)
constexpr u32 kMaxFlashes = Player::kMaxFlashesPerSecond;
constexpr f64 kFlashWindow = 1.0;
constexpr f32 kBigTint = 0.1f;      // const-ok: share of the picture blended away
constexpr f32 kBigExposure = 0.14f; // const-ok: EV, a tenth brighter (or darker)
constexpr f32 kBigBloom = 0.1f;     // const-ok: bloom intensity added
constexpr f32 kBigLight = 0.1f;     // const-ok: luminance of an event light that reaches the camera

struct Shake {
    f64 start = 0.0;
    f32 seconds = 0.0f;
    f32 amplitude = 0.0f;
    f32 frequency = 0.0f;
    f32 range = 0.0f; // 0 = anywhere
    bool positioned = false;
    Vec3 position;
    f32 phase = 0.0f; // different shape per shake
};

struct Flash {
    f64 start = 0.0;
    f32 seconds = 0.0f;
    f32 amount = 0.0f;
    Vec3 color; // linear
};

struct Motors {
    f64 start = 0.0;
    f32 seconds = 0.0f;
    f32 low = 0.0f, high = 0.0f;
    i32 player = -1; // -1: every pad on this PC
};
constexpr size_t kMaxRumbles = 64; // const-ok: more than this running at once is one long rumble anyway

struct EventLight {
    f64 start = 0.0;
    f32 seconds = 0.0f;
    f32 range = 0.0f;
    Vec3 position;
    Vec3 color; // linear × intensity
};
constexpr size_t kMaxEventLights = 32; // the oldest goes first

struct DecalMark {
    f64 start = 0.0;
    f32 seconds = 0.0f, fadeSeconds = 0.0f;
    Vec3 position;
    f32 turn = 0.0f; // radians around the vertical
    f32 size = 1.0f, reach = 0.5f;
    u32 color = 0xFFFFFFFF; // sRGB RGBA8, straight alpha
    std::string image;
};
struct ShockMark {
    f64 start = 0.0;
    f32 seconds = 0.0f, radius = 6.0f, strength = 0.03f, width = 0.35f;
    Vec3 position;
};
constexpr size_t kMaxShockwaves = 8; // the oldest goes first (the renderer takes up to render::kMaxDistortionsPerFrame)
constexpr size_t kMaxDecals = 128; // the oldest goes first (the renderer takes up to render::kMaxDecalsPerFrame)

struct PostKick {
    f64 start = 0.0;
    f32 seconds = 0.0f;
    f32 bloom = 0.0f, exposure = 0.0f;
};

constexpr f32 kGlowRise = 0.15f; // share of an object glow pulse spent lighting up

struct ObjectFlash {
    f64 start = 0.0;
    f32 seconds = 0.0f;
    f32 amount = 0.0f;
    u32 id = 0;
};

// Damped spring per object id (same integration as FuseTag's view/Juice Spring: semi-implicit Euler on view time)
struct ObjectSquash {
    u32 id = 0;
    f32 value = 0.0f, velocity = 0.0f;
    f32 frequency = 5.0f, damping = 0.3f;
};
constexpr f32 kMaxSquashVelocity = 8.0f; // const-ok: about the biggest single kick, repeated kicks don't pile up
constexpr f32 kMaxSquash = 0.8f;         // const-ok: stretch limit; the low limit is in squashScale
constexpr f32 kMinSquash = -0.6f;        // const-ok: squash limit
constexpr f32 kSquashRest = 0.002f;      // const-ok: spring is dropped below this value and speed

// One .fx file, read once and again when it changes. Its emitters are effect `index` of Impl::particles (mkfx: the format and the update)
struct LoadedEffect {
    std::string name, path;
    unsigned long long time = 0;
    u32 index = 0;
    std::vector<std::pair<std::string, unsigned long long>> bases; // files it starts from (`base`) and their times
    f64 previewUntil = 0.0; // a tool shows its unsaved text until then (0: no)
};

mkfx::Vec3 toFx(Vec3 v) { return {v.x, v.y, v.z}; }
mkfx::Quat toFx(Quat q) { return {q.x, q.y, q.z, q.w}; }
Vec3 fromFx(mkfx::Vec3 v) { return {v.x, v.y, v.z}; }
Quat fromFx(mkfx::Quat q) { return {q.x, q.y, q.z, q.w}; }
mkfx::Handle toFx(EffectHandle h) { return {h.index, h.id}; }
constexpr f64 kDropReportSeconds = 5.0;

u32 mixColor(Color a, Color b, f32 t) {
    auto ch = [&](u32 shift) {
        const f32 x = static_cast<f32>((a.value >> shift) & 0xFF), y = static_cast<f32>((b.value >> shift) & 0xFF);
        return static_cast<u32>(x + (y - x) * t + 0.5f) << shift;
    };
    return ch(0) | ch(8) | ch(16) | ch(24);
}

Vec3 linearColor(Color c) {
    auto ch = [](u32 v) {
        const f32 s = static_cast<f32>(v & 0xFF) / 255.0f;
        return s * s; // gamma 2.0 approximation, same as the shader
    };
    return {ch(c.value), ch(c.value >> 8), ch(c.value >> 16)};
}

// Read an event value's field (path)
bool readFloat(reflect::View event, const std::string& path, f32& out) {
    const reflect::ValueInfo* v = nullptr;
    void* data = nullptr;
    if (path.empty() || !reflect::resolvePath(*event.type, const_cast<void*>(event.data), path, v, data)) return false;
    switch (v->kind) {
    case reflect::Kind::Float: out = *static_cast<const f32*>(data); return true;
    case reflect::Kind::Int:
    case reflect::Kind::UInt: {
        i64 x = 0;
        std::memcpy(&x, data, v->size);
        if (v->kind == reflect::Kind::Int && v->size < 8 && (x >> (v->size * 8 - 1)) & 1) x -= i64(1) << (v->size * 8);
        out = static_cast<f32>(x);
        return true;
    }
    case reflect::Kind::Bool: out = *static_cast<const bool*>(data) ? 1.0f : 0.0f; return true;
    default: return false;
    }
}

bool readVec3(reflect::View event, const std::string& path, Vec3& out) {
    const reflect::ValueInfo* v = nullptr;
    void* data = nullptr;
    if (path.empty() || !reflect::resolvePath(*event.type, const_cast<void*>(event.data), path, v, data)) return false;
    if (v->kind != reflect::Kind::Vec3) return false;
    out = *static_cast<const Vec3*>(data);
    return true;
}

// Name of an event kind: the first named enum field (MEALKIT_ENUM)
std::string kindName(reflect::View event) {
    for (const reflect::FieldInfo& f : event.type->fields)
        if (!f.value->enumNames.empty())
            return reflect::formatScalar(*f.value, static_cast<const u8*>(event.data) + f.offset);
    return {};
}

bool keyPlace(std::string_view word, f32 last, f32& at) { return text::parseNumber(word, at) && at > last && at < 1.0f; }

} // namespace

bool parseSizeKeys(std::string_view text, std::vector<SizeKey>& out) {
    out.clear();
    std::vector<std::string_view> words;
    text::splitWords(text, words);
    std::vector<SizeKey> keys;
    for (size_t i = 0; i < words.size(); i += 2) {
        SizeKey key;
        if (i + 1 >= words.size() || !keyPlace(words[i], keys.empty() ? 0.0f : keys.back().at, key.at) || !text::parseNumber(words[i + 1], key.size)) return false;
        keys.push_back(key);
    }
    out = std::move(keys);
    return true;
}

bool parseColorKeys(std::string_view text, std::vector<ColorKey>& out) {
    out.clear();
    std::vector<std::string_view> words;
    text::splitWords(text, words);
    std::vector<ColorKey> keys;
    for (size_t i = 0; i < words.size(); i += 2) {
        ColorKey key;
        if (i + 1 >= words.size() || !keyPlace(words[i], keys.empty() ? 0.0f : keys.back().at, key.at)) return false;
        Effect value; // the text form of a color field
        if (!reflect::setFromText(reflect::typeOf<Effect>(), &value, "colorStart", std::string(words[i + 1]))) return false;
        key.color = value.colorStart;
        keys.push_back(key);
    }
    out = std::move(keys);
    return true;
}

f32 sizeOverLife(const Effect& effect, const std::vector<SizeKey>& keys, f32 life) {
    SizeKey from{0.0f, effect.sizeStart}, to{1.0f, effect.sizeEnd};
    for (const SizeKey& key : keys) {
        if (life < key.at) {
            to = key;
            break;
        }
        from = key;
    }
    return from.size + (to.size - from.size) * ((life - from.at) / (to.at - from.at));
}

Color colorOverLife(const Effect& effect, const std::vector<ColorKey>& keys, f32 life) {
    ColorKey from{0.0f, effect.colorStart}, to{1.0f, effect.colorEnd};
    for (const ColorKey& key : keys) {
        if (life < key.at) {
            to = key;
            break;
        }
        from = key;
    }
    Color out;
    out.value = mixColor(from.color, to.color, (life - from.at) / (to.at - from.at));
    return out;
}

struct Player::Impl {
    Listener listener;
    audio::Engine* audio = nullptr; // null: rows' sounds are skipped
    std::vector<std::string> ids; // reaction names (file order)
    std::vector<Reaction> table;
    u32 find(const std::string& name) const {
        for (u32 i = 0; i < ids.size(); ++i)
            if (ids[i] == name) return i;
        return kNoRow;
    }
    std::string tablePath;
    unsigned long long tableTime = 0;
    f64 tableCheck = 0.0;
    f64 time = 0.0;
    f64 hitStopUntil = 0.0;
    f32 shakeScale = 1.0f, flashScale = 1.0f; // accessibility (player settings)
    bool hitStopEnabled = true;
    std::vector<Motors> rumbles;
    f32 rumbleScale = 1.0f; // player setting
    bool still = false;     // the last update passed no time
    std::vector<f64> flashStarts; // big whole-screen flashes of the last second (clear() keeps them: the eyes saw them)
    u64 limitedFlashes = 0;
    f64 flashReport = 0.0;
    Vec3 eye;
    bool hasEye = false;
    std::vector<Shake> shakes;
    std::vector<Flash> flashes;
    std::vector<EventLight> lights;
    std::vector<DecalMark> decals;
    std::vector<ShockMark> shocks;
    std::vector<render::Distortion> shockScratch; // addDistortions: reused each frame
    Player::TextureResolver resolveTexture;
    std::vector<render::Decal> decalScratch; // addDecals: reused each frame
    std::vector<PostKick> kicks;
    std::vector<ObjectFlash> objectFlashes;
    std::vector<ObjectFlash> objectGlows; // the same record, another curve (objectGlow)
    std::vector<ObjectSquash> squashes;
    u32 shakeCount = 0;
    std::vector<LoadedEffect> effects;
    mkfx::Simulation particles; // every live particle, with its own random numbers (not mixed with the simulation's)
    std::vector<mkfx::Light> lightScratch;
    mkfx::ParticleDrawer drawer;
    render::Renderer* renderer = nullptr;
    Player::EffectModel drawModel;
    Pcg32 rng{0x6d65616c6b6974ull}; // decal turns (not mixed with simulation random numbers)
    f64 effectCheck = 0.0;
    Player::EffectMesh findMesh;
    std::map<std::string, mkfx::Mesh> meshes; // of `shape mesh`, by file; without triangles: there is none
    std::set<std::string, std::less<>> warnedParams;
    mkfx::Dropped reported;
    f64 dropReport = 0.0;

    const mkfx::Mesh* mesh(const std::string& file) {
        auto it = meshes.find(file);
        if (it == meshes.end()) {
            it = meshes.emplace(file, mkfx::Mesh{}).first;
            std::vector<Vec3> corners;
            if (findMesh && findMesh(file, corners)) {
                for (const Vec3 corner : corners) {
                    it->second.indices.push_back(static_cast<u32>(it->second.positions.size()));
                    it->second.positions.push_back(toFx(corner));
                }
            } else MEALKIT_WARN("Effect shape: no model '%s'", file.c_str());
        }
        return it->second.indices.empty() ? nullptr : &it->second;
    }
    void setUpDrawer() {
        drawer.warn = [](const std::string& text) { MEALKIT_WARN("Effects: %s", text.c_str()); };
        drawer.texture = [this](const std::string& file) { return resolveTexture ? resolveTexture(file) : ~0u; };
        drawer.shader = [this](const std::string& name) -> u32 {
            if (!renderer) return 0;
            const std::string file = std::string("shaders/") + name + mkfx::kShaderSuffix;
            std::string path = findAsset("assets/" + file);
            // An export packs only what the shader was cooked to, which the renderer looks for beside this name: a full path, a pack has no others
            if (path.empty()) path = findAsset("assets") + "/" + file;
            return renderer->particleShader(path);
        };
        drawer.model = [this](render::DrawList& out, const std::string& file, mkfx::Vec3 position, mkfx::Quat turn, f32 size, mkfx::Color color) {
            if (drawModel) drawModel(out, file, fromFx(position), fromFx(turn), size, Color{color.value});
        };
    }
    // Said, not silent: what didn't fit
    void reportDropped() {
        const mkfx::Dropped& now = particles.dropped();
        if (now.full == reported.full || time < dropReport) return;
        dropReport = time + kDropReportSeconds;
        MEALKIT_WARN("Effects: %llu particle(s) left out, %u are alive at most. Lower counts, or give effects a cap, a reach or a priority",
                     static_cast<unsigned long long>(now.full - reported.full), mkfx::kMaxParticles);
        reported = now;
    }
    bool warnParam(bool ok, bool alive, std::string_view param) {
        if (!ok && alive && warnedParams.emplace(param).second) MEALKIT_WARN("setEffectParam: the effect has no such parameter '%.*s'", static_cast<int>(param.size()), param.data());
        return ok;
    }

    // Effect by name (read the first time). Missing files warn and become an empty effect (pollEffects reads the file when it appears)
    u32 effectIndex(const std::string& name) {
        for (const LoadedEffect& e : effects)
            if (e.name == name) return e.index;
        LoadedEffect e;
        e.name = name;
        e.index = particles.add({});
        effects.push_back(e);
        loadEffect(effects.back());
        return effects.back().index;
    }
    static std::string effectFile(const std::string& name) { return findAsset(std::string("assets/") + kEffectFolder + "/" + name + ".fx"); }
    static unsigned long long timeOf(const std::string& path) { return path.empty() ? 0 : fileWriteTime(path); }
    // For mkfx::parse: reads the effects a `base` line names and notes them, so that a change of theirs is seen
    static mkfx::FindBase baseFinder(LoadedEffect& e) {
        e.bases.clear();
        return [&e](const std::string& name, std::string& text) {
            const std::string path = effectFile(name);
            e.bases.emplace_back(name, timeOf(path));
            return !path.empty() && readTextFile(path, text);
        };
    }
    void loadEffect(LoadedEffect& e) {
        e.previewUntil = 0.0;
        e.path = effectFile(e.name);
        e.time = timeOf(e.path);
        mkfx::Effect value;
        std::vector<mkfx::Problem> problems;
        std::string source;
        const bool read = !e.path.empty() && readTextFile(e.path, source);
        if (!read) MEALKIT_WARN("Effect '%s': %s", e.name.c_str(), e.path.empty() ? "no assets/effects file" : "cannot read the file");
        if (!read || !mkfx::parse(source, value, &problems, nullptr, baseFinder(e))) value.emitters.clear(); // draws nothing
        for (const mkfx::Problem& p : problems) MEALKIT_WARN("Effect '%s' line %d: %s", e.name.c_str(), p.line, p.message.c_str());
        particles.set(e.index, value);
    }
    void pollEffects() {
        if (time < effectCheck) return;
        effectCheck = time + kTableCheckSeconds;
        for (LoadedEffect& e : effects) {
            const std::string path = effectFile(e.name);
            const bool based = std::any_of(e.bases.begin(), e.bases.end(), [](const auto& base) { return timeOf(effectFile(base.first)) != base.second; });
            if (path != e.path || timeOf(path) != e.time || based || (e.previewUntil > 0.0 && time >= e.previewUntil)) loadEffect(e);
        }
    }

    void stepSquash(f32 dt) {
        for (ObjectSquash& q : squashes) {
            const f32 w = kTwoPi * q.frequency;
            q.velocity += (-q.value * w * w - 2.0f * q.damping * w * q.velocity) * dt;
            q.value = std::clamp(q.value + q.velocity * dt, kMinSquash, kMaxSquash);
        }
        std::erase_if(squashes, [](const ObjectSquash& q) { return std::abs(q.value) < kSquashRest && std::abs(q.velocity) < kSquashRest; });
    }

    explicit Impl(audio::Engine* a) : audio(a) {
        particles.meshes = [this](const std::string& file) { return mesh(file); };
        setUpDrawer();
    }

    void load() {
        tablePath = findAsset(std::string("assets/") + kFeedbackFile);
        tableTime = tablePath.empty() ? 0 : fileWriteTime(tablePath);
        ids.clear();
        table.clear();
        std::string source;
        if (tablePath.empty() || !readTextFile(tablePath, source)) return;
        std::vector<std::string> errors;
        readFeedback(source, tablePath, ids, table, errors);
        for (const std::string& e : errors) MEALKIT_WARN("Feedback: %s", e.c_str());
    }

    void poll() {
        if (time < tableCheck) return;
        tableCheck = time + kTableCheckSeconds;
        const std::string path = findAsset(std::string("assets/") + kFeedbackFile);
        const unsigned long long t = path.empty() ? 0 : fileWriteTime(path);
        if (path != tablePath || t != tableTime) {
            load();
            MEALKIT_INFO("Feedback: %u reaction(s) from %s", static_cast<u32>(table.size()), path.empty() ? "(no game.feedback)" : path.c_str());
        }
    }

    // Whether a big whole-screen flash may start now. What starts at one moment is one flash: rows of one event, events of one frame
    bool admitFlash() {
        if (!flashStarts.empty() && flashStarts.back() == time) return true;
        std::erase_if(flashStarts, [&](f64 start) { return time - start >= kFlashWindow; });
        if (flashStarts.size() >= kMaxFlashes) {
            ++limitedFlashes;
            if (time >= flashReport) { // said, not silent: a designer looks for the flash that didn't come
                flashReport = time + kDropReportSeconds;
                MEALKIT_WARN("Feedback: more than %u whole-screen flashes in a second, the rest are left out (photosensitivity guard)", kMaxFlashes);
            }
            return false;
        }
        flashStarts.push_back(time);
        return true;
    }
    // A light whose range holds the camera lights most of what is seen (an explosion around the player, a muzzle flash in first person)
    bool lightsScreen(const Reaction& r, f32 strength, bool positioned, Vec3 position) const {
        if (r.light <= 0.0f || r.lightSeconds <= 0.0f || !positioned || !hasEye || length(position + r.lightOffset - eye) >= r.lightRange) return false;
        const Vec3 c = linearColor(r.lightColor) * (r.light * strength * flashScale);
        return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z >= kBigLight; // Rec.709
    }

    void fire(const Reaction& r, f32 strength, bool positioned, Vec3 position, f32 rawStrength, const u32* target = nullptr) {
        // The guard: past the limit the screen parts of the row are skipped, everything else plays
        const f32 seen = strength * flashScale;
        const bool screenLight = lightsScreen(r, strength, positioned, position);
        const bool big = screenLight || (r.flashSeconds > 0.0f && r.flash * seen >= kBigTint) ||
                         (r.kickSeconds > 0.0f && (std::abs(r.exposureKick * seen) >= kBigExposure || std::abs(r.bloomKick * seen) >= kBigBloom));
        const bool screenAllowed = !big || admitFlash();
        if (r.light > 0.0f && r.lightSeconds > 0.0f && positioned && (screenAllowed || !screenLight)) {
            if (lights.size() >= kMaxEventLights) lights.erase(lights.begin());
            lights.push_back({time, r.lightSeconds, r.lightRange, position + r.lightOffset, linearColor(r.lightColor) * (r.light * strength)});
        }
        if (r.shockwave > 0.0f && r.shockwaveSeconds > 0.0f && r.shockwaveRadius > 0.0f && positioned) {
            if (shocks.size() >= kMaxShockwaves) shocks.erase(shocks.begin());
            ShockMark s;
            s.start = time;
            s.seconds = r.shockwaveSeconds;
            s.radius = r.shockwaveRadius;
            s.strength = r.shockwave * strength;
            s.width = r.shockwaveWidth;
            s.position = position;
            shocks.push_back(s);
        }
        if (!r.decal.empty() && r.decalSeconds > 0.0f && r.decalSize > 0.0f && positioned) {
            if (decals.size() >= kMaxDecals) decals.erase(decals.begin());
            DecalMark d;
            d.start = time;
            d.seconds = r.decalSeconds;
            d.fadeSeconds = std::clamp(r.decalFadeSeconds, 0.0f, r.decalSeconds);
            d.position = position;
            d.turn = r.decalTurn ? rng.range(0.0f, kTwoPi) : 0.0f;
            d.size = r.decalSize * std::max(strength, 0.05f);
            d.reach = std::max(r.decalReach, 0.01f);
            d.color = mixColor(r.decalColor, r.decalColor, 0.0f);
            d.image = r.decal;
            decals.push_back(std::move(d));
        }
        if (screenAllowed && (r.bloomKick != 0.0f || r.exposureKick != 0.0f) && r.kickSeconds > 0.0f)
            kicks.push_back({time, r.kickSeconds, r.bloomKick * strength, r.exposureKick * strength});
        if (r.hitFlash > 0.0f && r.hitFlashSeconds > 0.0f && target)
            objectFlashes.push_back({time, r.hitFlashSeconds, std::clamp(r.hitFlash * strength, 0.0f, 1.0f), *target});
        if (r.emissivePulse > 0.0f && r.emissivePulseSeconds > 0.0f && target)
            objectGlows.push_back({time, r.emissivePulseSeconds, std::clamp(r.emissivePulse * strength, 0.0f, 1.0f), *target});
        if (r.squash != 0.0f && target) {
            auto it = std::find_if(squashes.begin(), squashes.end(), [&](const ObjectSquash& q) { return q.id == *target; });
            if (it == squashes.end()) {
                squashes.push_back({});
                it = squashes.end() - 1;
                it->id = *target;
            }
            it->frequency = std::max(r.squashFrequency, 0.1f);
            it->damping = std::max(r.squashDamping, 0.0f);
            it->velocity = std::clamp(it->velocity + r.squash * strength, -kMaxSquashVelocity, kMaxSquashVelocity);
        }
#if MEALKIT_HAS_AUDIO
        if (!r.globalParam.empty() && audio) audio->setGlobalParam(r.globalParam, rawStrength); // before the sound, which may read it
        if (!r.sound.empty() && audio) {
            if (positioned) {
                if (r.soundParam.empty()) audio->play(r.sound, position);
                else audio->play(r.sound, position, {{r.soundParam.c_str(), rawStrength}});
            } else {
                if (r.soundParam.empty()) audio->play2D(r.sound);
                else audio->play2D(r.sound, {{r.soundParam.c_str(), rawStrength}});
            }
        }
#else
        (void)rawStrength;
#endif
        if (r.shake > 0.0f && r.shakeSeconds > 0.0f)
            shakes.push_back({time, r.shakeSeconds, r.shake * strength, r.shakeFrequency, r.shakeRange, positioned,
                              position, static_cast<f32>(shakeCount++) * 1.7f});
        if (screenAllowed && r.flash > 0.0f && r.flashSeconds > 0.0f)
            flashes.push_back({time, r.flashSeconds, std::clamp(r.flash * strength, 0.0f, 1.0f), linearColor(r.flashColor)});
        if (!r.effect.empty() && positioned) particles.spawn(effectIndex(r.effect), toFx(position), strength);
        if (r.hitStop > 0.0f) hitStopUntil = std::max(hitStopUntil, time + r.hitStop);
    }

    // player: whose pad (-1: everyone's)
    void shakePads(const Reaction& r, f32 strength, i32 player) {
        const auto level = [&](f32 v) { return v > 0.0f ? std::min(v * strength, 1.0f) : 0.0f; };
        const f32 low = level(r.rumble), high = level(r.rumbleHigh);
        if ((low <= 0.0f && high <= 0.0f) || !(r.rumbleSeconds > 0.0f)) return;
        if (rumbles.size() >= kMaxRumbles) rumbles.erase(rumbles.begin());
        rumbles.push_back({time, r.rumbleSeconds, low, high, player});
    }
};

Player::Player(audio::Engine& audio) : m(new Impl(&audio)) { m->load(); }
Player::Player() : m(new Impl(nullptr)) { m->load(); }

Player::~Player() { delete m; }

// A row whose id is the kind name or "kind.something" is feedback for that kind (multiple rows per kind: "Fall", "Fall.local")
void Player::trigger(reflect::View event, u8 localPlayer) {
    if (!event.type || !event.data) return;
    const std::string kind = kindName(event);
    if (kind.empty()) return;
    if (m->listener) {
        f32 who = -1.0f;
        readFloat(event, "player", who);
        m->listener(kind, static_cast<int>(who));
    }
    for (u32 row = 0; row < m->table.size(); ++row) {
        const std::string& id = m->ids[row];
        if (id != kind && !(id.size() > kind.size() && id.compare(0, kind.size(), kind) == 0 && id[kind.size()] == '.'))
            continue;
        const Reaction& r = m->table[row];
        if (r.players != "any") {
            f32 player = -1.0f;
            readFloat(event, r.playersFrom.empty() ? std::string("player") : r.playersFrom, player);
            const bool local = player == static_cast<f32>(localPlayer);
            if ((r.players == "local" && !local) || (r.players == "others" && local)) continue;
        }
        f32 raw = r.strengthFull;
        const bool hasStrength = readFloat(event, r.strengthFrom, raw);
        const f32 strength = hasStrength && r.strengthFull != 0.0f ? std::clamp(raw / r.strengthFull, 0.0f, 1.0f) : 1.0f;
        Vec3 position;
        const bool positioned = readVec3(event, r.positionFrom, position);
        f32 targetValue = 0.0f;
        const bool hasTarget = readFloat(event, r.targetFrom, targetValue);
        const u32 target = static_cast<u32>(targetValue);
        m->fire(r, strength, positioned, position, raw, hasTarget ? &target : nullptr);
        if (r.rumble > 0.0f || r.rumbleHigh > 0.0f) {
            f32 who = -1.0f;
            if (r.rumbleFrom != "all") readFloat(event, r.rumbleFrom.empty() ? std::string("player") : r.rumbleFrom, who);
            m->shakePads(r, strength, who >= 0.0f && who < 255.0f ? static_cast<i32>(who) : -1);
        }
    }
}

void Player::setListener(Listener listener) { m->listener = std::move(listener); }

void Player::play(const std::string& kind, Vec3 position) {
    const u32 row = m->find(kind);
    if (row == kNoRow) return;
    const Reaction& r = m->table[row];
    m->fire(r, 1.0f, !r.positionFrom.empty(), position, r.strengthFull);
    m->shakePads(r, 1.0f, -1);
}

void Player::update(f64 dt) {
    m->time += dt;
    m->still = !(dt > 0.0);
    m->poll();
    std::erase_if(m->rumbles, [&](const Motors& r) { return m->time - r.start >= r.seconds; });
    std::erase_if(m->shakes, [&](const Shake& s) { return m->time - s.start >= s.seconds; });
    std::erase_if(m->flashes, [&](const Flash& f) { return m->time - f.start >= f.seconds; });
    std::erase_if(m->lights, [&](const EventLight& l) { return m->time - l.start >= l.seconds; });
    std::erase_if(m->decals, [&](const DecalMark& d) { return m->time - d.start >= d.seconds; });
    std::erase_if(m->shocks, [&](const ShockMark& s) { return m->time - s.start >= s.seconds; });
    std::erase_if(m->kicks, [&](const PostKick& k) { return m->time - k.start >= k.seconds; });
    std::erase_if(m->objectFlashes, [&](const ObjectFlash& f) { return m->time - f.start >= f.seconds; });
    std::erase_if(m->objectGlows, [&](const ObjectFlash& f) { return m->time - f.start >= f.seconds; });
    m->pollEffects();
    if (!hitStop()) m->stepSquash(static_cast<f32>(std::min(dt, 0.1))); // squash springs also stop during hitstop
    if (!hitStop()) m->particles.step(static_cast<f32>(std::min(dt, 0.1))); // particles also stop during hitstop
    m->reportDropped();
}

void Player::playEffect(const std::string& name, Vec3 position, f32 strength) {
    if (!name.empty()) m->particles.spawn(m->effectIndex(name), toFx(position), strength);
}

EffectHandle Player::startEffect(const std::string& name, Vec3 position, Quat rotation, f32 strength) {
    if (name.empty()) return {};
    const mkfx::Handle h = m->particles.play(m->effectIndex(name), toFx(position), toFx(rotation), strength);
    return {h.index, h.id};
}
void Player::moveEffect(EffectHandle effect, Vec3 position) { m->particles.move(toFx(effect), toFx(position)); }
void Player::moveEffect(EffectHandle effect, Vec3 position, Quat rotation) { m->particles.move(toFx(effect), toFx(position), toFx(rotation)); }
void Player::placeEffect(EffectHandle effect, Vec3 position, Quat rotation) { m->particles.place(toFx(effect), toFx(position), toFx(rotation)); }
void Player::setEffectStrength(EffectHandle effect, f32 strength) { m->particles.setStrength(toFx(effect), strength); }
bool Player::setEffectParam(EffectHandle effect, std::string_view param, f32 value) {
    return m->warnParam(m->particles.setParam(toFx(effect), param, value), effectAlive(effect), param);
}
bool Player::setEffectParam(EffectHandle effect, std::string_view param, Color value) {
    return m->warnParam(m->particles.setParam(toFx(effect), param, mkfx::Color{value.value}), effectAlive(effect), param);
}
void Player::aimEffect(EffectHandle effect, Vec3 target) { m->particles.aim(toFx(effect), toFx(target)); }
void Player::stopEffect(EffectHandle effect) { m->particles.stop(toFx(effect)); }
void Player::removeEffect(EffectHandle effect) { m->particles.remove(toFx(effect)); }
bool Player::effectAlive(EffectHandle effect) const { return m->particles.alive(toFx(effect)); }

void Player::setEffectWorld(EffectRay ray) {
    if (!ray) m->particles.collider = nullptr;
    else
        m->particles.collider = [ray = std::move(ray)](mkfx::Vec3 from, mkfx::Vec3 to, mkfx::Hit& hit) {
            Vec3 position, normal;
            if (!ray(fromFx(from), fromFx(to), position, normal)) return false;
            hit = {toFx(position), toFx(normal)};
            return true;
        };
}
void Player::setEffectMeshes(EffectMesh find) {
    m->findMesh = std::move(find);
    m->meshes.clear();
}
void Player::setEffectModels(EffectModel draw) { m->drawModel = std::move(draw); }
void Player::setEffectRenderer(render::Renderer* renderer) {
    m->drawer.setRenderer(renderer);
    m->renderer = renderer;
    m->particles.gpu = renderer && renderer->gpuParticlesSupported();
}
void Player::setEffectView(Vec3 eye, f32 share) {
    m->eye = eye;
    m->hasEye = true;
    m->particles.setViewer(toFx(eye));
    m->particles.setQuality(share);
}
bool Player::previewEffect(const std::string& name, const std::string& text, std::string& error) {
    if (!mkfx::validEffectName(name)) {
        error = "'" + name + "' can't name an effect";
        return false;
    }
    const u32 index = m->effectIndex(name);
    LoadedEffect& e = *std::find_if(m->effects.begin(), m->effects.end(), [&](const LoadedEffect& x) { return x.index == index; });
    if (text.empty()) {
        if (e.previewUntil > 0.0) m->loadEffect(e);
        return true;
    }
    mkfx::Effect value;
    std::vector<mkfx::Problem> problems;
    if (!mkfx::parse(text, value, &problems, nullptr, Impl::baseFinder(e))) {
        error = problems.empty() ? "not an effect" : problems[0].message;
        return false;
    }
    if (!(m->particles.effect(index) == value)) m->particles.set(index, value);
    e.previewUntil = m->time + kEffectPreviewSeconds;
    return true;
}
u64 Player::droppedParticles() const { return m->particles.dropped().full; }

void Player::addParticles(render::DrawList& out, const std::function<bool(Vec3, f32)>& visible) const {
    m->drawer.bend = m->shakeScale;
    if (visible) m->drawer.add(m->particles, out, [&](mkfx::Vec3 center, f32 radius) { return visible(fromFx(center), radius); });
    else m->drawer.add(m->particles, out);
}

u32 Player::particleCount() const { return static_cast<u32>(m->particles.particles().size()); }

void Player::setDecalTextures(TextureResolver resolve) { m->resolveTexture = std::move(resolve); }

u32 Player::decalCount() const { return static_cast<u32>(m->decals.size()); }

void Player::addDecals(render::DrawList& out) const {
    if (m->decals.empty() || !m->resolveTexture) return;
    std::vector<render::Decal>& list = m->decalScratch;
    list.clear();
    const std::string* lastImage = nullptr; // the resolver looks the file up (and may check its time), so ask once per image and frame
    u32 lastTexture = 0;
    for (const DecalMark& d : m->decals) { // oldest first, so a newer decal draws over an older one
        const f32 age = static_cast<f32>(m->time - d.start);
        const f32 left = d.seconds - age;
        const f32 fade = d.fadeSeconds > 0.0f ? std::clamp(left / d.fadeSeconds, 0.0f, 1.0f) : 1.0f;
        render::Decal decal;
        decal.position = d.position;
        if (!lastImage || *lastImage != d.image) {
            lastTexture = m->resolveTexture(d.image);
            lastImage = &d.image;
        }
        decal.texture = lastTexture;
        decal.rotation = {0.0f, std::sin(d.turn * 0.5f), 0.0f, std::cos(d.turn * 0.5f)};
        decal.halfExtents = {d.size * 0.5f, d.reach, d.size * 0.5f};
        const u32 alpha = static_cast<u32>(static_cast<f32>(d.color >> 24) * fade + 0.5f);
        decal.color = (d.color & 0x00FFFFFFu) | (alpha << 24);
        list.push_back(decal);
    }
    for (const render::Decal& decal : list) out.addDecal(decal);
}

u32 Player::shockwaveCount() const { return static_cast<u32>(m->shocks.size()); }

void Player::addDistortions(render::DrawList& out) const {
    if (m->shocks.empty() || m->shakeScale <= 0.0f) return;
    for (const ShockMark& s : m->shocks) {
        const f32 t = std::clamp(static_cast<f32>(m->time - s.start) / s.seconds, 0.0f, 1.0f);
        render::Distortion d;
        d.position = s.position;
        d.radius = s.radius * std::max(1.0f - (1.0f - t) * (1.0f - t), 0.02f); // fast at first, slowing down
        d.strength = s.strength * (1.0f - t) * m->shakeScale;
        d.thickness = s.width;
        out.addDistortion(d);
    }
}

Vec3 Player::cameraShake(Vec3 focus) const {
    Vec3 offset{};
    for (const Shake& s : m->shakes) {
        const f32 t = static_cast<f32>(m->time - s.start);
        const f32 decay = 1.0f - t / s.seconds;
        f32 amount = s.amplitude * decay * decay;
        if (s.positioned && s.range > 0.0f)
            amount *= std::clamp(1.0f - length(s.position - focus) / s.range, 0.0f, 1.0f);
        const f32 w = kTwoPi * s.frequency * t + s.phase;
        // Sum of sines with different frequencies per axis (smooth tremor)
        offset += Vec3{std::sin(w), std::sin(w * 1.31f + 1.1f), std::sin(w * 0.87f + 2.3f)} * amount;
    }
    return offset * m->shakeScale;
}

void Player::screenTint(Vec3& color, f32& amount) const {
    amount = 0.0f;
    for (const Flash& f : m->flashes) {
        const f32 a = f.amount * (1.0f - static_cast<f32>((m->time - f.start) / f.seconds));
        if (a > amount) {
            amount = a;
            color = f.color;
        }
    }
    amount *= m->flashScale;
}

void Player::addLights(std::vector<render::PointLight>& out) const {
    for (const EventLight& l : m->lights) {
        const f32 left = 1.0f - static_cast<f32>((m->time - l.start) / l.seconds);
        render::PointLight light;
        light.position = l.position;
        light.range = l.range;
        light.color = l.color * (left * left * m->flashScale);
        out.push_back(light);
    }
    m->lightScratch.clear();
    m->particles.lights(m->lightScratch, kMaxParticleLights);
    for (const mkfx::Light& l : m->lightScratch) {
        render::PointLight light;
        light.position = fromFx(l.position);
        light.range = l.range;
        light.color = linearColor(Color{l.color.value}) * (l.strength * m->flashScale);
        out.push_back(light);
    }
}

void Player::postKick(f32& bloom, f32& exposure) const {
    f32 addBloom = 0.0f, addExposure = 0.0f; // strongest wins
    for (const PostKick& k : m->kicks) {
        const f32 left = 1.0f - static_cast<f32>((m->time - k.start) / k.seconds);
        addBloom = std::max(addBloom, k.bloom * left);
        if (std::abs(k.exposure * left) > std::abs(addExposure)) addExposure = k.exposure * left;
    }
    bloom += addBloom * m->flashScale;
    exposure += addExposure * m->flashScale;
}

f32 Player::objectFlash(u32 id) const {
    f32 amount = 0.0f;
    for (const ObjectFlash& f : m->objectFlashes)
        if (f.id == id) amount = std::max(amount, f.amount * (1.0f - static_cast<f32>((m->time - f.start) / f.seconds)));
    return amount * m->flashScale;
}

f32 Player::objectGlow(u32 id) const {
    f32 amount = 0.0f;
    for (const ObjectFlash& f : m->objectGlows) {
        if (f.id != id) continue;
        const f32 t = static_cast<f32>((m->time - f.start) / f.seconds);
        const f32 rise = std::min(t / kGlowRise, 1.0f), fall = 1.0f - std::max(t - kGlowRise, 0.0f) / (1.0f - kGlowRise);
        amount = std::max(amount, f.amount * std::clamp(std::min(rise, fall), 0.0f, 1.0f));
    }
    return amount * m->flashScale;
}

f32 Player::objectSquash(u32 id) const {
    for (const ObjectSquash& q : m->squashes)
        if (q.id == id) return q.value * m->flashScale;
    return 0.0f;
}

u64 Player::limitedFlashes() const { return m->limitedFlashes; }

Player::Rumble Player::rumble(u8 player) const {
    Rumble out;
    if (m->still) return out;
    for (const Motors& r : m->rumbles) {
        if ((r.player >= 0 && r.player != static_cast<i32>(player)) || m->time - r.start >= r.seconds) continue;
        out.low = std::max(out.low, r.low);
        out.high = std::max(out.high, r.high);
    }
    out.low *= m->rumbleScale;
    out.high *= m->rumbleScale;
    return out;
}

bool Player::usesRumble() const {
    return std::any_of(m->table.begin(), m->table.end(), [](const Reaction& r) { return r.rumble > 0.0f || r.rumbleHigh > 0.0f; });
}

void Player::setRumbleScale(f32 scale) { m->rumbleScale = std::clamp(scale, 0.0f, 1.0f); }

bool Player::hitStop() const { return m->hitStopEnabled && m->time < m->hitStopUntil; }

void Player::setAccessibility(f32 shakeScale, f32 flashScale, bool hitStop) {
    m->shakeScale = std::clamp(shakeScale, 0.0f, 1.0f);
    m->flashScale = std::clamp(flashScale, 0.0f, 1.0f);
    m->hitStopEnabled = hitStop;
}

void Player::clear() {
    m->shakes.clear();
    m->flashes.clear();
    m->lights.clear();
    m->decals.clear();
    m->shocks.clear();
    m->kicks.clear();
    m->objectFlashes.clear();
    m->objectGlows.clear();
    m->squashes.clear();
    m->rumbles.clear();
    m->hitStopUntil = 0.0;
    m->particles.clear();
}

void Player::reload() {
    m->load();
    for (LoadedEffect& e : m->effects) m->loadEffect(e);
}

const std::vector<std::string>& Player::rowIds() const { return m->ids; }

bool readFeedback(std::string_view source, const std::string& path, std::vector<std::string>& names, std::vector<Reaction>& reactions,
                  std::vector<std::string>& errors) {
    names.clear();
    reactions.clear();
    std::vector<text::Block> blocks;
    const size_t before = errors.size();
    text::readBlocks(source, text::kFeedback, path, "reaction", blocks, errors);
    for (const text::Block& b : blocks) {
        if (!b.args.empty()) errors.push_back(path + "(" + std::to_string(b.line) + "): unexpected \"" + b.args + "\" after the reaction name");
        Reaction r;
        std::string warnings;
        reflect::fromText(reflect::typeOf<Reaction>(), &r, b.fields, &warnings);
        size_t start = 0;
        while (start < warnings.size()) {
            const size_t end = warnings.find('\n', start);
            const std::string w = warnings.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!w.empty()) errors.push_back(path + "(" + std::to_string(b.line) + "): " + b.name + ": " + w);
            start = end == std::string::npos ? warnings.size() : end + 1;
        }
        names.push_back(b.name);
        reactions.push_back(r);
    }
    return errors.size() == before;
}

std::string writeFeedback(const std::vector<std::string>& names, const std::vector<Reaction>& reactions) {
    std::vector<text::Block> blocks;
    reflect::TextFields defaults;
    const Reaction base;
    reflect::toText(reflect::typeOf<Reaction>(), &base, defaults);
    for (size_t i = 0; i < names.size() && i < reactions.size(); ++i) {
        text::Block b;
        b.name = names[i];
        reflect::TextFields all;
        reflect::toText(reflect::typeOf<Reaction>(), &reactions[i], all);
        for (size_t f = 0; f < all.size(); ++f)
            if (f >= defaults.size() || all[f] != defaults[f]) b.fields.push_back(all[f]);
        blocks.push_back(std::move(b));
    }
    return text::writeBlocks(blocks, text::kFeedback, "reaction",
                             "Game feel: what each game event does (editor [Feedback] panel). One block per reaction, fields from feedback::Reaction.");
}

} // namespace mealkit::feedback
