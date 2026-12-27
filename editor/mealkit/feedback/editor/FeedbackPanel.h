#pragma once

#include "mealkit/editor/Panel.h"
#include "mealkit/core/Reflect.h"
#include "mealkit/data/Tables.h"
#include "mealkit/editor/UndoStack.h"
#include "mealkit/feedback/Feedback.h"

#include "mkfx/Effect.h"

#include <string>

// Feedback page of the editor [Data] window: choose feedback (sound/shake/flash/hitstop) per event kind (assets/feedback.table).
// Left shows kind names of the game event type (GameClass::EventType), right the feedback rows of the selected kind (multiple rows per kind like "Fall.local").
// The [Effects] page picks particle effects (assets/effects/<name>.fx) and edits values (autosaved together, [Preview Effect]).
// Edits are saved after 0.3 s and the game's feedback::Player rereads the file so they show immediately during play. [Preview] fires one right now.
namespace mealkit::editor {

class FeedbackPanel : public FeedbackApi {
public:
    void setProjectDirectory(const std::string& directory) override;
    // Game event type (GameModule::eventType, nullptr before unloading the DLL)
    void setEventType(const reflect::TypeInfo* type) override { m_eventType = type; }
    void update(f64 dt) override; // autosave, every frame
    void drawContent(feedback::Player* player, Vec3 previewAt) override;
    bool canStep(bool back) const override { return m_undo.canStep(back); } // reactions; effect files autosave without undo
    void step(bool back) override;
    void drawEffects(feedback::Player* player, Vec3 previewAt) override; // [Data] page
    bool canStepEffect(bool back) const override { return m_effectUndo.canStep(back); }
    void stepEffect(bool back) override;
    void selectEffect(const std::string& name) override { loadEffect(name); } // asset browser double-click on effects/<name>.fx
    void reload() override { load(); } // game.feedback was saved elsewhere (the [Text] window)

private:
    void load();
    void save();
    void loadEffect(const std::string& name);
    void saveEffect();
    bool drawEmitter(mkfx::Emitter& emitter); // its fields; emitters, parameters and curves are edited in MkFx
    void pollFiles(); // rereads what another tool changed (MkFx renames an effect in game.feedback too): the next autosave would undo it

    std::string m_path;
    unsigned long long m_fileTime = 0, m_effectTime = 0; // write times of game.feedback and the selected effect as last read or saved
    f64 m_pollTimer = 0.0;
    const reflect::TypeInfo* m_eventType = nullptr;
    data::TableData m_table;
    std::string m_selectedKind;
    bool m_dirty = false;
    UndoStack<data::TableText> m_undo;
    f64 m_saveTimer = 0.0;
    std::string m_status;
    char m_suffix[32] = "local";
    // Particle effect editing (assets/effects)
    std::string m_effectsDir;
    std::string m_effectName; // selected effect (empty = none)
    mkfx::Effect m_effect;
    int m_emitter = 0;     // whose fields are shown
    bool m_effectDirty = false;
    UndoStack<std::string> m_effectUndo; // the file text
    char m_newEffect[48] = "spark";
};

} // namespace mealkit::editor
