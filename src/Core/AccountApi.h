#pragma once
#include <chrono>
#include <filesystem>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace AccountApi {
enum class Phase { NoKey, Connecting, Connected, MissingPermissions, InvalidKey, Unavailable };
struct Achievement {
    bool done=false, unlocked=true;
    // Presence matters: repeated=0 is different from a non-repeatable achievement.
    std::optional<uint32_t> repeated, current, maximum;
    std::vector<uint32_t> bits;
};
struct Snapshot {
    Phase phase=Phase::NoKey;
    std::string status="No API key saved.", accountId, accountName;
    std::vector<std::string> permissions;
    std::unordered_map<uint32_t,Achievement> achievements;
    std::vector<std::string> raids;
    bool busy=false, achievementsReady=false, raidsReady=false;
    std::string achievementStatus="Not connected", raidStatus="Not connected";
    std::chrono::system_clock::time_point validatedAt{}, achievementsAt{}, raidsAt{};
    uint64_t generation=0, revision=0;
};
// Lifecycle/key changes belong to the addon thread. No networking in these calls.
// The worker owns each request and is joined on normal unload; there are no detached tasks.
void Initialize(const std::filesystem::path& directory = {});
void Shutdown();
void SetKey(std::string key); // Owned plaintext copy is erased after installing the new generation.
bool Refresh();             // Rate limited; false while busy/in cooldown or without a key.
bool CanRefresh();
std::shared_ptr<const Snapshot> GetSnapshot();
}
