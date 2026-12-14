// video.antialiasing = smaa: the game's own SMAA. 3.0.3's agl has it (FilterAA type 2, main+3941d70, with its shaders
// in agl_technique_pfx.sharcb and its lookup textures in main), but ships it off: env.baglfila sets enable false and
// the post effects' filter_aa is clear. The Switch 2 Edition runs an SMAA of its own in the same place (main+3c1ee00
// there, before the UI is drawn). Two detours turn 3.0.3's on: FilterAA's init makes the lookup textures, and before
// each post-effect draw the type, enable and filter_aa are set again (the env files are applied again on every scene
// change). Read at start: the textures are made once, at boot.
#include <cstdint>
#include <string>

#include <nx/guest.h>
#include <nx/runtime.h>

#include "acnh_types.h"
#include "config.h"
#include "mods.h"

namespace nx {

namespace {

constexpr uint64_t kFilterAAInit = 0x393b6e0, kPostEffectsDraw = 0x3939550;
constexpr int32_t kSmaa = 2;

void filter_aa_init(CPU& c, uint64_t address, Fn original, int) {
    as<agl::FilterAAInit>(c.x[1])->smaa_textures = true;
    call_past_detour(c, address, original);
    log("acnh: SMAA's lookup textures made");
}

void post_effects_draw(CPU& c, uint64_t address, Fn original, int) {
    auto* p = as<agl::PostEffects>(c.x[0]);
    p->aa.antialias_type = kSmaa, p->aa.enable = true, p->config->filter_aa = true;
    static bool logged = false;
    if (!logged) {
        logged = true;
        log("acnh: SMAA on (the game's own)%s", p->aa.param_988 > 0 ? "" : ", but FilterAA+0x988 is not above 0: no effect");
    }
    call_past_detour(c, address, original);
}

}  // namespace

void smaa_install(uint64_t main) {  // game.cpp, 3.0.3 only
    const char* e = config_env_override("NX_AA");
    if ((e ? std::string(e) : config_get("video.antialiasing", "off")) != "smaa") return;
    if (!set_detour(main + kFilterAAInit, filter_aa_init, 0) || !set_detour(main + kPostEffectsDraw, post_effects_draw, 0))
        log("acnh: SMAA unavailable: no function at main+%llx or main+%llx", (unsigned long long)kFilterAAInit,
            (unsigned long long)kPostEffectsDraw);
}

}  // namespace nx
