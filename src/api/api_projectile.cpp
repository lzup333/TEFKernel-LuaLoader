#include "api_internal.hpp"

#include <cmath>
#include <limits>

namespace lualoader::lua_api {

// ========================================================================
// mod.projectile：Lua 侧注册自定义弹幕
//
//   mod.projectile.register{
//     name      = "test_orb",           -- 内部名（同 Mod 内唯一，必填）
//     texture   = "orb.png",            -- PNG，相对 Resources/Image 或 lib/Image
//     no_ai     = false,                -- true = 不接管 AI（沿用原版 aiStyle）
//     width=16, height=16, damage=10, timeLeft=300,
//     ai        = function(projectile) end,  -- 每帧；装了 ai 则跳过原版 AI
//   } -> true | nil
// ========================================================================

/// 内核以 terraria_projectile_handle_t* 回调，故 projectile 必须是首成员。
struct LuaProjectileEntry {
    terraria_projectile_handle_t projectile;
    lua_mod_handle_t *owner;
    lua_State *L;
    std::string name;
    std::vector<LuaItemFieldValue> defaults;
    int ai_ref;
    int on_kill_ref;
    BoundSoundPtr kill_sound;
    int hit_npc_ref;
    int hit_player_ref;
    int tile_collide_ref;
    std::string texture_path;
    std::vector<unsigned char> tex_pixels;
    int tex_w, tex_h;
    bool tex_tried;
    bool registered;
};

static std::vector<LuaProjectileEntry *> g_lua_projectiles;

/// 内核回调里的 handle 实际就是 LuaProjectileEntry*。
static LuaProjectileEntry *projectile_from_handle(terraria_projectile_handle_t *h) {
    return reinterpret_cast<LuaProjectileEntry *>(h);
}

/// Projectile.SetDefaults 回调：写入默认字段并调用可选的 Lua defaults(p)。
static void lua_projectile_set_defaults(terraria_projectile_handle_t *current, const patch_handle_t inst) {
    LuaProjectileEntry *e = projectile_from_handle(current);
    if (!e || !inst)
        return;
    for (const auto &d : e->defaults)
        if (patchlib_is_valid(d.field))
            item_field_write(d.field, inst, d.type, &d.value);
}

/// Projectile.AI 回调：每帧调用 Lua 的 mod.projectile.ai(p)。
static void lua_projectile_ai(terraria_projectile_handle_t *current, const patch_handle_t inst) {
    LuaProjectileEntry *e = projectile_from_handle(current);
    if (!e || !inst || e->ai_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->ai_ref);
    push_handle(L, inst);
    pcall_log(L, 1, 0, "mod.projectile.ai");
}

/// Projectile.Kill 回调：调用 Lua 的 on_kill(p)。
static void lua_projectile_on_kill(terraria_projectile_handle_t *current, const patch_handle_t inst) {
    LuaProjectileEntry *e = projectile_from_handle(current);
    if (!e || !inst)
        return;
    if (e->kill_sound) {
        static const auto type = patchlib_type_get_type("Terraria", "Projectile");
        static const auto position = resolve_bound_sound_field(type);
        play_entity_sound(e->kill_sound, inst, position);
    }
    if (e->on_kill_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->on_kill_ref);
    push_handle(L, inst);
    pcall_log(L, 1, 0, "mod.projectile.on_kill");
}

/// 命中 NPC 回调：Lua 收到 (projectile, npc, damage, hit_direction, crit)。
static void lua_projectile_hit_npc(terraria_projectile_handle_t *current, const patch_handle_t inst,
                                   const patch_handle_t npc, const int damage, const int hit_direction,
                                   const bool crit) {
    LuaProjectileEntry *e = projectile_from_handle(current);
    if (!e || !inst || e->hit_npc_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->hit_npc_ref);
    push_handle(L, inst);
    push_handle(L, npc);
    lua_pushinteger(L, damage);
    lua_pushinteger(L, hit_direction);
    lua_pushboolean(L, crit);
    pcall_log(L, 5, 0, "mod.projectile.on_hit_npc");
}

/// 命中玩家回调：Lua 收到 (projectile, player, damage, hit_direction, pvp, crit)。
static void lua_projectile_hit_player(terraria_projectile_handle_t *current, const patch_handle_t inst,
                                      const patch_handle_t player, const int damage, const int hit_direction,
                                      const bool pvp, const bool crit) {
    LuaProjectileEntry *e = projectile_from_handle(current);
    if (!e || !inst || e->hit_player_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->hit_player_ref);
    push_handle(L, inst);
    push_handle(L, player);
    lua_pushinteger(L, damage);
    lua_pushinteger(L, hit_direction);
    lua_pushboolean(L, pvp);
    lua_pushboolean(L, crit);
    pcall_log(L, 6, 0, "mod.projectile.on_hit_player");
}

/// 撞到图格回调：Lua 收到 (projectile, old_vx, old_vy)，可在反弹前改速度。
static void lua_projectile_tile_collide(terraria_projectile_handle_t *current, const patch_handle_t inst,
                                        const float old_vx, const float old_vy) {
    LuaProjectileEntry *e = projectile_from_handle(current);
    if (!e || !inst || e->tile_collide_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->tile_collide_ref);
    push_handle(L, inst);
    lua_pushnumber(L, old_vx);
    lua_pushnumber(L, old_vy);
    pcall_log(L, 3, 0, "mod.projectile.on_tile_collide");
}

/// 懒加载并创建弹幕的 Texture2D；与物品不同，这里要再包一层 Asset<Texture2D>。
static patch_handle_t lua_projectile_get_texture(terraria_projectile_handle_t *current) {
    LuaProjectileEntry *e = projectile_from_handle(current);
    if (!e)
        return PATCH_NULL;
    if (!e->tex_tried) {
        e->tex_tried = true;
        if (!e->texture_path.empty() && !image::decode_png_file(e->texture_path, e->tex_pixels, e->tex_w, e->tex_h))
            LOG_WARN("[mod.projectile] 贴图解码失败: {}", e->texture_path);
    }
    if (e->tex_pixels.empty() || e->tex_w <= 0 || e->tex_h <= 0)
        return PATCH_NULL;

    const size_t w = static_cast<size_t>(e->tex_w), h = static_cast<size_t>(e->tex_h);
    const size_t sz = w * h * 4;
    auto *buf = static_cast<unsigned char *>(malloc(sz));
    if (!buf)
        return PATCH_NULL;
#if defined(__ANDROID__)
    // Android 纹理坐标系需 Y 轴翻转
    for (size_t y = 0; y < h; ++y)
        std::memcpy(buf + y * w * 4, e->tex_pixels.data() + (h - 1 - y) * w * 4, w * 4);
#else
    std::memcpy(buf, e->tex_pixels.data(), sz);
#endif
    premultiply_alpha(buf, sz);
    const patch_handle_t tex = terraria_texture2d_create(e->tex_w, e->tex_h, TEXTURE_FORMAT_RGBA32, buf, sz);
    free(buf);
    if (!patchlib_is_valid(tex))
        return PATCH_NULL;

    // TextureAssets.Projectile[] 存的是 Asset<Texture2D>，必须包一层
    const patch_handle_t tex_type = terraria_texture2d_get_class();
    const patch_handle_t asset = terraria_asset_create(tex_type, tex);
    if (patchlib_is_valid(tex_type))
        patchlib_free(tex_type);
    if (patchlib_is_valid(tex))
        patchlib_free(tex);
    return asset;
}

/// mod.projectile.register{ ... } -> true | nil
/// 保存默认字段/回调/贴图/AI，交给内核分配弹幕运行时 ID。
static int l_projectile_register(lua_State *L) {
    require_content_registration(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_mod_handle_t *handle = get_handle(L);
    if (!handle)
        return luaL_error(L, "mod handle missing");

    lua_getfield(L, 1, "name");
    const char *name = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
    if (!name || !*name) {
        lua_pop(L, 1);
        return luaL_error(L, "mod.projectile.register: 缺少 name");
    }
    const std::string proj_name = name;
    lua_pop(L, 1);

    auto *e = new LuaProjectileEntry();
    std::memset(&e->projectile, 0, sizeof(e->projectile));
    e->owner = handle;
    e->L = L;
    e->name = proj_name;
    e->ai_ref = LUA_NOREF;
    e->on_kill_ref = LUA_NOREF;
    e->hit_npc_ref = LUA_NOREF;
    e->hit_player_ref = LUA_NOREF;
    e->tile_collide_ref = LUA_NOREF;
    e->tex_w = e->tex_h = 0;
    e->tex_tried = false;
    e->registered = false;

    // no_ai：true = 不接管 AI，沿用原版 aiStyle
    lua_getfield(L, 1, "no_ai");
    const bool no_ai = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    // vanilla_ai：true = 原版 AI 先执行，再调用 ai 回调
    lua_getfield(L, 1, "vanilla_ai");
    const bool vanilla_ai = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    // frames：竖向帧图帧数（写进 Main.projFrames[type]；0 = 单帧整图）
    lua_getfield(L, 1, "frames");
    e->projectile.frames = static_cast<int>(luaL_optinteger(L, -1, 0));
    lua_pop(L, 1);
    if (e->projectile.frames < 0)
        e->projectile.frames = 0;

    static const char *const metadata[] = {
        "name", "texture", "no_ai", "vanilla_ai", "frames", "ai",
        "on_kill", "kill", "kill_sound", "on_hit_npc", "hit_npc", "on_hit_player",
        "hit_player", "on_tile_collide", "tile_collide",
    };
    read_flat_content_fields(L, 1, "Projectile", "mod.projectile.register",
                             proj_name.c_str(), metadata,
                             sizeof(metadata) / sizeof(metadata[0]), e->defaults);

    // ai：每帧回调（返回后内核跳过原版 AI）
    lua_getfield(L, 1, "ai");
    if (lua_isfunction(L, -1)) {
        e->ai_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    } else {
        lua_pop(L, 1);
    }
    lua_getfield(L, 1, "on_kill");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, 1, "kill");
    }
    if (lua_isfunction(L, -1))
        e->on_kill_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "on_hit_npc");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, 1, "hit_npc");
    }
    if (lua_isfunction(L, -1))
        e->hit_npc_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "on_hit_player");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, 1, "hit_player");
    }
    if (lua_isfunction(L, -1))
        e->hit_player_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "on_tile_collide");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, 1, "tile_collide");
    }
    if (lua_isfunction(L, -1))
        e->tile_collide_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    if (no_ai && e->ai_ref != LUA_NOREF)
        LOG_WARN("[mod.projectile] {}: 同时给了 no_ai 和 ai，ai 不会生效", proj_name);
    if (no_ai && vanilla_ai)
        LOG_WARN("[mod.projectile] {}: no_ai 与 vanilla_ai 冲突，已按 no_ai 处理", proj_name);

    // texture
    lua_getfield(L, 1, "texture");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *rel = lua_tostring(L, -1);
        e->texture_path = resolve_item_image(handle->private_dir, handle->mod_dir, rel);
        if (e->texture_path.empty())
            LOG_WARN("[mod.projectile] {}: 未找到贴图 {}", proj_name, rel);
    }
    lua_pop(L, 1);

    // 组装内核句柄
    e->projectile.parent_modloader_id = LUALOADER_PKG_ID;
    e->projectile.parent_id = handle->mod_id.c_str();
    e->projectile.internal_name = e->name.c_str();
    e->projectile.runtime_id = -1;
    e->projectile.no_ai_hook = no_ai;
    e->projectile.ai_after_vanilla = vanilla_ai;
    e->projectile.projectile_ops.early_init = nullptr;
    e->projectile.projectile_ops.init_static = nullptr;
    e->projectile.projectile_ops.set_defaults = lua_projectile_set_defaults;
    e->projectile.projectile_ops.ai = (e->ai_ref != LUA_NOREF) ? lua_projectile_ai : nullptr;
    e->projectile.projectile_ops.get_texture = lua_projectile_get_texture;
    lua_getfield(L, 1, "kill_sound");
    if (lua_type(L, -1) == LUA_TSTRING)
        e->kill_sound = load_bound_sound(L, lua_tostring(L, -1));
    lua_pop(L, 1);
    e->projectile.projectile_ops.on_kill =
        (e->kill_sound || e->on_kill_ref != LUA_NOREF) ? lua_projectile_on_kill : nullptr;
    e->projectile.projectile_ops.on_hit_npc = (e->hit_npc_ref != LUA_NOREF) ? lua_projectile_hit_npc : nullptr;
    e->projectile.projectile_ops.on_hit_player = (e->hit_player_ref != LUA_NOREF) ? lua_projectile_hit_player : nullptr;
    e->projectile.projectile_ops.on_tile_collide =
        (e->tile_collide_ref != LUA_NOREF) ? lua_projectile_tile_collide : nullptr;

    if (!terraria_projectile_manager_register_projectile(&e->projectile)) {
        LOG_ERROR("[mod.projectile] {}: 注册失败", proj_name);
        if (e->ai_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->ai_ref);
        if (e->on_kill_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->on_kill_ref);
        if (e->hit_npc_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->hit_npc_ref);
        if (e->hit_player_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->hit_player_ref);
        if (e->tile_collide_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->tile_collide_ref);
        unref_default_values(L, e->defaults);
        delete e;
        lua_pushnil(L);
        return 1;
    }

    e->registered = true;
    g_lua_projectiles.push_back(e);
    LOG_INFO("[mod.projectile] 已注册 {}", proj_name);
    lua_pushboolean(L, true);
    return 1;
}

