// Point sprites at the screen scale. A vertex shader sizes gl_PointSize in the game's pixels, but Vulkan draws it in
// the target's, which nvn_ultrawide.cpp makes larger: without this a snowflake (Park_Proc's DrawSnow) shrinks by the
// render scale. Each store of a computed point size is multiplied by the support buffer's render_scale[0].x, the
// draw's target scale (1 when not scaled; nvn_sets.cpp). The translator's default store of the constant 1.0, in
// every other vertex shader, is left alone.
#include <map>
#include <set>

#include "nvn_pipeline.h"

namespace nx::nvn {

namespace {

enum : uint32_t {
    OpTypeInt = 21, OpTypeFloat = 22, OpTypePointer = 32, OpConstant = 43, OpFunction = 54, OpVariable = 59,
    OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpDecorate = 71, OpMemberDecorate = 72, OpFMul = 133,
    DecorationBuiltIn = 11, DecorationBinding = 33, DecorationDescriptorSet = 34, DecorationOffset = 35,
    BuiltInPointSize = 1, StorageUniform = 2, StorageOutput = 3,
};

struct Inst {
    size_t at;
    uint32_t op, len;
};

}  // namespace

bool patch_point_size_scale(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    if (in.size() < 5) return false;
    std::vector<Inst> insts;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    uint32_t bound = in[3], f32 = 0, i32 = 0, ptr_f32 = 0, block = 0, member = 0, point_var = 0;
    std::map<uint32_t, uint32_t> set, binding, var_type, ptr_pointee, member_at_0xc0, constant;  // id -> value
    std::map<uint32_t, uint32_t> i32_const;                                                    // value -> id
    size_t first_function = in.size();
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpMemberDecorate && n.len >= 5 && w[3] == DecorationBuiltIn && w[4] == BuiltInPointSize)
            block = w[1], member = w[2];
        else if (n.op == OpMemberDecorate && n.len >= 5 && w[3] == DecorationOffset && w[4] == 0xc0)
            member_at_0xc0[w[1]] = w[2];
        else if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationBuiltIn && w[3] == BuiltInPointSize)
            point_var = w[1];
        else if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationDescriptorSet) set[w[1]] = w[3];
        else if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationBinding) binding[w[1]] = w[3];
        else if (n.op == OpTypeFloat && n.len == 3 && w[2] == 32) f32 = w[1];
        else if (n.op == OpTypeInt && n.len == 4 && w[2] == 32 && !i32) i32 = w[1];
        else if (n.op == OpTypePointer && n.len == 4) {
            ptr_pointee[w[1]] = w[3];
            if (w[2] == StorageUniform && f32 && w[3] == f32) ptr_f32 = w[1];
        } else if (n.op == OpConstant && n.len == 4) {
            constant[w[2]] = w[3];
            if (i32 && w[1] == i32) i32_const.emplace(w[3], w[2]);
        } else if (n.op == OpVariable && n.len >= 4) {
            var_type[w[2]] = w[1];
        } else if (n.op == OpFunction && first_function == in.size()) {
            first_function = n.at;
        }
    }
    // The translator's support buffer: set 0, binding 0 (nvn_shaders.h SupportBuffer), render_scale at 0xc0: float[73],
    // stride 16.
    uint32_t support = 0, scale_member = 0;
    for (auto [id, s] : set) {
        if (s != 0 || !binding.count(id) || binding[id] != 0 || !var_type.count(id)) continue;
        auto pointee = ptr_pointee.find(var_type[id]);
        if (pointee == ptr_pointee.end() || !member_at_0xc0.count(pointee->second)) continue;
        support = id, scale_member = member_at_0xc0[pointee->second];
    }
    if (!f32 || !i32 || !support || (!block && !point_var)) return false;
    // The pointers to gl_PointSize: the variable decorated PointSize, or gl_PerVertex's member through an access chain.
    std::set<uint32_t> point_ptrs;
    if (point_var) point_ptrs.insert(point_var);
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op != OpAccessChain || n.len != 5 || !block || !var_type.count(w[3])) continue;
        auto pointee = ptr_pointee.find(var_type[w[3]]);
        auto index = constant.find(w[4]);
        if (pointee != ptr_pointee.end() && pointee->second == block && index != constant.end() && index->second == member)
            point_ptrs.insert(w[2]);
    }
    auto scaled = [&](const uint32_t* w) {  // a store of a point size, other than the translator's 1.0
        auto k = constant.find(w[2]);
        return point_ptrs.count(w[1]) && (k == constant.end() || k->second != 0x3f800000);
    };
    int stores = 0;
    for (const Inst& n : insts) stores += n.op == OpStore && n.len >= 3 && scaled(&in[n.at]);
    if (!stores) return false;

    std::vector<uint32_t> globals;  // types and constants missing, before the first function
    if (!ptr_f32) ptr_f32 = bound++, globals.insert(globals.end(), {(4u << 16) | OpTypePointer, ptr_f32, StorageUniform, f32});
    auto int_const = [&](uint32_t v) {
        auto [it, added] = i32_const.emplace(v, 0);
        if (added) it->second = bound++, globals.insert(globals.end(), {(4u << 16) | OpConstant, i32, it->second, v});
        return it->second;
    };
    const uint32_t c_member = int_const(scale_member), c_zero = int_const(0);

    out.assign(in.begin(), in.begin() + 5);
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.at == first_function) out.insert(out.end(), globals.begin(), globals.end());
        if (n.op == OpStore && n.len >= 3 && scaled(w)) {
            uint32_t p = bound++, s = bound++, r = bound++;
            out.insert(out.end(), {(6u << 16) | OpAccessChain, ptr_f32, p, support, c_member, c_zero});
            out.insert(out.end(), {(4u << 16) | OpLoad, f32, s, p});
            out.insert(out.end(), {(5u << 16) | OpFMul, f32, r, w[2], s});
            out.insert(out.end(), w, w + n.len);
            out[out.size() - n.len + 2] = r;  // the store keeps its memory operands
            continue;
        }
        out.insert(out.end(), w, w + n.len);
    }
    out[3] = bound;
    return true;
}

}  // namespace nx::nvn
