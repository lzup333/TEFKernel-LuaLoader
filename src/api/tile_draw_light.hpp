#pragma once

#include "api_internal.hpp"
#include <mutex>
#include <unordered_map>

namespace lualoader::lua_api::tile_light {

#if defined(__ANDROID__)
struct Rule {
    uint32_t color;
    int min_x, max_x, y;
};
using Rules = std::unordered_map<uint16_t, Rule>;
static std::vector<std::pair<lua_mod_handle_t *, Rules>> layers;
static std::mutex lock;
static patch_handle_t light;
static patch_hook_id_t hook = PATCH_HOOK_INVALID_ID;

// 在原版处理视觉效果之后、计算绘制数据之前改写本格颜色，不逐格调用Lua。
static bool apply(patch_handle_t, void **args, const patch_method_signature_t *, void *) {
    if (!args || !args[2] || !args[3]) return false;
    const auto tile = *static_cast<uint16_t *>(args[3]);
    std::lock_guard<std::mutex> guard(lock);
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
        auto found = layer->second.find(tile);
        if (found == layer->second.end()) continue;
        auto &rule = found->second;
        if (rule.min_x != INT16_MIN || rule.max_x != INT16_MAX || rule.y != INT_MAX) {
            auto *x = args[4] ? *static_cast<int16_t **>(args[4]) : nullptr;
            auto *y = args[5] ? *static_cast<int16_t **>(args[5]) : nullptr;
            if (!x || !y || *x < rule.min_x || *x > rule.max_x || (rule.y != INT_MAX && *y != rule.y)) continue;
        }
        auto info = *static_cast<patch_handle_t *>(args[2]);
        if (info) patchlib_field_set_value(light, info, &rule.color);
        break;
    }
    return false;
}

static bool install() {
    if (hook != PATCH_HOOK_INVALID_ID) return true;
    auto drawing = patchlib_type_get_type("Terraria.GameContent.Drawing", "TileDrawing");
    auto info = patchlib_type_get_type("Terraria.DataStructures", "TileDrawInfo");
    light = info ? patchlib_type_get_field(info, "tileLight") : PATCH_NULL;
    tefstd_vector_t methods{};
    if (drawing && light && patchlib_field_get_size && patchlib_field_get_size(light) == 4 &&
        patchlib_type_get_methods(drawing, false, &methods)) {
        for (size_t i = 0; i < tefstd_vector_size(&methods); ++i) {
            auto method = *static_cast<patch_handle_t *>(tefstd_vector_at(&methods, i));
            const char *name = patchlib_method_get_name(method);
            patch_method_signature_t sig{};
            // 另一个16参重载传入Tile，必须核对第三个参数的实际类型。
            if (hook == PATCH_HOOK_INVALID_ID && name && !strcmp(name,"GetTileDrawData") &&
                patchlib_method_get_param_count(method) == 16 && patchlib_method_get_signature(method,&sig)) {
                if (sig.is_instance && tefstd_vector_size(&sig.arg_type_handles) == 16 &&
                    *static_cast<patch_handle_t *>(tefstd_vector_at(&sig.arg_type_handles,2)) == info)
                    hook = patchlib_install_prepost_hook(method,apply,nullptr);
                patchlib_method_signature_free(&sig);
            }
            patchlib_free(method);
        }
        tefstd_vector_destroy(&methods);
    }
    if (drawing) patchlib_free(drawing);
    if (info) patchlib_free(info);
    if (hook == PATCH_HOOK_INVALID_ID && light) {
        patchlib_free(light);
        light = PATCH_NULL;
    }
    return hook != PATCH_HOOK_INVALID_ID;
}

static bool replace(lua_mod_handle_t *owner, Rules rules) {
    std::lock_guard<std::mutex> guard(lock);
    if (!rules.empty() && !install()) return false;
    for (auto it=layers.begin(); it!=layers.end(); ++it) {
        if (it->first == owner) {
            layers.erase(it);
            break;
        }
    }
    if (!rules.empty()) layers.emplace_back(owner,std::move(rules));
    if (layers.empty() && hook != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(hook);
        hook = PATCH_HOOK_INVALID_ID;
        patchlib_free(light);
        light = PATCH_NULL;
    }
    return true;
}

static int set(lua_State *L) {
    auto *owner = get_handle(L);
    if (!owner || !lua_istable(L,1)) return luaL_error(L,"expected tile light rules");
    const auto count = lua_rawlen(L,1);
    const auto alpha = luaL_optinteger(L,2,255);
    if (alpha<0 || alpha>255) return luaL_error(L,"invalid alpha");
    if (count > 65536) return luaL_error(L,"too many tile light rules");
    Rules rules;
    for (size_t i=1; i<=count; ++i) {
        lua_rawgeti(L,1,i);
        if (!lua_istable(L,-1)) { lua_pushboolean(L,false); return 1; }
        lua_Integer fields[] = {-1,-1,INT16_MIN,INT16_MAX,INT_MAX};
        const auto n = lua_rawlen(L,-1);
        if (n != 2 && n != 4 && n != 5) { lua_pushboolean(L,false); return 1; }
        for (size_t j=0; j<n; ++j) {
            lua_rawgeti(L,-1,j+1);
            if (!lua_isinteger(L,-1)) { lua_pushboolean(L,false); return 1; }
            fields[j] = lua_tointeger(L,-1);
            lua_pop(L,1);
        }
        lua_pop(L,1);
        auto [id,rgb,left,right,y] = fields;
        if (id<0 || id>65535 || rgb<0 || rgb>0xffffff || left<INT16_MIN || right>INT16_MAX ||
            left>right || (n==5 && (y<INT16_MIN || y>INT16_MAX))) { lua_pushboolean(L,false); return 1; }
        // PE的Color在小端内存中为A、B、G、R。
        rules[static_cast<uint16_t>(id)] = {static_cast<uint32_t>(rgb)<<8 | static_cast<uint32_t>(alpha),
            static_cast<int>(left),static_cast<int>(right),static_cast<int>(y)};
    }
    lua_pushboolean(L,replace(owner,std::move(rules)));
    return 1;
}
#endif
}
