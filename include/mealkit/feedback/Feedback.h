#pragma once

#include "mealkit/render/Fwd.h"
#include "mealkit/core/Math.h"
#include "mealkit/core/Reflect.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace mealkit::audio {
class Engine;
}

// Event → feedback (docs/CODING_MODEL.md "Attaching sound, effects, and shake to simulation events"): game feel as data.
// assets/game.feedback ("@format feedback 1"), one block per reaction:
//   reaction Push                 ← event kind (MEALKIT_ENUM value name of the game event type), or "Push.local": another reaction to Push
//     sound push                  ← Reaction fields, one per line
//     shake 0.12
//   reaction Footstep             ← a name animation and cutscene events play (Player::play)
// The game just calls ctx.feedback.trigger(event, localPlayer) per tick event, and the file decides what happens (editor [Feedback] panel).
// It's all view side: hitstop only freezes the screen while the simulation keeps running (lockstep). The file is outside the content hash, so edits during play show immediately.
namespace mealkit::feedback {

// One feedback row. Field descriptions are editor text, so English (Korean in engine/res/strings/ko.txt)
MEALKIT_STRUCT(Reaction) {
    MEALKIT_FIELD(std::string, players, "any", "Whose events (any, local, others)|group=Trigger");
    MEALKIT_FIELD(std::string, playersFrom, {}, "Event field compared by players (empty is player)|showIf=players");
    MEALKIT_FIELD(std::string, strengthFrom, {}, "Strength from event field (empty is full)");
    MEALKIT_FIELD(f32, strengthFull, 1.0f, "Field value at full strength");
    MEALKIT_FIELD(std::string, positionFrom, "position", "Position from event field (empty is everywhere)");
    MEALKIT_FIELD(std::string, sound, {}, "Sound event|pick=sound|group=Sound");
    MEALKIT_FIELD(std::string, soundParam, {}, "Sound parameter set to the strength field|showIf=sound");
    MEALKIT_FIELD(std::string, globalParam, {}, "Global sound parameter set to the strength field: moves buses, snapshots, music");
    MEALKIT_FIELD(f32, shake, 0.0f, "Camera shake at full strength (m)|group=Camera and screen");
    MEALKIT_FIELD(f32, shakeSeconds, 0.25f, "Shake time (s)|showIf=shake>0");
    MEALKIT_FIELD(f32, shakeFrequency, 18.0f, "Shake frequency (Hz)|showIf=shake>0");
    MEALKIT_FIELD(f32, shakeRange, 30.0f, "Shake fades out at this distance (m, 0 is everywhere)|showIf=shake>0");
    MEALKIT_FIELD(f32, flash, 0.0f, "Screen flash at full strength (0 to 1)");
    MEALKIT_FIELD(f32, flashSeconds, 0.12f, "Flash time (s)|showIf=flash>0");
    MEALKIT_FIELD(Color, flashColor, (Color::rgb(255, 255, 255)), "Flash color|showIf=flash>0");
    MEALKIT_FIELD(f32, hitStop, 0.0f, "Hit stop: view freezes (s)");
    MEALKIT_FIELD(std::string, effect, {}, "Particle effect (assets/effects/<name>.fx)|pick=effects:.fx|group=Particles and light");
    MEALKIT_FIELD(f32, light, 0.0f, "Event light intensity at full strength");
    MEALKIT_FIELD(Color, lightColor, (Color::rgb(255, 255, 255)), "Light color|showIf=light>0");
    MEALKIT_FIELD(f32, lightRange, 4.0f, "Light range (m)|showIf=light>0");
    MEALKIT_FIELD(f32, lightSeconds, 0.15f, "Light fade time (s)|showIf=light>0");
    MEALKIT_FIELD(Vec3, lightOffset, (Vec3{0.0f, 0.5f, 0.0f}), "Light offset from the event position|showIf=light>0");
    MEALKIT_FIELD(f32, bloomKick, 0.0f, "Bloom added at full strength|group=Post effects");
    MEALKIT_FIELD(f32, exposureKick, 0.0f, "Exposure added at full strength (EV)");
    MEALKIT_FIELD(f32, kickSeconds, 0.2f, "Bloom and exposure kick time (s)");
    MEALKIT_FIELD(f32, hitFlash, 0.0f, "Object flash at full strength (0 to 1)|group=Object hit");
    MEALKIT_FIELD(f32, hitFlashSeconds, 0.1f, "Object flash time (s)|showIf=hitFlash>0");
    MEALKIT_FIELD(f32, emissivePulse, 0.0f, "Object glow pulse at full strength (0 to 1)");
    MEALKIT_FIELD(f32, emissivePulseSeconds, 0.4f, "Object glow pulse time (s)|showIf=emissivePulse>0");
    MEALKIT_FIELD(std::string, targetFrom, "player", "Event field with the id of the object hit flash, glow pulse and squash act on");
    MEALKIT_FIELD(f32, squash, 0.0f, "Object squash kick at full strength (negative squashes, positive stretches)");
    MEALKIT_FIELD(f32, squashFrequency, 5.0f, "Squash spring frequency (Hz)|showIf=squash");
    MEALKIT_FIELD(f32, squashDamping, 0.3f, "Squash spring damping (1 is no wobble)|showIf=squash");
    MEALKIT_FIELD(std::string, decal, {}, "Decal image (PNG relative to assets, premultiplied alpha) projected on the surfaces at the event position|group=Decals");
    MEALKIT_FIELD(f32, decalSize, 1.0f, "Decal size at full strength (m)|showIf=decal");
    MEALKIT_FIELD(f32, decalReach, 1.5f, "Decal reach up and down through surfaces (m)|showIf=decal");
    MEALKIT_FIELD(f32, decalSeconds, 10.0f, "Decal stays (s)|showIf=decal");
    MEALKIT_FIELD(f32, decalFadeSeconds, 2.0f, "Decal fades out over the last (s)|showIf=decal");
    MEALKIT_FIELD(Color, decalColor, (Color::rgb(255, 255, 255)), "Decal tint (alpha is opacity)|showIf=decal");
    MEALKIT_FIELD(bool, decalTurn, true, "Decal turned a random amount around the vertical|showIf=decal");
    MEALKIT_FIELD(f32, shockwave, 0.0f, "Shockwave: how far the ring bends the picture at full strength (fraction of the screen height, 0.03 is clear)|group=Distortion");
    MEALKIT_FIELD(f32, shockwaveRadius, 6.0f, "Shockwave: radius the ring grows to (m)|showIf=shockwave>0");
    MEALKIT_FIELD(f32, shockwaveSeconds, 0.6f, "Shockwave: time to grow and fade (s)|showIf=shockwave>0");
    MEALKIT_FIELD(f32, shockwaveWidth, 0.35f, "Shockwave: ring width (fraction of its radius)|showIf=shockwave>0");
    MEALKIT_FIELD(f32, rumble, 0.0f, "Gamepad rumble at full strength, the heavy motor (0 to 1)|group=Gamepad");
    MEALKIT_FIELD(f32, rumbleHigh, 0.0f, "Gamepad rumble at full strength, the light motor (0 to 1)");
    MEALKIT_FIELD(f32, rumbleSeconds, 0.2f, "Gamepad rumble time (s)");
    MEALKIT_FIELD(std::string, rumbleFrom, {}, "Event field with the player whose gamepad rumbles (empty is player, all is every gamepad on this PC)");
};

// Particle effects are assets/effects/<name>.fx, "@format effect 2": several emitters with curves and named parameters. The format and the particle
// update (view side, CPU) are the mkfx library (third_party/mkfx, from MkFx: mkfx/Effect.h describes the file); this module plays them as instanced
// quads (render::Particle). MkFx edits them, and the effects section of the editor [Feedback] panel shows and changes their fields.
//
// The struct below and the key functions after it are one effect of format 1. Nothing here uses them any more: they stay for game code that does
MEALKIT_STRUCT(Effect) {
    MEALKIT_FIELD(u32, count, 24, "Particles at full strength|group=Emission");
    MEALKIT_FIELD(f32, lifetime, 0.6f, "Lifetime (s)");
    MEALKIT_FIELD(f32, lifetimeRandom, 0.3f, "Lifetime random part (0 to 1)");
    MEALKIT_FIELD(f32, radius, 0.1f, "Start inside this sphere (m)");
    MEALKIT_FIELD(Vec3, direction, (Vec3{0.0f, 1.0f, 0.0f}), "Main direction");
    MEALKIT_FIELD(f32, spread, 0.6f, "Spread (0 straight, 1 every way)");
    MEALKIT_FIELD(f32, speed, 4.0f, "Speed (m/s)|group=Motion");
    MEALKIT_FIELD(f32, speedRandom, 0.5f, "Speed random part (0 to 1)");
    MEALKIT_FIELD(f32, gravity, 6.0f, "Gravity (m/s2, down)");
    MEALKIT_FIELD(f32, drag, 2.0f, "Drag (1/s)");
    MEALKIT_FIELD(f32, sizeStart, 0.25f, "Size at start (m)|group=Look");
    MEALKIT_FIELD(f32, sizeEnd, 0.05f, "Size at end (m)");
    MEALKIT_FIELD(std::string, sizeKeys, {}, "Sizes in between: share of life and size (m), like 0.2 0.6 0.5 0.3 (empty is straight)");
    MEALKIT_FIELD(Color, colorStart, (Color::rgb(255, 220, 140)), "Color at start");
    MEALKIT_FIELD(Color, colorEnd, (Color::rgb(255, 80, 20, 0)), "Color at end");
    MEALKIT_FIELD(std::string, colorKeys, {}, "Colors in between: share of life and color, like 0.2 #FFFFFF 0.6 #FF8800 (empty is straight)");
    MEALKIT_FIELD(f32, softness, 0.6f, "Edge softness (0 to 1)");
    MEALKIT_FIELD(f32, softDepth, 0.0f, "Soft depth fade (m, 0: hard where it meets a surface)");
    MEALKIT_FIELD(f32, spin, 0.0f, "Spin (turns per second, random sign)");
    MEALKIT_FIELD(bool, additive, true, "Additive (glow)");
};
// Look over life: from the start value through the keys (sizeKeys, colorKeys) to the end value, straight between them. A key's place is a share of the
// particle's life, above 0 and below 1, each later than the one before. Text that breaks this is refused as a whole (the effect then goes straight)
struct SizeKey {
    f32 at = 0.0f, size = 0.0f;
};
struct ColorKey {
    f32 at = 0.0f;
    Color color;
};
bool parseSizeKeys(std::string_view text, std::vector<SizeKey>& out);
bool parseColorKeys(std::string_view text, std::vector<ColorKey>& out);
f32 sizeOverLife(const Effect& effect, const std::vector<SizeKey>& keys, f32 life);
Color colorOverLife(const Effect& effect, const std::vector<ColorKey>& keys, f32 life); // per channel in sRGB bytes
inline constexpr const char* kEffectFolder = "effects"; // relative to assets, files are <name>.fx

inline constexpr const char* kFeedbackFile = "game.feedback"; // relative to assets

// Reads a feedback file's text: reaction names and values in file order. Problems (format, unknown fields, bad values) go to errors.
bool readFeedback(std::string_view source, const std::string& path, std::vector<std::string>& names, std::vector<Reaction>& reactions,
                  std::vector<std::string>& errors);
// The file text for these reactions (fields equal to the default are left out)
std::string writeFeedback(const std::vector<std::string>& names, const std::vector<Reaction>& reactions);

// An effect that game view code holds (Player::startEffect). Stays harmless after its effect is over
struct EffectHandle {
    u32 index = 0, id = 0; // id 0: none
    explicit operator bool() const { return id != 0; }
};

class Player {
public:
    explicit Player(audio::Engine& audio); // sounds of the table's rows play through it
    Player();                              // no sound (builds without the audio module): every other reaction still runs
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    // One tick event. The event type is a MEALKIT_STRUCT and its kind is a MEALKIT_ENUM field (the first named enum).
    // localPlayer: this window's player (for rows whose players is local/others, compared with the event's "player" field)
    void trigger(reflect::View event, u8 localPlayer);
    template <class E>
    void trigger(const E& event, u8 localPlayer) {
        trigger({&reflect::typeOf<E>(), &event}, localPlayer);
    }
    // Hears every tick event that reaches trigger, whether or not a row matches (view side: scripts, debug overlays). kind: the event's kind name,
    // player: the event's "player" field, -1 if it has none. Called before the rows react; a listener may call play/playEffect, not trigger
    using Listener = std::function<void(std::string_view kind, int player)>;
    void setListener(Listener listener);
    // By row name (strength 1): animation events (asset::updateAnim) and the editor [Feedback] panel preview (position = camera focus)
    void play(const std::string& kind, Vec3 position);
    void preview(const std::string& kind, Vec3 position) { play(kind, position); }
    // Spawns one effect right away (editor effect preview, game view code). The file is reread when it changes
    // (an effect that loops runs one round: nobody could stop it)
    void playEffect(const std::string& name, Vec3 position, f32 strength = 1.0f);

