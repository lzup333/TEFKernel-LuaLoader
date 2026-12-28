#include "api_internal.hpp"

namespace lualoader::lua_api {

// ========================================================================
// mod.buff：Lua 侧注册自定义 Buff
//
//   mod.buff.register{
//     name        = "test_buff",      -- 内部名（同 Mod 内唯一，必填）
//     texture     = "buff.png",       -- 图标 PNG，相对 Resources/Image 或 lib/Image
//     debuff      = false,            -- 减益（图标红框、优先被顶掉）
//     no_time     = false,            -- 不显示剩余时间
//     pvp         = false,            -- 仅 PvP 生效
//     light_pet   = false,            -- 光源宠物（同类互斥）
//     vanity_pet  = false,            -- 观赏宠物（同类互斥）
//     apply       = function(player, time) end,      -- 挂上时
//     update      = function(player, buff_index) end,-- 每帧（激活时；buff_index 为 player.buffType[] 槽位）
//     language    = { en = {name=, description=}, zh = {...} },
//   } -> true | nil
//
// 说明：内核使用原生 Buff 架构。自定义 ID 会写进 Player.buffType / buffTime，
//       由原版 AddBuff/UpdateBuffs 和原生 Buff 栏负责计时、绘制、悬停与联机；
//       名称/说明通过语言回调写入 Lang 缓存，存档由内核的 plr.tef 伴生文件维护。
// ========================================================================

/// 内核以 terraria_buff_handle_t* 回调，故 buff 必须是首成员。
struct LuaBuffEntry {
    terraria_buff_handle_t buff;
    lua_mod_handle_t *owner;
    lua_State *L;
    std::string name;
    std::string group;
    int apply_ref;
    int update_ref;
    int npc_update_ref;
    std::string texture_path;
    std::vector<unsigned char> tex_pixels;
    int tex_w, tex_h;
    bool tex_tried;
    bool registered;
    std::map<int, std::pair<std::string, std::string>> lang; // culture -> {name, description}
};

static std::vector<LuaBuffEntry *> g_lua_buffs;

/// 内核回调里的 handle 实际就是 LuaBuffEntry*。
static LuaBuffEntry *buff_from_handle(terraria_buff_handle_t *h) {
    return reinterpret_cast<LuaBuffEntry *>(h);
}

/// Buff 生效回调：Lua 收到 (player, time, source)。
static void lua_buff_apply(terraria_buff_handle_t *current, patch_handle_t player, int time,
                           patch_handle_t source) {
    LuaBuffEntry *e = buff_from_handle(current);
    if (!e || e->apply_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->apply_ref);
    push_handle(L, player);
    lua_pushinteger(L, time);
    push_handle(L, source);
    pcall_log(L, 3, 0, "mod.buff.apply");
}

/// Buff 每帧回调：Lua 收到 (player, buff_index)。
static void lua_buff_update(terraria_buff_handle_t *current, patch_handle_t player, int buff_index) {
    LuaBuffEntry *e = buff_from_handle(current);
    if (!e || e->update_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->update_ref);
    push_handle(L, player);
    lua_pushinteger(L, buff_index);
    pcall_log(L, 2, 0, "mod.buff.update");
}

static void lua_buff_update_npc(terraria_buff_handle_t *current, patch_handle_t npc, int index) {
    LuaBuffEntry *e = buff_from_handle(current);
    if (!e || e->npc_update_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->npc_update_ref);
    push_handle(L, npc);
    lua_pushinteger(L, index);
    pcall_log(L, 2, 0, "mod.buff.update_npc");
}

/// 懒加载 Buff 图标 Texture2D；内核直接消费 Texture2D（不包 Asset）。
static patch_handle_t lua_buff_get_texture(terraria_buff_handle_t *current) {
    auto *e = buff_from_handle(current);
    return !e || e->texture_path.empty() ? PATCH_NULL : terraria_texture2d_load_png(e->texture_path.c_str());
}

// ---- 本地化 ----

/// 把 "en"/"english" 之类的键转成内核 LANGUAGE_* 常量；未知返回 0。
static int culture_from_key(const char *key) {
    if (!key)
        return 0;
    std::string s(key);
    for (char &ch : s)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (s == "en" || s == "english")
        return LANGUAGE_ENGLISH;
    if (s == "de" || s == "german")
        return LANGUAGE_GERMAN;
    if (s == "it" || s == "italian")
        return LANGUAGE_ITALIAN;
    if (s == "fr" || s == "french")
        return LANGUAGE_FRENCH;
    if (s == "es" || s == "spanish")
        return LANGUAGE_SPANISH;
    if (s == "ru" || s == "russian")
        return LANGUAGE_RUSSIAN;
    if (s == "zh" || s == "zh-cn" || s == "zh-hans" || s == "chinese" || s == "chinesesimplified")
        return LANGUAGE_CHINESE_SIMPLIFIED;
    if (s == "pt" || s == "portuguese")
        return LANGUAGE_PORTUGUESE;
    if (s == "pl" || s == "polish")
        return LANGUAGE_POLISH;
    if (s == "ja" || s == "japanese")
        return LANGUAGE_JAPANESE;
    if (s == "ko" || s == "korean")
        return LANGUAGE_KOREAN;
    if (s == "zh-tw" || s == "zh-hant" || s == "chinesetraditional")
        return LANGUAGE_CHINESE_TRADITIONAL;
    return 0;
}

static void update_buff_language(LuaBuffEntry *e) {
    const std::string suffix = std::string(LUALOADER_PKG_ID) + "_" + e->owner->mod_id;
    for (const auto &l : e->lang) {
        auto c = static_cast<language_culture_t>(l.first);
        if (!l.second.first.empty())
            terraria_language_manager_set_text(e, c, ("buff_name_" + suffix).c_str(), e->name.c_str(), l.second.first.c_str());
        if (!l.second.second.empty())
            terraria_language_manager_set_text(e, c, ("buff_tooltip_" + suffix).c_str(), e->name.c_str(), l.second.second.c_str());
    }
}
void shutdown_buff_hooks() {
    for (auto *e : g_lua_buffs) terraria_language_manager_remove_texts(e);
}

// ---- register ----

/// mod.buff.register{ ... } -> true | nil
/// 保存回调/图标/本地化，交给内核分配 Buff 运行时 ID。
static int l_buff_register(lua_State *L) {
    require_content_registration(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_mod_handle_t *handle = get_handle(L);
    if (!handle)
        return luaL_error(L, "mod handle missing");

    lua_getfield(L, 1, "name");
    const char *name = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
    if (!name || !*name) {
        lua_pop(L, 1);
        return luaL_error(L, "mod.buff.register: 缺少 name");
    }
    const std::string buff_name = name;
    lua_pop(L, 1);

    static const char *const allowed[] = {
        "name", "texture", "debuff", "no_time", "pvp", "light_pet",
        "vanity_pet", "persist_on_death", "priority", "group",
        "apply", "update", "update_npc", "reapply_cap", "npc_reapply_cap", "language",
    };
    validate_content_keys(L, 1, "mod.buff.register", buff_name.c_str(), allowed,
                          sizeof(allowed) / sizeof(allowed[0]));

    lua_getfield(L, 1, "reapply_cap");
    const lua_Integer cap = luaL_optinteger(L, -1, 0);
    lua_pop(L, 1);
    if (cap < 0 || cap > INT32_MAX)
        return luaL_error(L, "mod.buff.register: invalid reapply_cap");
    lua_getfield(L, 1, "npc_reapply_cap");
    const lua_Integer npc_cap = luaL_optinteger(L, -1, 0);
    lua_pop(L, 1);
    if (npc_cap < 0 || npc_cap > INT32_MAX)
        return luaL_error(L, "mod.buff.register: invalid npc_reapply_cap");

    auto *e = new LuaBuffEntry();
    std::memset(&e->buff, 0, sizeof(e->buff));
    e->owner = handle;
    e->L = L;
    e->name = buff_name;
    e->apply_ref = LUA_NOREF;
    e->update_ref = LUA_NOREF;
    e->npc_update_ref = LUA_NOREF;
    e->tex_w = e->tex_h = 0;
    e->tex_tried = false;
    e->registered = false;

    lua_getfield(L, 1, "debuff");
    e->buff.debuff = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    lua_getfield(L, 1, "no_time");
    e->buff.no_time_display = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    lua_getfield(L, 1, "pvp");
    e->buff.pvp = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    lua_getfield(L, 1, "light_pet");
    e->buff.light_pet = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    lua_getfield(L, 1, "vanity_pet");
    e->buff.vanity_pet = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    lua_getfield(L, 1, "persist_on_death");
    e->buff.persist_on_death = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    lua_getfield(L, 1, "priority");
    if (lua_isnumber(L, -1))
        e->buff.priority = static_cast<int>(lua_tointeger(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "group");
    if (lua_type(L, -1) == LUA_TSTRING)
        e->group = lua_tostring(L, -1);
    lua_pop(L, 1);
    e->buff.group = e->group.empty() ? nullptr : e->group.c_str();

    // apply / update 回调
    lua_getfield(L, 1, "apply");
    if (lua_isfunction(L, -1))
        e->apply_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "update");
    if (lua_isfunction(L, -1))
        e->update_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "update_npc");
    if (lua_isfunction(L, -1))
        e->npc_update_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    // language：{ en = {name=, description=}, zh = {...} }
    lua_getfield(L, 1, "language");
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            int culture = 0;
            if (lua_type(L, -2) == LUA_TSTRING)
                culture = culture_from_key(lua_tostring(L, -2));
            else if (lua_isnumber(L, -2))
                culture = static_cast<int>(lua_tointeger(L, -2));
            if (culture > 0 && lua_istable(L, -1)) {
                std::string dn, dd;
                lua_getfield(L, -1, "name");
                if (lua_type(L, -1) == LUA_TSTRING)
                    dn = lua_tostring(L, -1);
                lua_pop(L, 1);
                lua_getfield(L, -1, "description");
                if (lua_type(L, -1) == LUA_TSTRING)
                    dd = lua_tostring(L, -1);
                lua_pop(L, 1);
                e->lang[culture] = std::make_pair(dn, dd);
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    // texture
    lua_getfield(L, 1, "texture");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *rel = lua_tostring(L, -1);
        e->texture_path = resolve_item_image(handle->private_dir, handle->mod_dir, rel);
        if (e->texture_path.empty())
            LOG_WARN("[mod.buff] {}: 未找到贴图 {}", buff_name, rel);
    }
    lua_pop(L, 1);

    // 组装内核句柄
    e->buff.parent_modloader_id = LUALOADER_PKG_ID;
    e->buff.parent_id = handle->mod_id.c_str();
    e->buff.internal_name = e->name.c_str();
    e->buff.runtime_id = -1;
    e->buff.buff_ops.early_init = nullptr;
    e->buff.buff_ops.init_static = nullptr;
    e->buff.buff_ops.apply = (e->apply_ref != LUA_NOREF) ? lua_buff_apply : nullptr;
    e->buff.buff_ops.update = (e->update_ref != LUA_NOREF) ? lua_buff_update : nullptr;
    e->buff.buff_ops.get_texture = lua_buff_get_texture;
    e->buff.has_desc = false;
    for (const auto &entry : e->lang) {
        if (!entry.second.second.empty()) {
            e->buff.has_desc = true;
            break;
        }
    }

    if (!terraria_buff_manager_register_buff(&e->buff)) {
        LOG_ERROR("[mod.buff] {}: 注册失败", buff_name);
        if (e->apply_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->apply_ref);
        if (e->update_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->update_ref);
        if (e->npc_update_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->npc_update_ref);
        delete e;
        lua_pushnil(L);
        return 1;
    }

    e->registered = true;
    const bool npc_update_ok = e->npc_update_ref == LUA_NOREF ||
        (terraria_buff_manager_set_npc_update &&
         terraria_buff_manager_set_npc_update(&e->buff, lua_buff_update_npc));
    const bool cap_ok = cap == 0 ||
        (terraria_buff_manager_set_reapply_cap &&
         terraria_buff_manager_set_reapply_cap(&e->buff, static_cast<int>(cap)));
    const bool npc_cap_ok = npc_cap == 0 ||
        (terraria_buff_manager_set_npc_reapply_cap &&
         terraria_buff_manager_set_npc_reapply_cap(&e->buff, static_cast<int>(npc_cap)));
    if (!npc_update_ok || !cap_ok || !npc_cap_ok) {
        terraria_buff_manager_unregister_buff(&e->buff);
        luaL_unref(L, LUA_REGISTRYINDEX, e->npc_update_ref);
        if (e->update_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->update_ref);
        if (e->apply_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->apply_ref);
        delete e;
        return luaL_error(L, "mod.buff.register: requested Buff options require a compatible TEFKernel");
    }
    g_lua_buffs.push_back(e);
    update_buff_language(e);
    lua_pushboolean(L, true);
    return 1;
}

static terraria_buff_handle_t *resolve_buff(lua_State *L) {
    const int id = resolve_content_id(TERRARIA_CONTENT_BUFF, check_content_reference(L, 1));
    return id >= 0 && terraria_buff_manager_get_buff
               ? terraria_buff_manager_get_buff(id) : nullptr;
}

/// mod.buff.add(name, player, time[, source]) -> 实际持续时间 | -1
static int l_buff_add(lua_State *L) {
    const patch_handle_t player = to_handle(L, 2);
    const int time = static_cast<int>(luaL_checkinteger(L, 3));
    const patch_handle_t source = to_handle(L, 4);
    terraria_buff_handle_t *h = resolve_buff(L);
    if (!h || !player) {
        lua_pushinteger(L, -1);
        return 1;
    }
    /* 老内核没有 add_ex：退回 add（拿不到 source，但不会崩） */
    const int left = terraria_buff_manager_add_ex
                             ? terraria_buff_manager_add_ex(h, player, time, source)
                             : terraria_buff_manager_add(h, player, time);
    lua_pushinteger(L, left);
    return 1;
}

/// mod.buff.time(name, player) -> 剩余时间
static int l_buff_time(lua_State *L) {
    const patch_handle_t player = to_handle(L, 2);
    terraria_buff_handle_t *h = resolve_buff(L);
    lua_pushinteger(L, (h && player) ? terraria_buff_manager_time(h, player) : 0);
    return 1;
}

/// mod.buff.remove(name, player)
static int l_buff_remove(lua_State *L) {
    const patch_handle_t player = to_handle(L, 2);
    terraria_buff_handle_t *h = resolve_buff(L);
    if (h && player)
        terraria_buff_manager_remove(h, player);
    return 0;
}

static int npc_buff_id(lua_State *L) {
    if (lua_isinteger(L, 1))
        return static_cast<int>(lua_tointeger(L, 1));
    return resolve_content_id(TERRARIA_CONTENT_BUFF, check_content_reference(L, 1));
}

static int l_buff_add_npc(lua_State *L) {
    int id = npc_buff_id(L);
    patch_handle_t npc = to_handle(L, 2);
    int time = static_cast<int>(luaL_checkinteger(L, 3));
    lua_pushinteger(L, terraria_buff_manager_add_npc ?
                    terraria_buff_manager_add_npc(id, npc, time) : -1);
    return 1;
}

static int l_buff_npc_time(lua_State *L) {
    int id = npc_buff_id(L);
    patch_handle_t npc = to_handle(L, 2);
    lua_pushinteger(L, terraria_buff_manager_npc_time ?
                    terraria_buff_manager_npc_time(id, npc) : 0);
    return 1;
}

static int l_buff_remove_npc(lua_State *L) {
    int id = npc_buff_id(L);
    patch_handle_t npc = to_handle(L, 2);
    lua_pushboolean(L, terraria_buff_manager_remove_npc &&
                    terraria_buff_manager_remove_npc(id, npc));
    return 1;
}

static const luaL_Reg mod_buff_functions[] = {
    {"register", l_buff_register}, {"add", l_buff_add},
    {"time", l_buff_time}, {"remove", l_buff_remove},
    {"add_npc", l_buff_add_npc}, {"npc_time", l_buff_npc_time},
    {"remove_npc", l_buff_remove_npc}, {nullptr, nullptr},
};

/// 注销某个 Mod 的 Buff，并释放 Lua 引用和文本。
void unregister_buffs(lua_mod_handle_t *handle) {
    if (!handle)
        return;
    for (size_t i = g_lua_buffs.size(); i-- > 0;) {
        LuaBuffEntry *e = g_lua_buffs[i];
        if (e->owner != handle)
            continue;
        if (e->registered)
            terraria_buff_manager_unregister_buff(&e->buff);
        if (handle->L) {
            if (e->apply_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->apply_ref);
            if (e->update_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->update_ref);
            if (e->npc_update_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->npc_update_ref);
        }
        terraria_language_manager_remove_texts(e);
        delete e;
        g_lua_buffs.erase(g_lua_buffs.begin() + static_cast<long>(i));
    }
}

/// 把 mod.buff 相关函数注册到当前 table。
void add_buff(lua_State *L) {
    luaL_setfuncs(L, mod_buff_functions, 0);
}

} // namespace lualoader::lua_api