// 使用原版实体来源与生成方法，联机由 NewProjectile 自身处理。
static int l_projectile_spawn(lua_State *L) {
    const auto *handle = get_handle(L);
    if (!handle || handle->registering)
        return luaL_error(L, "projectiles can only be spawned during gameplay");

    const auto source_entity = to_handle(L, 1);
    luaL_argcheck(L, patchlib_is_valid(source_entity), 1, "expected player, NPC or projectile handle");

    int type = -1;
    if (lua_type(L, 2) == LUA_TSTRING) {
        type = resolve_content_id(TERRARIA_CONTENT_PROJECTILE, check_content_reference(L, 2));
    } else {
        const auto id = luaL_checkinteger(L, 2);
        if (id > 0 && id <= std::numeric_limits<int>::max())
            type = static_cast<int>(id);
    }

    const int vanilla_count = terraria_projectile_id_get_count();
    if (type <= 0 || vanilla_count <= 0 ||
        (type >= vanilla_count && (lua_type(L, 2) != LUA_TSTRING ||
                                   !terraria_projectile_manager_get_projectile(type)))) {
        lua_pushnil(L);
        return 1;
    }

    auto number = [L](int index, float fallback = 0.0f) {
        const auto value = index <= 6 ? luaL_checknumber(L, index) : luaL_optnumber(L, index, fallback);
        luaL_argcheck(L, std::isfinite(value) &&
                         std::abs(value) <= std::numeric_limits<float>::max(),
                      index, "expected a finite float");
        return static_cast<float>(value);
    };

    float x = number(3);
    float y = number(4);
    float vx = number(5);
    float vy = number(6);
    const auto requested_damage = luaL_checkinteger(L, 7);
    luaL_argcheck(L, requested_damage >= 0 &&
                     requested_damage <= std::numeric_limits<int>::max(),
                  7, "invalid damage");
    int damage = static_cast<int>(requested_damage);
    float knockback = number(8);
    const auto requested_owner = luaL_optinteger(L, 9, -1);
    luaL_argcheck(L, requested_owner >= -1 && requested_owner <= 255, 9, "invalid owner");
    float ai0 = number(10);
    float ai1 = number(11);
    float ai2 = number(12);

    // PC 的 myPlayer 为静态字段，Android 为静态属性。
    static const auto main_type = patchlib_type_get_type("Terraria", "Main");
    static const auto mode_field = patchlib_type_get_field(main_type, "netMode");
    static const auto player_field = patchlib_type_get_field(main_type, "myPlayer");
    static const auto player_getter = patchlib_type_get_method_by_param_count(main_type, "get_myPlayer", 0);
    int mode = -1;
    int local_player = -1;
    if (patchlib_is_valid(mode_field))
        patchlib_field_get_value(mode_field, PATCH_NULL, &mode);
    if (patchlib_is_valid(player_field))
        patchlib_field_get_value(player_field, PATCH_NULL, &local_player);
    else if (patchlib_is_valid(player_getter))
        patchlib_method_invoke_args(player_getter, PATCH_NULL, &local_player, nullptr);

    // 省略 owner 表示由单机或服务端生成；指定 owner 则只由该玩家所在端生成。
    int owner = requested_owner == -1 ? local_player : static_cast<int>(requested_owner);
    if (mode < 0 || mode > 2 || local_player < 0 || local_player > 255 ||
        owner != local_player || (requested_owner == -1 && mode == 1)) {
        lua_pushnil(L);
        return 1;
    }

    static const auto projectile_type = patchlib_type_get_type("Terraria", "Projectile");
    static const auto spawn = patchlib_type_get_method_by_param_count(projectile_type, "NewProjectile", 13);
    static const auto source_type = patchlib_type_get_type("Terraria.DataStructures", "EntitySource_Parent");
    static const auto constructor = patchlib_type_get_method_by_param_count(source_type, ".ctor", 1);
    if (!patchlib_is_valid(spawn) || !patchlib_is_valid(constructor)) {
        lua_pushnil(L);
        return 1;
    }

    patch_handle_t entity = source_entity;
    patch_handle_t source = PATCH_NULL;
    void *source_args[] = {&entity};
    if (!patchlib_constructor_invoke(constructor, &source, source_args) || !patchlib_is_valid(source)) {
        patchlib_free(source);
        lua_pushnil(L);
        return 1;
    }

    patch_handle_t modifier = PATCH_NULL;
    void *args[] = {&source, &x, &y, &vx, &vy, &type, &damage, &knockback,
                    &owner, &ai0, &ai1, &ai2, &modifier};
    int result = -1;
    const bool ok = patchlib_method_invoke_args(spawn, PATCH_NULL, &result, args);
    patchlib_free(source);

    if (ok && result >= 0 && result < 1000)
        lua_pushinteger(L, result);
    else
        lua_pushnil(L);
    return 1;
}