    // An effect to hold: a torch, an engine's smoke, a beam that charges. View code moves it every frame and stops it; the calls do nothing once it is
    // over. clear() ends them all
    EffectHandle startEffect(const std::string& name, Vec3 position, Quat rotation = {}, f32 strength = 1.0f);
    void moveEffect(EffectHandle effect, Vec3 position); // particles born on the way are spread along it, `inherit` takes the speed from it
    void moveEffect(EffectHandle effect, Vec3 position, Quat rotation);
    void placeEffect(EffectHandle effect, Vec3 position, Quat rotation = {}); // jumps there (respawn, teleport)
    void setEffectStrength(EffectHandle effect, f32 strength);
    // One of the effect's `param` lines, for this play only. False (and a warning the first time): the effect has no number (color) of that name
    bool setEffectParam(EffectHandle effect, std::string_view param, f32 value);
    bool setEffectParam(EffectHandle effect, std::string_view param, Color value);
    void aimEffect(EffectHandle effect, Vec3 target); // where its beams end (every frame, when that moves)
    void stopEffect(EffectHandle effect);   // nothing new is born, the particles alive fade as they would
    void removeEffect(EffectHandle effect); // gone at once
    bool effectAlive(EffectHandle effect) const;

    // What particles with `collide world` bounce off: the first surface between two points (the engine passes the match's physics world; view side,
    // nothing goes back into the simulation). Null: they pass through everything
    using EffectRay = std::function<bool(Vec3 from, Vec3 to, Vec3& position, Vec3& normal)>;
    void setEffectWorld(EffectRay ray);
    // The surface of a model for `shape mesh`: corners, three per triangle, in the model's space. Asked once per file
    using EffectMesh = std::function<bool(const std::string& file, std::vector<Vec3>& corners)>;
    void setEffectMeshes(EffectMesh find);
    // Draws a model for `draw mesh` particles into the list: at a place, turned, as big as size times itself, in a color
    using EffectModel = std::function<void(render::DrawList& out, const std::string& file, Vec3 position, Quat rotation, f32 size, Color color)>;
    void setEffectModels(EffectModel draw);
    // The renderer of the draw lists: it compiles the project's particle shaders (assets/shaders/<name>.particle.hlsl) and moves the particles of
    // `gpu yes` emitters. Null (and without this call): particles without their shader, all moved here. It has to outlive the player, or be set to
    // null before it goes. Not while a frame is being drawn
    void setEffectRenderer(render::Renderer* renderer);
    // Fewer particles far from the camera (`reach` of an effect) and at the lower graphics presets (share 0..1 of the counts). For what is born next.
    // The flash guard (kMaxFlashesPerSecond) takes the camera from here too
    void setEffectView(Vec3 eye, f32 share = 1.0f);
    // An effect as a tool has it, not saved yet (the text of a .fx file): shown instead of the file for kEffectPreviewSeconds, so a tool that is gone
    // leaves nothing behind; ask again to go on. Empty text: back to the file now. False with the reason when it can't be read
    static constexpr f64 kEffectPreviewSeconds = 5.0;
    bool previewEffect(const std::string& name, const std::string& text, std::string& error);
    // Particles that were not born, or went early, because render::kMaxParticlesPerFrame were alive (also logged, at most every few seconds)
    u64 droppedParticles() const;

