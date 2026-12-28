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
    int pre_ai_ref = LUA_NOREF;
    int post_ai_ref = LUA_NOREF;
    int spawn_ref = LUA_NOREF;
    int pre_draw_ref = LUA_NOREF;
    int post_draw_ref = LUA_NOREF;
    int collision_ref = LUA_NOREF;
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

static bool lua_projectile_pre_ai(terraria_projectile_handle_t *current, patch_handle_t inst) {
    LuaProjectileEntry *entry = projectile_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return true;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->pre_ai_ref);
    push_handle(L, inst);
    if (pcall_log(L, 1, 1, "mod.projectile.pre_ai") != LUA_OK)
        return true;
    const bool run = !lua_isboolean(L, -1) || lua_toboolean(L, -1);
    lua_pop(L, 1);
    return run;
}

static void lua_projectile_post_ai(terraria_projectile_handle_t *current, patch_handle_t inst) {
    LuaProjectileEntry *entry = projectile_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->post_ai_ref);
    push_handle(L, inst);
    pcall_log(L, 1, 0, "mod.projectile.post_ai");
}

static void lua_projectile_on_spawn(terraria_projectile_handle_t *current, patch_handle_t inst) {
    LuaProjectileEntry *entry = projectile_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->spawn_ref);
    push_handle(L, inst);
    pcall_log(L, 1, 0, "mod.projectile.on_spawn");
}

static bool lua_projectile_pre_draw(terraria_projectile_handle_t *current, patch_handle_t inst) {
    LuaProjectileEntry *entry = projectile_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return true;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->pre_draw_ref);
    push_handle(L, inst);
    if (pcall_log(L, 1, 1, "mod.projectile.pre_draw") != LUA_OK)
        return true;
    const bool draw = !lua_isboolean(L, -1) || lua_toboolean(L, -1);
    lua_pop(L, 1);
    return draw;
}

static void lua_projectile_post_draw(terraria_projectile_handle_t *current, patch_handle_t inst) {
    LuaProjectileEntry *entry = projectile_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->post_draw_ref);
    push_handle(L, inst);
    pcall_log(L, 1, 0, "mod.projectile.post_draw");
}

static int lua_projectile_colliding(terraria_projectile_handle_t *current, patch_handle_t inst,
                                   const int *projectile_rect, const int *target_rect) {
    LuaProjectileEntry *entry = projectile_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return -1;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->collision_ref);
    push_handle(L, inst);
    /* 两个矩形依次传 x、y、宽、高，避免向 Lua 暴露短生命周期的结构体指针。 */
    for (int i = 0; i < 4; ++i) lua_pushinteger(L, projectile_rect[i]);
    for (int i = 0; i < 4; ++i) lua_pushinteger(L, target_rect[i]);
    if (pcall_log(L, 9, 1, "mod.projectile.colliding") != LUA_OK)
        return -1;
    const int result = lua_isboolean(L, -1) ? static_cast<int>(lua_toboolean(L, -1)) : -1;
    lua_pop(L, 1);
    return result;
}

