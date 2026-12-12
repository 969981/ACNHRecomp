// The music, sound effects and characters' dialog volumes (settings: audio.music_volume, audio.effects_volume,
// audio.dialog_volume, 0..100 % of the game's own volume) and their mutes (audio.mute_music, audio.mute_effects,
// audio.mute_dialog), live. The game's audio library (aal) sorts every sound into the named groups of
// Sound/Group/GroupSetting.bagst, which main+3aa50e8 loads into SoundGroup objects; a group's volume is its float at
// +0xa0 (written there from the setting when it is >= 0). Zeroing it silences the group (checked in game: SystemBGM
// and WorldBGM at 0 leave the island without music). Once a frame each group of a changed kind is set to the game's
// volume times its own, and the game's volume goes back at 100 %. A volume the game wrote since (a value other than
// the last one set here, as when it lowers the music to fish) becomes the game's volume, so its own changes still
// count.
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>
#include <unordered_map>

#include <nx/guest.h>
#include <nx/runtime.h>

#include "acnh_types.h"
#include "config.h"
#include "mods.h"

namespace nx {

namespace {

// The groups by name, as main+3aa4630 (the lookup) walks them
struct SoundGroupMgr {
    uint8_t _unk_00[8];
    bool ready;  // the lookup finds nothing until it is set
    uint8_t _unk_09[0x17];
    sead::OffsetList groups;  // SoundGroup
};
static_assert(offsetof(SoundGroupMgr, ready) == 0x8);
static_assert(offsetof(SoundGroupMgr, groups) == 0x20);

struct SoundGroup {
    const void* vtable;
    sead::SafeString name;
    uint8_t _unk_18[0x88];
    float volume;
};
static_assert(offsetof(SoundGroup, name) == 0x8);
static_assert(offsetof(SoundGroup, volume) == 0xa0);

// GOT entry of the sound singleton, whose +0x18 is the SoundGroupMgr (main+2910f50 hands it to the lookup)
constexpr uint64_t kSoundSystem = 0x4ac3ee8;

enum Kind { kMusic, kEffects, kDialog, kNone };

// SystemBGM* and WorldBGM* are the music (the DJ, radio and audio furniture included), Dialogue* the characters' voices
// (Dialogue_Doubutsugo: the villagers' speech). Root, System and GameWorld hold groups of the other kinds: muting them
// would mute those too.
Kind kind_of(const char* name) {
    if (std::strstr(name, "BGM")) return kMusic;
    if (std::strncmp(name, "Dialogue", 8) == 0) return kDialog;
    if (!std::strcmp(name, "Root") || !std::strcmp(name, "System") || !std::strcmp(name, "GameWorld")) return kNone;
    return kEffects;
}

uint64_t g_main = 0;
struct Saved {
    float own;      // the game's volume
    float written;  // the volume last set here
};
std::unordered_map<SoundGroup*, Saved> g_saved;  // each group set to another volume than the game's

SoundGroupMgr* group_mgr() {
    const uint64_t slot = *as<uint64_t>(g_main + kSoundSystem);
    const uint64_t system = slot ? *as<uint64_t>(slot) : 0;
    return system ? *as<SoundGroupMgr*>(system + 0x18) : nullptr;
}

void frame(CPU&) {
    static uint64_t gen = ~0ull;
    static float scale[3] = {1, 1, 1};
    if (const uint64_t g = config_generation(); g != gen) {
        gen = g;
        auto get = [](const char* mute, const char* volume) {
            if (config_get_bool(mute, false)) return 0.0f;
            return std::clamp(config_get_int(volume, 100), 0, 100) / 100.0f;
        };
        scale[kMusic] = get("audio.mute_music", "audio.music_volume");
        scale[kEffects] = get("audio.mute_effects", "audio.effects_volume");
        scale[kDialog] = get("audio.mute_dialog", "audio.dialog_volume");
    }
    if (scale[kMusic] == 1 && scale[kEffects] == 1 && scale[kDialog] == 1 && g_saved.empty()) return;
    SoundGroupMgr* mgr = group_mgr();
    if (!mgr || !mgr->ready) return;
    static bool listed = false;
    if (!listed) {
        listed = true;
        std::string names;
        for (SoundGroup* group : mgr->groups.items<SoundGroup>(1024))
            names += std::string(names.empty() ? "" : ", ") + group->name.string_top;
        log("audio volume: %d sound groups: %s", mgr->groups.count, names.c_str());
    }
    for (SoundGroup* group : mgr->groups.items<SoundGroup>(1024)) {
        const Kind kind = kind_of(group->name.string_top);
        const auto saved = g_saved.find(group);
        if (kind != kNone && scale[kind] != 1) {
            Saved& v = saved != g_saved.end() ? saved->second : g_saved[group] = {group->volume, group->volume};
            if (group->volume != v.written) v.own = group->volume;
            group->volume = v.written = v.own * scale[kind];
        } else if (saved != g_saved.end()) {
            if (group->volume == saved->second.written) group->volume = saved->second.own;
            g_saved.erase(saved);
        }
    }
}

}  // namespace

void audio_mute_install(uint64_t main) {  // game.cpp, on 3.0.3
    g_main = main;
    add_frame_callback(frame);
}

}  // namespace nx
