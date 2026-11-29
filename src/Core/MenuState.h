#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <cstdint>

namespace MenuState {
void Initialize(const std::filesystem::path& directory);
void Shutdown();
void Tick();
// The same pack/category identity is used in floating and drawer windows.
class PackScope {
    std::string previous_;
public:
    explicit PackScope(const std::filesystem::path& pack);
    ~PackScope();
    PackScope(const PackScope&)=delete;
    PackScope& operator=(const PackScope&)=delete;
};
std::optional<bool> Expanded(const std::string& category);
void Observe(const std::string& category,bool expanded);
// Restore over the first few rendered frames, allowing auto-fit content to settle.
std::optional<float> BeginView(uint32_t window,int frame,bool ready);
void EndView(float scroll);
std::string Status();
}
