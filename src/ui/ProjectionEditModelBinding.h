// LHolo - binding between the per-frame MenuModel and the persistent
// projection-edit draft.
//
// The menu model is rebuilt from scratch every rendered frame. The draft is the
// owner of what the user typed, so the controller must:
//   1. publish the draft into the model before rendering (publishToModel), and
//   2. capture the model back into the draft after rendering (captureFromModel).
//
// Keeping both directions in one place means the UI regression can drive the
// real widgets over consecutive frames and assert the exact same round trip the
// production controller performs.

#pragma once

#include "ui/LHoloMenu.h"
#include "ui/ProjectionEditDraft.h"

namespace lholo::ui {

// Copies the draft's values into the per-frame model. Deliberately does NOT
// allocate or replace model.editDraft: the controller owns that shared_ptr and
// this runs on every rendered frame, so a fresh copy here would be a per-frame
// heap allocation in the UI path for no benefit.
inline void publishToModel(ProjectionEditDraft const& draft, MenuModel& model) {
    model.editX = draft.x;
    model.editY = draft.y;
    model.editZ = draft.z;
    model.editBlockName = draft.blockName;
    model.editReplaceFrom = draft.replaceFrom;
}

inline void captureFromModel(MenuModel const& model, ProjectionEditDraft& draft) {
    draft.x = model.editX;
    draft.y = model.editY;
    draft.z = model.editZ;
    draft.blockName = model.editBlockName;
    draft.replaceFrom = model.editReplaceFrom;
}

} // namespace lholo::ui
