// agl, the engine's graphics library
#pragma once

#include <cstddef>
#include <cstdint>

#include "sead.h"

namespace agl {

// A texture's description. The DepthOfField draw (main+3834ac0) takes a target's size from it (main+3836574,
// main+3836588).
struct TextureData {
    uint8_t _unk_0[0x30];
    uint16_t width;
    uint16_t height;
    uint8_t _unk_34[0x1c];
    uint32_t texture_id;  // its slot in the game's texture pool (runtime dump: that slot's registration)
};
static_assert(offsetof(TextureData, width) == 0x30);
static_assert(offsetof(TextureData, height) == 0x32);
static_assert(offsetof(TextureData, texture_id) == 0x50);

// The DepthOfField draw's third argument (x27 there): the scene it blurs.
struct DepthOfFieldInput {
    uint8_t _unk_0[0x8];
    TextureData* color;  // the full-size scene colour (main+3836570)
};
static_assert(offsetof(DepthOfFieldInput, color) == 0x8);

// The post effects' anti-aliasing (constructor main+393a6b0). Its parameters come from Env/GameEnv.szs >
// env.baglfila, which 3.0.3 ships with enable false and antialias_type 0.
struct FilterAA {
    uint8_t _unk_0[0x730];
    int32_t antialias_type;  // 0 FXAA, 1 reduce, 2 SMAA (main+393e8a0's switch)
    uint8_t _unk_734[0x1c];
    bool enable;
    uint8_t _unk_751[0x237];
    float param_988;  // a parameter that must be above 0: the draw (main+3939550) and SMAA (main+3941d70) check it
};
static_assert(offsetof(FilterAA, antialias_type) == 0x730);
static_assert(offsetof(FilterAA, enable) == 0x750);
static_assert(offsetof(FilterAA, param_988) == 0x988);

// What FilterAA's init (main+393b6e0) is given, on its caller's stack (main+3937394).
struct FilterAAInit {
    uint32_t count;
    uint8_t _unk_4[0x8];
    bool smaa_textures;  // SMAA's area (160x560) and search (64x16) lookup textures are made only if set
};
static_assert(offsetof(FilterAAInit, smaa_textures) == 0xc);

// The post effects' settings: the draw runs FilterAA only when filter_aa is set (main+3939550). The name is the CRC32
// of the parameter's hash at +0x980 (constructor main+3946bb0).
struct PostEffectsConfig {
    uint8_t _unk_0[0x990];
    bool filter_aa;
};
static_assert(offsetof(PostEffectsConfig, filter_aa) == 0x990);

// The 3D layer's post effects (setup main+3937090, draw main+3939550).
struct PostEffects {
    uint8_t _unk_0[0x8];
    PostEffectsConfig* config;
    uint8_t _unk_10[0x498];
    FilterAA aa;
};
static_assert(offsetof(PostEffects, config) == 0x8);
static_assert(offsetof(PostEffects, aa) == 0x4a8);

}  // namespace agl

namespace agl::lyr {

struct Layer {
    uint8_t _unk_0[0x78];
    sead::LookAtCamera* camera;
    sead::PerspectiveProjection* projection;  // a 3D layer's; the 2D ones' is not one
};
static_assert(offsetof(Layer, projection) == 0x80);

// Its layers are c3D_Main, c2D_Back, c3D_UI, c2D_Main, c2D_Post, c2D_Debug.
struct Renderer {
    uint8_t _unk_0[0x20];
    int32_t layer_capacity;
    uint8_t _pad_24[0x4];
    Layer** layers;
};
static_assert(offsetof(Renderer, layer_capacity) == 0x20);
static_assert(offsetof(Renderer, layers) == 0x28);

}  // namespace agl::lyr
