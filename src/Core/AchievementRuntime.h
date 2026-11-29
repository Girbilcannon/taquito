#pragma once
#include "MarkerPack.h"

namespace AchievementRuntime {
// Called on the UI pass under QuickMenu's existing draw mutex. Renderer reads
// the cached state under that same mutex; it never requests/parses account data.
void Clear();
void Load(const std::vector<TacoPack::Pack>& packs);
bool Update(); // True on account/effective progress change, so contact establishes a fresh baseline.
bool OfficialHidden(const TacoPack::Style& style);
bool Hidden(const TacoPack::Marker& marker);
bool Hidden(const TacoPack::Trail& trail);
bool Activate(const TacoPack::Marker& marker);
void ResetTemporary();
// Actual confirmed/local-activation checkbox changes, captured by the preset/save path.
// A step activation never disables a mixed collection or unrelated/non-API content.
bool ApplyCompletedSelections();
struct Diagnostics {size_t linkedMarkers=0,linkedTrails=0,temporary=0,completedCategories=0;};
Diagnostics GetDiagnostics();
}
