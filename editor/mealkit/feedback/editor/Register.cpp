#include "mealkit/feedback/editor/FeedbackPanel.h"

#include <memory>

// Adds this module's editor panel (editor Panel.h; called from the engine build's generated createModulePanels())
namespace mealkit::editor {

void registerFeedbackPanels(PanelList& panels) {
    panels.push_back(std::make_unique<FeedbackPanel>());
}

} // namespace mealkit::editor