/// Projectile.Kill 回调：调用 Lua 的 on_kill(p)。
static void lua_projectile_on_kill(terraria_projectile_handle_t *current, const patch_handle_t inst) {
    LuaProjectileEntry *e = projectile_from_handle(current);
    if (!e || !inst)
        return;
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
    auto *e = projectile_from_handle(current);
    return !e || e->texture_path.empty() ? PATCH_NULL : terraria_asset_load_png(e->texture_path.c_str());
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
        "name", "texture", "no_ai", "vanilla_ai", "frames", "ai", "pre_ai", "post_ai", "on_spawn",
        "pre_draw", "post_draw", "colliding",
        "on_kill", "kill", "kill_sound", "on_hit_npc", "hit_npc", "on_hit_player",
        "hit_player", "on_tile_collide", "tile_collide",
    };
    read_flat_content_fields(L, 1, "Projectile", "mod.projectile.register",
                             proj_name.c_str(), metadata,
                             sizeof(metadata) / sizeof(metadata[0]), e->defaults);

    lua_getfield(L, 1, "pre_ai");
    if (lua_isfunction(L, -1))
        e->pre_ai_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);
    lua_getfield(L, 1, "post_ai");
    if (lua_isfunction(L, -1))
        e->post_ai_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);
    lua_getfield(L, 1, "on_spawn");
    if (lua_isfunction(L, -1))
        e->spawn_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);
    lua_getfield(L, 1, "pre_draw");
    if (lua_isfunction(L, -1))
        e->pre_draw_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);
    lua_getfield(L, 1, "post_draw");
    if (lua_isfunction(L, -1))
        e->post_draw_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);
    lua_getfield(L, 1, "colliding");
    if (lua_isfunction(L, -1))
        e->collision_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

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
        LOG_DEBUG("[mod.projectile] {}: 同时给了 no_ai 和 ai，ai 不会生效", proj_name);
    if (no_ai && vanilla_ai)
        LOG_DEBUG("[mod.projectile] {}: no_ai 与 vanilla_ai 冲突，已按 no_ai 处理", proj_name);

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
    e->projectile.projectile_ops.set_defaults = nullptr;
    e->projectile.projectile_ops.ai = (e->ai_ref != LUA_NOREF) ? lua_projectile_ai : nullptr;
    e->projectile.projectile_ops.get_texture = lua_projectile_get_texture;
    lua_getfield(L, 1, "kill_sound");
    if (lua_type(L, -1) == LUA_TSTRING)
        e->kill_sound = load_bound_sound(L, lua_tostring(L, -1));
    lua_pop(L, 1);
    e->projectile.projectile_ops.on_kill =
        e->on_kill_ref != LUA_NOREF ? lua_projectile_on_kill : nullptr;
    e->projectile.projectile_ops.on_hit_npc = (e->hit_npc_ref != LUA_NOREF) ? lua_projectile_hit_npc : nullptr;
    e->projectile.projectile_ops.on_hit_player = (e->hit_player_ref != LUA_NOREF) ? lua_projectile_hit_player : nullptr;
    e->projectile.projectile_ops.on_tile_collide =
        (e->tile_collide_ref != LUA_NOREF) ? lua_projectile_tile_collide : nullptr;

    const bool wants_ai_callbacks = e->pre_ai_ref != LUA_NOREF || e->post_ai_ref != LUA_NOREF;
    const bool registered = terraria_projectile_manager_register_projectile(&e->projectile);
    const bool defaults_ok = registered &&
        register_content_defaults(TERRARIA_CONTENT_PROJECTILE, &e->projectile, e->defaults);
    const bool sound_ok = !e->kill_sound || (registered && terraria_content_bind_sound &&
        terraria_content_bind_sound(TERRARIA_CONTENT_PROJECTILE, &e->projectile,
            TERRARIA_SOUND_DEATH, bound_sound_source(e->kill_sound)));
    const bool callbacks_ok = !wants_ai_callbacks ||
        (terraria_projectile_manager_set_ai_callbacks &&
         terraria_projectile_manager_set_ai_callbacks(
             &e->projectile,
             e->pre_ai_ref != LUA_NOREF ? lua_projectile_pre_ai : nullptr,
             e->post_ai_ref != LUA_NOREF ? lua_projectile_post_ai : nullptr));
    const bool spawn_ok = e->spawn_ref == LUA_NOREF ||
        (terraria_projectile_manager_set_spawn_callback &&
         terraria_projectile_manager_set_spawn_callback(&e->projectile, lua_projectile_on_spawn));
    const bool wants_draw = e->pre_draw_ref != LUA_NOREF || e->post_draw_ref != LUA_NOREF;
    const bool draw_ok = !wants_draw ||
        (terraria_projectile_manager_set_draw_callbacks &&
         terraria_projectile_manager_set_draw_callbacks(
             &e->projectile,
             e->pre_draw_ref != LUA_NOREF ? lua_projectile_pre_draw : nullptr,
             e->post_draw_ref != LUA_NOREF ? lua_projectile_post_draw : nullptr));
    const bool collision_ok = e->collision_ref == LUA_NOREF ||
        (terraria_projectile_manager_set_collision_callback &&
         terraria_projectile_manager_set_collision_callback(&e->projectile, lua_projectile_colliding));
    if (!registered || !defaults_ok || !sound_ok || !callbacks_ok || !spawn_ok || !draw_ok || !collision_ok) {
        if (registered)
            terraria_projectile_manager_unregister_projectile(&e->projectile);
        else if (callbacks_ok && wants_ai_callbacks)
            terraria_projectile_manager_set_ai_callbacks(&e->projectile, nullptr, nullptr);
        if (!registered && spawn_ok && e->spawn_ref != LUA_NOREF)
            terraria_projectile_manager_set_spawn_callback(&e->projectile, nullptr);
        if (!registered && draw_ok && wants_draw)
            terraria_projectile_manager_set_draw_callbacks(&e->projectile, nullptr, nullptr);
        if (!registered && collision_ok && e->collision_ref != LUA_NOREF)
            terraria_projectile_manager_set_collision_callback(&e->projectile, nullptr);
        LOG_ERROR("[mod.projectile] {}: 注册失败", proj_name);
        if (e->ai_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->ai_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->pre_ai_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->post_ai_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->spawn_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->pre_draw_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->post_draw_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->collision_ref);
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

    const int result = terraria_projectile_manager_spawn(source_entity, type, x, y, vx, vy,
            damage, knockback, static_cast<int>(requested_owner), ai0, ai1, ai2);
    if (result >= 0)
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
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->pre_ai_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->post_ai_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->spawn_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->pre_draw_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->post_draw_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->collision_ref);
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