static const luaL_Reg mod_projectile_functions[] = {
    {"register", l_projectile_register},
    {"spawn", l_projectile_spawn},
    {nullptr, nullptr},
};

/// 注销某个 Mod 的所有弹幕：内核注销 → 释放 Lua 引用/托管句柄 → 删条目。
void unregister_projectiles(lua_mod_handle_t *handle) {
    if (!handle)
        return;
    for (size_t i = g_lua_projectiles.size(); i-- > 0;) {
        LuaProjectileEntry *e = g_lua_projectiles[i];
        if (e->owner != handle)
            continue;
        if (e->registered)
            terraria_projectile_manager_unregister_projectile(&e->projectile);
        if (handle->L) {
            if (e->ai_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->ai_ref);
            if (e->on_kill_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->on_kill_ref);
            if (e->hit_npc_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->hit_npc_ref);
            if (e->hit_player_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->hit_player_ref);
            if (e->tile_collide_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->tile_collide_ref);
            unref_default_values(handle->L, e->defaults);
        }
        delete e;
        g_lua_projectiles.erase(g_lua_projectiles.begin() + static_cast<long>(i));
    }
}

/// 把 mod.projectile 相关函数注册到当前 table。
void add_projectile(lua_State *L) {
    luaL_setfuncs(L, mod_projectile_functions, 0);
}

} // namespace lualoader::lua_api
