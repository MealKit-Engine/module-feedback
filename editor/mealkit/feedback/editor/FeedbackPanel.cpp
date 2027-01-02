#include "mealkit/feedback/editor/FeedbackPanel.h"

#include "mealkit/editor/FieldEditor.h"
#include "mealkit/editor/ImGuiLayer.h"
#include "mealkit/editor/Strings.h"
#include "mealkit/feedback/Feedback.h"
#include "mealkit/platform/Paths.h"

#include <algorithm>
#include <cstring>

#include <imgui.h>

namespace mealkit::editor {
namespace {

// "Fall", "Fall.local" → "Fall"
std::string kindOf(const std::string& rowId) {
    const size_t dot = rowId.find('.');
    return dot == std::string::npos ? rowId : rowId.substr(0, dot);
}

const char* kindName(const reflect::ValueInfo& v) {
    switch (v.kind) {
    case reflect::Kind::Float: return "f32";
    case reflect::Kind::Vec3: return "Vec3";
    case reflect::Kind::Int:
    case reflect::Kind::UInt: return v.enumNames.empty() ? "int" : "enum";
    case reflect::Kind::Bool: return "bool";
    default: return "";
    }
}

} // namespace

void FeedbackPanel::setProjectDirectory(const std::string& directory) {
    m_path = directory + MEALKIT_SEP "assets" MEALKIT_SEP + feedback::kFeedbackFile;
    m_effectsDir = directory + MEALKIT_SEP "assets" MEALKIT_SEP + feedback::kEffectFolder;
    m_effectName.clear();
    load();
}

void FeedbackPanel::load() {
    std::string warnings;
    m_table = {};
    m_table.rowType = &reflect::typeOf<feedback::Reaction>();
    std::string source;
    m_fileTime = fileWriteTime(m_path);
    if (fileExists(m_path) && readTextFile(m_path, source)) {
        std::vector<std::string> names, errors;
        std::vector<feedback::Reaction> reactions;
        feedback::readFeedback(source, m_path, names, reactions, errors);
        for (const std::string& e : errors) warnings += e + "\n";
        data::TableText text;
        for (size_t i = 0; i < names.size(); ++i) {
            text.ids.push_back(names[i]);
            text.rows.emplace_back();
            reflect::toText(reflect::typeOf<feedback::Reaction>(), &reactions[i], text.rows.back());
        }
        data::tableFromText(*m_table.rowType, text, m_table, &warnings);
    }
    m_dirty = false;
    m_status = warnings;
    data::TableText now;
    data::tableToText(m_table, now);
    m_undo.reset(std::move(now));
}

void FeedbackPanel::step(bool back) {
    data::TableText text;
    if (!m_table.rowType || !m_undo.step(back, text)) return;
    const reflect::TypeInfo* rowType = m_table.rowType;
    m_table = {};
    std::string warnings;
    data::tableFromText(*rowType, text, m_table, &warnings);
    m_dirty = true;
}

void FeedbackPanel::save() {
    createDirectories(parentDirectory(m_path));
    data::TableText text;
    data::tableToText(m_table, text);
    std::vector<feedback::Reaction> reactions(text.ids.size());
    for (size_t i = 0; i < text.ids.size(); ++i) reflect::fromText(reflect::typeOf<feedback::Reaction>(), &reactions[i], text.rows[i]);
    m_status = writeTextFile(m_path, feedback::writeFeedback(text.ids, reactions)) ? trf("Saved %s", "assets\\game.feedback")
                                                                                     : trf("Could not save %s", m_path.c_str());
    m_dirty = false;
    m_fileTime = fileWriteTime(m_path);
}

void FeedbackPanel::loadEffect(const std::string& name) {
    m_effectName = name;
    m_effect = {};
    m_effectDirty = false;
    std::string error;
    const std::string path = m_effectsDir + MEALKIT_SEP + name + ".fx";
    m_effectTime = fileWriteTime(path);
    std::string source;
    std::vector<mkfx::Problem> problems;
    if (fileExists(path) && readTextFile(path, source)) mkfx::parse(source, m_effect, &problems);
    m_status.clear();
    for (const mkfx::Problem& p : problems) m_status += name + ".fx(" + std::to_string(p.line) + "): " + p.message + "\n";
    m_effectUndo.reset(mkfx::write(m_effect));
}

void FeedbackPanel::stepEffect(bool back) {
    std::string text;
    if (m_effectName.empty() || !m_effectUndo.step(back, text)) return;
    mkfx::parse(text, m_effect);
    m_effectDirty = true;
}

void FeedbackPanel::saveEffect() {
    m_effectDirty = false;
    if (m_effectName.empty()) return;
    createDirectories(m_effectsDir);
    const std::string path = m_effectsDir + MEALKIT_SEP + m_effectName + ".fx";
    if (!writeTextFile(path, mkfx::write(m_effect))) // an effect of format 1 becomes format 2 here
        m_status = trf("Could not save %s", path.c_str());
    m_effectTime = fileWriteTime(path);
}

void FeedbackPanel::pollFiles() {
    if (!m_path.empty() && !m_dirty && fileWriteTime(m_path) != m_fileTime) load();
    if (m_effectName.empty() || m_effectDirty) return;
    const unsigned long long time = fileWriteTime(m_effectsDir + MEALKIT_SEP + m_effectName + ".fx");
    if (time == m_effectTime) return;
    if (time) loadEffect(std::string(m_effectName));
    else m_effectName.clear(); // renamed or deleted: an edit here would bring the old file back
}

// The fields of one emitter: numbers as sliders, curves and colors over life as the text of the file
bool FeedbackPanel::drawEmitter(mkfx::Emitter& emitter) {
    bool changed = false;
    const char* group = nullptr;
    bool open = true;
    for (const mkfx::Field& f : mkfx::fields()) {
        if (!mkfx::shown(emitter, f) || (!matchesFieldFilter(tr(f.label)) && !matchesFieldFilter(f.key))) continue;
        if (!group || std::strcmp(group, f.group) != 0) {
            group = f.group;
            open = sectionHeader(tr(group), ImGuiTreeNodeFlags_DefaultOpen);
        }
        if (!open) continue;
        ImGui::PushID(f.key);
        void* p = mkfx::at(emitter, f);
        const std::string label = propertyRow(tr(f.label), tr(f.tooltip));
        if (f.kind == mkfx::Kind::UInt || f.kind == mkfx::Kind::Float || f.kind == mkfx::Kind::Choice) limitNextWidth(10.0f);
        switch (f.kind) {
        case mkfx::Kind::UInt: {
            int v = static_cast<int>(*static_cast<u32*>(p));
            if (ImGui::DragInt(label.c_str(), &v, 1.0f, 0, static_cast<int>(mkfx::kMaxCount))) *static_cast<u32*>(p) = static_cast<u32>(std::max(v, 0)), changed = true;
            break;
        }
        case mkfx::Kind::Float: changed |= ImGui::DragFloat(label.c_str(), static_cast<f32*>(p), (f.hi - f.lo) * 0.002f, 0.0f, 0.0f, "%.3g"); break;
        case mkfx::Kind::Vec3: changed |= ImGui::DragFloat3(label.c_str(), &static_cast<mkfx::Vec3*>(p)->x, 0.01f, 0.0f, 0.0f, "%.2f"); break;
        case mkfx::Kind::Choice: {
            u32& v = *static_cast<u32*>(p);
            if (beginCombo(label.c_str(), f.choices[std::min<size_t>(v, f.choices.size() - 1)])) {
                for (u32 i = 0; i < f.choices.size(); ++i)
                    if (ImGui::Selectable(f.choices[i], i == v)) v = i, changed = true;
                ImGui::EndCombo();
            }
            break;
        }
        case mkfx::Kind::Text:
        case mkfx::Kind::Bursts:
        case mkfx::Kind::Colliders:
        case mkfx::Kind::Curve:
        case mkfx::Kind::Gradient: {
            char text[512];
            const std::string now = mkfx::formatValue(emitter, f);
            const size_t length = std::min(now.size(), sizeof(text) - 1);
            std::memcpy(text, now.data(), length);
            text[length] = 0;
            if (now.size() >= sizeof(text)) ImGui::TextDisabled("%s", tr("too long to edit here, use MkFx"));
            else if (ImGui::InputText(label.c_str(), text, sizeof(text), ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) {
                if (mkfx::parseValue(emitter, f, text)) changed |= mkfx::formatValue(emitter, f) != now;
                else m_status = trf("'%s' is not a value for %s", text, tr(f.label));
            }
            break;
        }
        case mkfx::Kind::Graph: { // made in MkFx, saved as it is here
            const size_t nodes = static_cast<const mkfx::Graph*>(p)->nodes.size();
            ImGui::TextDisabled("%s", nodes ? trf("%d nodes, edit them in MkFx", static_cast<int>(nodes)).c_str() : tr("none, make one in MkFx"));
            break;
        }
        }
        ImGui::PopID();
    }
    return changed;
}

// [Effects] section: pick/create effect files, edit values, preview (the effect column of feedback rows uses this name)
void FeedbackPanel::drawEffects(feedback::Player* player, Vec3 previewAt) {
    std::vector<std::string> names;
    for (const std::string& file : listFiles(m_effectsDir, ".fx")) names.push_back(file.substr(0, file.size() - 3));
    ImGui::SetNextItemWidth(200.0f);
    if (beginCombo("##effect", m_effectName.empty() ? tr("(choose an effect)") : m_effectName.c_str())) {
        for (const std::string& n : names)
            if (ImGui::Selectable(n.c_str(), n == m_effectName)) {
                if (m_effectDirty) saveEffect();
                loadEffect(n);
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!player || m_effectName.empty());
    if (iconButton(icon::kPlay, iconTip(tr("Preview Effect"), m_effectName.empty() ? tr("Choose an effect first") : tr("Plays it in the scene view")).c_str()) && player) {
        if (m_effectDirty) saveEffect();
        player->reload();
        player->playEffect(m_effectName, previewAt);
    }
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(140.0f);
    ImGui::InputTextWithHint("##newEffect", tr("Name of a new effect"), m_newEffect, sizeof(m_newEffect));
    ImGui::SameLine();
    if (iconButton(icon::kAdd, iconTip(tr("New Effect"), tr("Makes an effect with the name on the left")).c_str())) {
        const std::string name = m_newEffect;
        if (!data::validRowId(name) || std::find(names.begin(), names.end(), name) != names.end()) {
            m_status = trf("'%s' cannot be an effect name (letters, digits, _ - . and unique)", name.c_str());
        } else {
            if (m_effectDirty) saveEffect();
            m_effectName = name;
            m_effect = {};
            saveEffect();
            m_effectUndo.reset(mkfx::write(m_effect));
        }
    }
    if (!m_effectName.empty()) {
        ImGui::TextDisabled("%s", trf("Use it in a reaction's effect column: %s", m_effectName.c_str()).c_str());
        ImGui::PushID("effect");
        std::vector<mkfx::Emitter>& emitters = m_effect.emitters;
        m_emitter = std::clamp(m_emitter, 0, std::max(static_cast<int>(emitters.size()) - 1, 0));
        if (emitters.size() > 1 && beginCombo(propertyRow(tr("Emitter")).c_str(), emitters[static_cast<size_t>(m_emitter)].name.c_str())) {
            for (int i = 0; i < static_cast<int>(emitters.size()); ++i)
                if (ImGui::Selectable(emitters[static_cast<size_t>(i)].name.c_str(), i == m_emitter)) m_emitter = i;
            ImGui::EndCombo();
        }
        if (!emitters.empty() && drawEmitter(emitters[static_cast<size_t>(m_emitter)])) {
            m_effectDirty = true;
            m_effectUndo.mark();
        }
        m_effectUndo.settle(ImGui::IsAnyItemActive(), [this] { return mkfx::write(m_effect); });
        ImGui::PopID();
    }
}

void FeedbackPanel::update(f64 dt) {
    m_pollTimer += dt;
    if (m_pollTimer >= 0.5) {
        m_pollTimer = 0.0;
        pollFiles();
    }
    if (m_dirty || m_effectDirty) { // while editing, save at most once every 0.3 s (the game rereads it so it shows immediately)
        m_saveTimer += dt;
        if (m_saveTimer >= 0.3) {
            if (m_dirty) save();
            if (m_effectDirty) saveEffect();
            m_saveTimer = 0.0;
        }
    }
}

void FeedbackPanel::drawContent(feedback::Player* player, Vec3 previewAt) {
    if (m_path.empty()) return;

    // ---- Left: event kinds (the first named enum of the game event type + names only in the table)
    std::vector<std::string> kinds;
    const reflect::FieldInfo* kindField = nullptr;
    if (m_eventType)
        for (const reflect::FieldInfo& f : m_eventType->fields)
            if (!f.value->enumNames.empty()) {
                kindField = &f;
                kinds = f.value->enumNames;
                break;
            }
    for (const std::string& id : m_table.ids)
        if (std::find(kinds.begin(), kinds.end(), kindOf(id)) == kinds.end()) kinds.push_back(kindOf(id));
    if (m_selectedKind.empty() && !kinds.empty()) m_selectedKind = kinds[0];

    ImGui::BeginChild("##kinds", ImVec2(ImGui::GetFontSize() * 12.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX); // drag the right edge to widen
    if (!m_eventType) ImGui::TextDisabled("%s", tr("Event type appears when the game code is loaded (EventType)."));
    for (const std::string& k : kinds) {
        u32 rows = 0;
        for (const std::string& id : m_table.ids) rows += kindOf(id) == k ? 1u : 0u;
        const std::string label = k + (rows ? "  (" + std::to_string(rows) + ")" : std::string());
        if (ImGui::Selectable(label.c_str(), k == m_selectedKind)) m_selectedKind = k;
    }
    ImGui::EndChild();
    ImGui::SameLine();

    // ---- Right: feedback rows of the selected kind
    ImGui::BeginChild("##rows");
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(m_selectedKind.c_str());
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tr("Saved automatically; a playing game picks the change up at once."));
    ImGui::SameLine();
    ImGui::BeginDisabled(!player);
    if (iconButton(icon::kPlay, iconTip(tr("Preview"), tr("Plays every reaction of this event in the scene view")).c_str()) && player) {
        if (m_dirty) save();
        player->reload();
        for (const std::string& id : m_table.ids)
            if (kindOf(id) == m_selectedKind) player->preview(id, previewAt);
    }
    ImGui::EndDisabled();
    if (m_eventType) { // event fields selectable in feedback values
        std::string fields;
        for (const reflect::FieldInfo& f : m_eventType->fields) {
            if (&f == kindField || !*kindName(*f.value)) continue;
            fields += (fields.empty() ? "" : ", ") + std::string(f.name) + " (" + kindName(*f.value) + ")";
        }
        ImGui::TextDisabled("%s", trf("Event fields: %s", fields.c_str()).c_str());
    }
    if (!m_status.empty()) ImGui::TextDisabled("%s", m_status.c_str());
    ImGui::Separator();

    int remove = -1;
    for (size_t i = 0; i < m_table.ids.size(); ++i) {
        if (kindOf(m_table.ids[i]) != m_selectedKind) continue;
        ImGui::PushID(static_cast<int>(i));
        const bool openRow = sectionHeader(m_table.ids[i].c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        const f32 buttonWidth = ImGui::GetFrameHeight();
        ImGui::SameLine(std::max(ImGui::GetContentRegionMax().x - buttonWidth, buttonWidth));
        if (iconButton(icon::kTrash, tr("Delete"))) remove = static_cast<int>(i);
        if (openRow) {
            ImGui::PushItemWidth(-ImGui::GetContentRegionAvail().x * 0.5f);
            if (drawFields(*m_table.rowType, m_table.rows[i].data())) {
                m_dirty = true;
                m_undo.mark();
            }
            ImGui::PopItemWidth();
        }
        ImGui::PopID();
    }
    if (remove >= 0) {
        m_table.ids.erase(m_table.ids.begin() + remove);
        m_table.rows.erase(m_table.rows.begin() + remove);
        m_dirty = true;
        m_undo.mark();
    }
    ImGui::Separator();
    if (iconButton(icon::kAdd, iconTip(tr("Add Reaction"), tr("One more reaction to this event: sound, shake, flash, particles")).c_str()) && !m_selectedKind.empty()) {
        // The first row is the kind name as is, then "kind.suffix" (e.g. Fall.local)
        std::string id = m_selectedKind;
        if (std::find(m_table.ids.begin(), m_table.ids.end(), id) != m_table.ids.end()) id += std::string(".") + m_suffix;
        if (!data::validRowId(id) || std::find(m_table.ids.begin(), m_table.ids.end(), id) != m_table.ids.end()) {
            m_status = trf("'%s' cannot be a row id (letters, digits, _ - . and unique in the table)", id.c_str());
        } else {
            m_table.ids.push_back(id);
            m_table.rows.emplace_back(*m_table.rowType);
            m_dirty = true;
            m_undo.mark();
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100.0f);
    ImGui::InputText(tr("suffix for more rows"), m_suffix, sizeof(m_suffix));
    ImGui::EndChild();
    m_undo.settle(ImGui::IsAnyItemActive(), [this] {
        data::TableText now;
        data::tableToText(m_table, now);
        return now;
    });
}

} // namespace mealkit::editor
