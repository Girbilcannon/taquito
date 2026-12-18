#pragma once
#include <algorithm>
#include <cmath>

// Both native maps use Mumble's UI pixels, not physical display pixels.
// Keep their calibration independent of map-open state, icon multipliers,
// world-camera projection and the optional Quick Menu map filter.
namespace MapCalibration {
enum class Source { WindowDpi, NexusFallback, InterfaceOnly, DpiDisabled };
struct Result {
    float scale=1.0f; // Screen pixels per Mumble UI pixel; includes interface size.
    Source source=Source::InterfaceOnly;
};
inline bool ValidNexusScale(float value) {
    return std::isfinite(value) && value>=.25f && value<=8.0f;
}
inline float ResolutionScale(float width,float height) {
    if(!std::isfinite(width)||!std::isfinite(height)||width<=0||height<=0)return 1.0f;
    return std::min(std::min(width,1024.0f)/1024.0f,std::min(height,768.0f)/768.0f);
}
inline Result Calibrate(float interfaceScale,float width,float height,bool useDpi,
                        float windowDpi,float nexusScale) {
    if(!std::isfinite(interfaceScale)||interfaceScale<=0)interfaceScale=1.0f;
    const float base=interfaceScale*ResolutionScale(width,height);
    if(!useDpi)return {base,Source::DpiDisabled};
    if(std::isfinite(windowDpi)&&windowDpi>=24.0f&&windowDpi<=768.0f)
        return {base*(windowDpi/96.0f),Source::WindowDpi};
    // Nexus already includes UI size, resolution and its own DPI choice.
    // Use it as a complete fallback, never as another multiplier.
    if(ValidNexusScale(nexusScale))return {nexusScale,Source::NexusFallback};
    return {base,Source::InterfaceOnly};
}
inline const char* SourceName(Source source) {
    switch(source) {
    case Source::WindowDpi:return "game window DPI";
    case Source::NexusFallback:return "Nexus fallback (window DPI unavailable)";
    case Source::DpiDisabled:return "DPI disabled";
    default:return "interface size only (DPI unavailable)";
    }
}
}