    // Puts live particles into the draw list (the engine calls this after buildFrame, before beginFrame and submit). visible: plays whose sphere it refuses are left out
    void addParticles(render::DrawList& out, const std::function<bool(Vec3 center, f32 radius)>& visible = nullptr) const;
    // Decals left by rows with a decal image (docs/ROADMAP.md visual feedback A), added to the draw list like particles. Drawn only while the project
    // setting decals is on (Renderer::setDecals); the newest kMaxDecals stay. resolveTexture maps an image path to a bindless sprite texture index
    // (the engine passes render::SpriteTextures::get); without one, decals are not added
    using TextureResolver = std::function<u32(const std::string&)>;
    void setDecalTextures(TextureResolver resolve); // also the pictures of particles (`texture`)
    void addDecals(render::DrawList& out) const;
    // Shockwaves from rows with a shockwave strength (docs/ROADMAP.md visual feedback D and "Shockwave distortion"): a ring that grows from the event position and
    // bends the picture outward (render::Distortion), fading as it grows. Scaled by the shake accessibility setting (setAccessibility), like camera shake.
    // Needs no project setting: a frame without a live shockwave costs nothing. Main view only (MkRender)
    void addDistortions(render::DrawList& out) const;
    u32 shockwaveCount() const;
    u32 decalCount() const;
    u32 particleCount() const;

