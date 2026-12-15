// Online play from outside the game (Discord): the player's session read each frame for runtime/src/online_join.h, and
// our flows (games/acnh/eventflow/PH_Online.evfl) started from code, as the game starts its own system flows.
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>

#include <nx/guest.h>
#include <nx/runtime.h>

#include "acnh_types.h"
#include "config.h"
#include "hle_ldn.h"
#include "mods.h"
#include "online_flows.h"
#include "online_join.h"
#include "rustendo.h"

namespace nx {

void discord_presence_hemisphere(int hemisphere);  // discord_presence.cpp: -1 not known yet, 0 north, 1 south

namespace {

constexpr uint64_t kActorMgr = 0x4b93e08;    // ActorMgr*
constexpr uint64_t kSpawnActor = 0x6402e0;   // u32 ActorMgr::spawn(manager, params, 0, 1)
constexpr uint32_t kFlowLauncher = 0x37;     // the system flow launcher's actor profile
constexpr uint64_t kFixedSafeString128 = 0x47fc708;  // sead::FixedSafeString<128>'s vtable
constexpr uint64_t kKeyboardMgr = 0x5639190;  // SoftwareKeyboardMgr*
constexpr uint64_t kNet = 0x527d558;          // NetSingleton*
constexpr uint64_t kEnv = 0x4ca7238;          // Env*
constexpr uint64_t kGrowUpHold = 0x59ed670;  // GrowUpHold*: the selector's first check (growup_selector)
constexpr uint64_t kGateOpen = 0x4ac1240;     // a pointer to the gate's flags: +8 bit 0 set once OpenVillageGate ran
// The Dodo Code of the session hosted or searched: 'XXXXX' until the gate opens (main+1c4c290), then the server's code
// (main+1c54ad0); a search copies the code searched in (main+1c4c4e0). The message tag that shows it reads it here
// (main+1acc990).
constexpr uint64_t kDodoCode = 0x526d370;     // sead::WBufferedSafeString
constexpr uint64_t kStageName = 0x54cdaf8;    // sead::SafeString
constexpr uint64_t kStageHash = 0x54cdaf0;    // u32, of the stage's name
constexpr uint64_t kControlLocks = 0x4ca4ab8;  // game::PlayerControlLockMgr*
constexpr uint64_t kIsPlayerLocked = 0x9738a0;  // bool isPlayerLocked(u8* player, 0)
// The GrowUp selector, bool(this): starts System_GrowUp/<InGame, AfterNet, NewGame, Continue or Title>
constexpr uint64_t kGrowUpSelector = 0x61b680;
constexpr uint64_t kGrowUpMode = 0x4bd0220;  // +4: 2 New Game, 3 Continue, as the title chose
constexpr uint32_t kAfterNetStages[] = {0x55b5d9de, 0xd0e53f94};  // the stage hashes the selector takes AfterNet for

uint64_t g_main;

uint64_t main_base() { return g_main; }

template <typename T>
T* global(uint64_t offset) {
    return *as<T*>(main_base() + offset);
}

// A call into the game from the frame callback: the registers back as they were after it, as mods.cpp's host_call
// leaves them for the instruction the game was at
uint64_t guest_call(CPU& c, uint64_t offset, std::initializer_list<uint64_t> args) {
    const CPU saved = c;
    int k = 0;
    for (uint64_t a : args) c.x[k++] = a;
    call(c, main_base() + offset);
    const uint64_t result = c.x[0];
    std::memcpy(c.x, saved.x, sizeof c.x);
    std::memcpy(c.v, saved.v, sizeof c.v);
    c.nf = saved.nf, c.zf = saved.zf, c.cf = saved.cf, c.vf = saved.vf;
    return result;
}

std::string stage_name() {
    const char* name = as<sead::SafeString>(main_base() + kStageName)->string_top;
    return name ? name : "";
}

void launch_system_flow(CPU& c, const char* file_entry) {
    static uint64_t block = kernel_alloc(sizeof(acnh::SystemFlowLauncherParams));  // reused: the spawn copies it
    auto* p = as<acnh::SystemFlowLauncherParams>(block);
    *p = {};
    p->profile = kFlowLauncher;
    p->_unk_14 = 1.0f;
    p->_unk_1c = 1;
    p->flow.vtable = as<void>(main_base() + kFixedSafeString128);
    p->flow.string_top = p->flow.buffer;
    p->flow.capacity = sizeof p->flow.buffer;
    std::strncpy(p->flow.buffer, file_entry, sizeof p->flow.buffer - 1);
    p->_unk_c8 = 7;
    const uint64_t manager = *as<uint64_t>(main_base() + kActorMgr);
    const uint32_t actor = uint32_t(guest_call(c, kSpawnActor, {manager, block, 0, 1}));
    log("online: started %s (actor %x)", file_entry, actor);
}

bool set_search_text(const std::u16string& code) {
    auto* keyboard = global<acnh::SoftwareKeyboardMgr>(kKeyboardMgr);
    sead::WBufferedSafeString* text = keyboard && keyboard->data ? &keyboard->data->text : nullptr;
    if (!text || !text->string_top || text->capacity <= int32_t(code.size())) return false;
    std::memcpy(text->string_top, code.data(), code.size() * 2);
    text->string_top[code.size()] = 0;
    return true;
}

OnlineHost read_host() {
    OnlineHost h;
    const auto* net = global<acnh::NetSingleton>(kNet);
    if (!net || !net->manager || !net->session || (net->online & ~1u) != 2) return h;
    const auto* gate = global<uint8_t>(kGateOpen);
    h.visiting = net->manager->phase == 0x10;
    h.hosting = net->manager->hosting == 1 && gate && (gate[8] & 1);
    h.gate = int(net->manager->gate);
    h.members = net->session->player_count;
    // 8, or 12 in a Switch 2 Edition session: where the game keeps that choice is not known, so more than 8 tells it
    h.max = h.members > 8 ? 12 : 8;
    const auto* code = as<sead::WBufferedSafeString>(main_base() + kDodoCode);
    if ((h.hosting || h.visiting) && code->string_top)
        for (int k = 0; k < code->capacity - 1 && code->string_top[k]; k++) h.code += char(code->string_top[k]);
    if (h.code == "XXXXX") h.code.clear();
    return h;
}

std::u16string wide(const std::string& code) { return std::u16string(code.begin(), code.end()); }

// Whether the player is on their island with nothing going on, as the game's own menus wait for: no player is held
// by a talk, an event or a menu (modkit's acnh/screen.luau asks the same before it opens one)
bool free_on_island(CPU& c) {
    if (stage_name() != "MainField" || !global<void>(kControlLocks)) return false;
    for (uint8_t player = 0; player < 8; player++)
        if (guest_call(c, kIsPlayerLocked, {uint64_t(&player), 0}) & 1) return false;
    return true;
}

void join_from_island(CPU& c, const OnlineHost& h) {
    if (!online_join_pending() || !online_flows_served()) return;  // not served: PH_Online would not be there
    if (join_busy(h, ldn_net_up())) {
        online_take_join();
        log("online: a join came while %s: left alone", h.hosting    ? "the gate is open"
                                                        : h.visiting ? "on another island"
                                                                     : "in Local Play");
        return;
    }
    static bool told = false;
    if (!free_on_island(c)) {  // it waits for the player
        if (!std::exchange(told, true)) log("online: a join waits for the player to be free on their island");
        return;
    }
    told = false;
    const std::optional<std::string> code = online_take_join();
    if (code && set_search_text(wide(*code))) launch_system_flow(c, "PH_Online/JoinFromIsland");
}

// Once per boot, 2 s after the player's own island is up: a gate the player closes later stays closed
void auto_open(CPU& c, const OnlineHost& h) {
    static bool done = false;
    static std::chrono::steady_clock::time_point since{};
    if (done) return;
    if (!config_get_int("online.auto_open", 0) || join_busy(h, ldn_net_up()) || online_join_pending() ||
        !online_flows_served() || !rustendo::online_services_active() || !free_on_island(c)) {
        since = {};
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (since == std::chrono::steady_clock::time_point{}) since = now;
    if (now - since < std::chrono::seconds(2)) return;
    done = true;
    launch_system_flow(c, "PH_Online/OpenGate");
}

// NX_ONLINE_JOIN=<Dodo Code>[@<seconds>]: a join as Discord would post it, at boot or that long after, for trying the
// join paths without Discord
std::string g_test_join;
std::chrono::steady_clock::time_point g_test_join_at;

void frame(CPU& c) {
    if (!g_test_join.empty() && std::chrono::steady_clock::now() >= g_test_join_at)
        online_post_join(std::exchange(g_test_join, {}));
    static OnlineHost last;
    const OnlineHost h = read_host();
    if (h.hosting != last.hosting || h.visiting != last.visiting || h.members != last.members || h.code != last.code)
        log("online: %s, gate %d, %d of %d players, code '%s'", h.hosting ? "hosting" : h.visiting ? "visiting" : "home",
            h.gate, h.members, h.max, h.code.c_str());
    last = h;
    online_publish_host(h);
    // The save is read in Boot: until then Env holds the game's defaults (north)
    const std::string stage = stage_name();
    const auto* env = global<acnh::Env>(kEnv);
    discord_presence_hemisphere(env && stage != "InvalidStage" && stage != "Boot" ? int(env->hemisphere) : -1);
    join_from_island(c, h);
    auto_open(c, h);
}

// The selector (main+61b680) first launches nothing when the name at +0x338 (through [main+59ed668]'s vtable +0x18)
// hashes to 0x758f7eaf and byte +0x782 of the object at +0x330 is set. Only the byte is read here: while it is set
// the selector is left to itself, and a join waits for the island.
struct GrowUpHold {
    uint8_t unknown[0x330];
    const uint8_t* state;
};
static_assert(offsetof(GrowUpHold, state) == 0x330);

// Continue on the title with a join waiting: our JoinFromTitle in place of System_GrowUp/Continue, so the player's own
// island never loads first. The other entries the selector picks are left to it, in its order.
void growup_selector(CPU& c, uint64_t address, Fn original, int) {
    const auto* hold = global<GrowUpHold>(kGrowUpHold);
    if ((hold && hold->state && hold->state[0x782]) || !online_flows_served())
        return call_past_detour(c, address, original);
    const auto* locks = global<uint8_t>(kControlLocks);
    const uint32_t stage = *as<uint32_t>(main_base() + kStageHash);
    const auto* mode = global<uint32_t>(kGrowUpMode);
    const bool cont = !(locks && (locks[0x780] & 1)) && stage != kAfterNetStages[0] && stage != kAfterNetStages[1] &&
                      mode && mode[1] == 3;
    if (cont && online_join_pending()) {
        const std::optional<std::string> code = online_take_join();
        if (code && set_search_text(wide(*code))) {
            launch_system_flow(c, "PH_Online/JoinFromTitle");
            c.x[0] = 0;
            return;
        }
    }
    call_past_detour(c, address, original);
}

}  // namespace

void online_install(uint64_t main) {  // game.cpp, on 3.0.3
    g_main = main;
    add_frame_callback(frame);
    if (!set_detour(main + kGrowUpSelector, growup_selector, 0))
        log("online: the GrowUp selector can't be hooked: a join from Discord waits for the island");
    if (const char* test = std::getenv("NX_ONLINE_JOIN"); test && *test) {
        const std::string spec = test;
        const size_t at = spec.find('@');
        g_test_join = spec.substr(0, at);
        g_test_join_at = std::chrono::steady_clock::now() +
                         std::chrono::seconds(at == std::string::npos ? 0 : std::atoi(spec.c_str() + at + 1));
    }
}

}  // namespace nx
