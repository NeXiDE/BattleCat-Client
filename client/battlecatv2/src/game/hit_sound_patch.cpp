#include "game/hit_sound_patch.h"
#include <Windows.h>
#include <array>
#include <cstdint>
#include "crc/bootstrap.h"
#include "crc/memory.h"
#include "hook/protected.h"
#include "log/logger.h"
#include "str/str.h"

namespace bc::Game {

namespace {

// The game plays the hit sound of a bullet as soon as the shot hits on this client. When the server confirms
// the damage, only damage from skills and melee gets a sound of its own. The server marks every weapon hit
// that is not a headshot as skill damage, so those hits played a second sound.

// Season 3 (main_1963)
constexpr uint32_t kDamageSoundRva = 0x117C0B0;  // Plays the sounds for damage to another player
constexpr uint32_t kFindWeaponRva = 0x23F1DC0;   // Finds a weapon in the game's content by its uid

constexpr std::array<uint8_t, 24> kDamageSoundSig{
    0x48, 0x89, 0x54, 0x24, 0x10, 0x56, 0x41, 0x55, 0x48, 0x83, 0xec, 0x78,
    0x4c, 0x8b, 0x41, 0x08, 0x48, 0x8b, 0xf1, 0x48, 0xb8, 0x24, 0xc7, 0xe9};
constexpr std::array<uint8_t, 12> kFindWeaponSig{0x48, 0x8b, 0x89, 0xa0, 0x00, 0x00, 0x00, 0xe9, 0xe4, 0xff, 0x14, 0x00};

constexpr size_t kAudioAgentOffset = 8;
constexpr size_t kAgentGameVtableOffset = 256;
constexpr size_t kGameContentOffset = 424;

constexpr size_t kDamageSourceOffset = 16;    // The uid of the weapon or skill
constexpr size_t kDamageTypeOffset = 80;      // 0 unless it is an explosion, fire or toxin
constexpr size_t kDamageCategoryOffset = 84;
constexpr int32_t kSkillCategory = 1;
constexpr int32_t kWeaponCategory = 2;

using DamageSoundFn = int64_t(__fastcall*)(uintptr_t audio, uintptr_t damage);
using GetGameFn = uintptr_t(__fastcall*)(uintptr_t agent);
using FindWeaponFn = uintptr_t(__fastcall*)(uintptr_t content, const void* uid);

DamageSoundFn g_origDamageSound = nullptr;
FindWeaponFn g_findWeapon = nullptr;

bool IsMislabeledWeaponHit(uintptr_t audio, uintptr_t damage) {
    __try {
        if (audio == 0 || damage == 0 ||
            *reinterpret_cast<const int32_t*>(damage + kDamageCategoryOffset) != kSkillCategory ||
            *reinterpret_cast<const int32_t*>(damage + kDamageTypeOffset) != 0) {
            return false;
        }
        const uintptr_t agent = *reinterpret_cast<const uintptr_t*>(audio + kAudioAgentOffset);
        if (agent == 0) return false;
        const uintptr_t vtable = *reinterpret_cast<const uintptr_t*>(agent);
        const uintptr_t game = (*reinterpret_cast<const GetGameFn*>(vtable + kAgentGameVtableOffset))(agent);
        if (game == 0) return false;
        const uintptr_t content = *reinterpret_cast<const uintptr_t*>(game + kGameContentOffset);
        return content != 0 && g_findWeapon(content, reinterpret_cast<const void*>(damage + kDamageSourceOffset)) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int64_t __fastcall HookDamageSound(uintptr_t audio, uintptr_t damage) {
    if (!IsMislabeledWeaponHit(audio, damage)) {
        return g_origDamageSound(audio, damage);
    }
    // Others read the same damage after this, so it only changes for this call.
    auto& category = *reinterpret_cast<int32_t*>(damage + kDamageCategoryOffset);
    category = kWeaponCategory;
    const int64_t result = g_origDamageSound(audio, damage);
    category = kSkillCategory;
    return result;
}

template <size_t N>
bool MatchesSig(Crc::SafeMemoryAccess& memory, uint32_t rva, const std::array<uint8_t, N>& expected) {
    std::array<uint8_t, N> actual{};
    return memory.Read(rva, actual.data(), actual.size()) && actual == expected;
}

}  // namespace

void InstallHitSoundPatch() {
    if (Crc::g_imageBase == 0 || Crc::g_repatch == nullptr) {
        Log::Message(Log::Level::Warn, "HitSound", "%s", BC_XOR("Could not turn on the double hit sound fix: tamper protection is not ready").c_str());
        return;
    }

    const uintptr_t base = Crc::g_imageBase;
    Crc::SafeMemoryAccess memory(base);
    if (!MatchesSig(memory, kDamageSoundRva, kDamageSoundSig) || !MatchesSig(memory, kFindWeaponRva, kFindWeaponSig)) {
        Log::Message(Log::Level::Warn, "HitSound", "%s", BC_XOR("The double hit sound fix is not available for this game version").c_str());
        return;
    }

    g_findWeapon = reinterpret_cast<FindWeaponFn>(base + kFindWeaponRva);
    if (!Hooking::InstallProtected(reinterpret_cast<DamageSoundFn>(base + kDamageSoundRva), &HookDamageSound, &g_origDamageSound)) {
        Log::Message(Log::Level::Warn, "HitSound", "%s", BC_XOR("Could not turn on the double hit sound fix (hook failed)").c_str());
        return;
    }
    Log::Message(Log::Level::Info, "HitSound", "%s", BC_XOR("Double hit sound fix is active").c_str());
}

}  // namespace bc::Game