    // Every frame (called by the engine): time, reload the table (if the file changed)
    void update(f64 dt);
    // Shake to add to the camera (focus: point the camera looks at, for distance attenuation). The game camera adds it to both eye and focus
    Vec3 cameraShake(Vec3 focus) const;
    // Screen flash: the engine puts it into FrameParams::tintColor/tintAmount
    void screenTint(Vec3& color, f32& amount) const;
    // Event lights and those of particles with a `light` (the strongest kMaxParticleLights), appended to out (the engine adds them to FrameParams::lights)
    static constexpr u32 kMaxParticleLights = 16;
    void addLights(std::vector<render::PointLight>& out) const;
    // Bloom and exposure kicks to add to the frame's post values (the engine does this)
    void postKick(f32& bloom, f32& exposure) const;
    // Gamepad rumble (rows with `rumble` or `rumbleHigh`): what a local player's pad should do now, 0..1 for the heavy and the light motor, the strongest
    // of the running ones, times the player's setting (setRumbleScale). The engine passes it to the pad every frame (platform Gamepads::rumble).
    // A rumble belongs to the player number its row's rumbleFrom field names, or to everyone when the event has none (or a negative one, or rumbleFrom
    // is `all`, or it was started with play()). Nothing while time stands still (the last update had dt 0). View side, like everything here
    struct Rumble {
        f32 low = 0.0f, high = 0.0f;
    };
    Rumble rumble(u8 player) const;
    bool usesRumble() const; // some row rumbles: the settings screen then offers to turn it off
    void setRumbleScale(f32 scale); // the player's setting, 0 (off) to 1
    // Flash amount 0..1 of an id from the row's targetFrom field. View code passes it to render::instanceFlash when drawing that object
    f32 objectFlash(u32 id) const;
    // Glow 0..1 of an id from the row's targetFrom field: rises fast and fades. View code passes it to render::instanceGlow when drawing that object.
    // Already scaled by the flash setting
    f32 objectGlow(u32 id) const;
    // Squash of an id from the row's targetFrom field: a damped spring kicked by `squash`. Height scale is 1 + value; view code keeps the volume
    // (width = 1/sqrt(height), see squashScale) and multiplies it into the object's scale. Already scaled by the flash setting
    f32 objectSquash(u32 id) const;
    // During hitstop (freezes game view clocks/interpolation/effects. The simulation continues)
    bool hitStop() const;
    void clear(); // clears ongoing shake/flash/hitstop (when stopping play)
    // Accessibility (player settings): shake/flash scale 0..1, hitstop on/off. The table stays the same; only results are multiplied.
    // flashScale is the "Flashing lights" setting: screen flash, bloom and exposure kicks, event lights, lights of particles, object flash, glow and squash
    void setAccessibility(f32 shakeScale, f32 flashScale, bool hitStop);
    // Photosensitivity guard, always on: at most this many big whole-screen flashes start in any second (WCAG 2.3.1). Counted: `flash`, `exposureKick`
    // and `bloomKick` that change the brightness by about a tenth or more after the flash scale, and an event light whose range holds the camera
    // (setEffectView). Rows past the limit skip those parts; their sound, shake, particles and object flash play. Not seen by it: lights of particles,
    // and what a game draws itself
    static constexpr u32 kMaxFlashesPerSecond = 3;
    u64 limitedFlashes() const; // flashes left out so far (also logged, at most every few seconds)

    void reload(); // reread the file now (after the editor saves)
    const std::vector<std::string>& rowIds() const;

private:
    struct Impl;
    Impl* m = nullptr;
};

// Squash value (Player::objectSquash) to a scale that keeps the volume: {xz, y, xz}. The height never goes below 0.2 or the object would vanish
inline Vec3 squashScale(f32 squash) {
    const f32 y = std::max(1.0f + squash, 0.2f); // const-ok: never flip or vanish
    const f32 xz = 1.0f / std::sqrt(y);
    return {xz, y, xz};
}

} // namespace mealkit::feedback
