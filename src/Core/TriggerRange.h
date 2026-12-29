#pragma once
#include <algorithm>
#include <cmath>

namespace TriggerRange {
constexpr unsigned TriggerColor=0xc8ffe273u, InfoColor=0xc88df271u; // ImGui IM_COL32 order.
constexpr float Minimum=.25f, Maximum=3.0f, Default=1.0f;
struct Options {
    bool world=false, map=false, mini=false;
    float multiplier=Default,infoMultiplier=Default;
    bool includeAlternatives=false;
};
inline float Clamp(float value) {
    return std::isfinite(value) ? std::clamp(value,Minimum,Maximum) : Default;
}
}
