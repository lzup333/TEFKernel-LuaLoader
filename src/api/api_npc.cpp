#include "tefkernel/terraria/wrapper/npc_manager.h"
#include "api_internal.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace lualoader::lua_api {

// ========================================================================
// mod.npc：Lua 侧注册自定义 NPC
//
//   mod.npc.register{
//     name     = "my_slime",
//     texture  = "slime.png",
//     frames   = 1,
//     width=32, height=32, lifeMax=100, damage=10,
//     language = { en = { name = "My Slime", bestiary = "..." }, zh = { ... } },
//     ai       = function(npc) end,
//   } -> true | nil
//
//   mod.npc.spawn("my_slime", x, y)
// ========================================================================

struct LuaNpcLoot {
    int item_id = 0;
    std::string item_name;
    int min_stack = 1;
    int max_stack = 1;
    int chance_num = 1;
    int chance_den = 1;
    int condition_ref = LUA_NOREF;
};

struct LuaNpcEntry {
    terraria_npc_handle_t npc; // 必须是首成员
    lua_mod_handle_t *owner;
    lua_State *L;
    std::string name;
    std::vector<LuaItemFieldValue> defaults;
    std::vector<LuaItemFieldValue> difficulty_stats[5];
    int ai_ref;
    int pre_ai_ref = LUA_NOREF;
    int pre_draw_ref = LUA_NOREF;
    int post_draw_ref = LUA_NOREF;
    int post_ai_ref = LUA_NOREF;
    int find_frame_ref = LUA_NOREF;
    int on_spawn_ref = LUA_NOREF;
    int on_death_ref;
    int can_spawn_ref;
    int can_move_in_ref = LUA_NOREF;
    int on_interact_ref = LUA_NOREF;
    bool town = false;
    terraria_npc_extra_config_t extra{};
    std::string catch_item_ref, shimmer_npc_ref, shimmer_item_ref;
    std::string banner_item_ref, rescue_npc_ref;
    std::vector<std::string> bestiary_tags;
    std::vector<const char *> bestiary_tag_ptrs;
    std::vector<std::string> dialogue;
    std::vector<const char *> dialogue_lines;
    int chat_ref = LUA_NOREF;
    std::string chat_text;
    std::vector<terraria_npc_shop_offer_t> shop;
    struct ShopCondition {
        std::string item_name;
        int moon_phase = -1;
        int flags[3] = {-1, -1, -1};
        int callback = LUA_NOREF;
        int price_callback = LUA_NOREF;
    };
    std::vector<ShopCondition> shop_conditions;
    int biome_affection[8] = {};
    bool has_attack = false;
    terraria_npc_town_attack_t attack{};
    std::vector<LuaNpcLoot> loot;
    std::map<int, std::string> housing_lines, rescue_lines;
    std::map<std::string, std::map<int, std::string>> mood_lines;
    std::string outline_path;
    std::map<int, std::pair<std::string, std::string>> lang; // culture -> {name, bestiary}
    std::string texture_path;
    struct NamePool {
        std::vector<std::string> names;
        std::vector<const char *> pointers;
    };
    std::map<int, NamePool> town_names;
    std::vector<terraria_npc_name_pool_t> town_name_pools;
    std::string shimmer_texture_path;
    std::string town_head_path;
    std::string boss_head_path;
    BoundSoundPtr hit_wav;
    BoundSoundPtr death_wav;
    std::string hit_sound;
    std::string death_sound;
    bool registered;
};

static std::vector<LuaNpcEntry *> g_lua_npcs;

/// 内核回调里的 handle 实际就是 LuaNpcEntry*。
static LuaNpcEntry *npc_from_handle(terraria_npc_handle_t *h) {
    return reinterpret_cast<LuaNpcEntry *>(h);
}

static bool has_npc_flavor_text(const LuaNpcEntry *e) {
    if (!e)
        return false;
    for (const auto &kv : e->lang)
        if (!kv.second.second.empty())
            return true;
    return false;
}

// 静态初始化时提交 NPC 扩展配置。
static void lua_npc_init_static(terraria_npc_handle_t *current) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e)
        return;

    e->bestiary_tag_ptrs.clear();
    e->bestiary_tag_ptrs.reserve(e->bestiary_tags.size());
    for (const auto &tag : e->bestiary_tags)
        e->bestiary_tag_ptrs.push_back(tag.c_str());

    e->extra.bestiary_tags = e->bestiary_tag_ptrs.empty() ? nullptr : e->bestiary_tag_ptrs.data();
    e->extra.bestiary_tag_count = e->bestiary_tag_ptrs.size();
    e->extra.bestiary_flavor_text = has_npc_flavor_text(e);

    auto ref = [](const std::string &s) { return s.empty() ? nullptr : s.c_str(); };
    const terraria_npc_extra_refs_t refs = {ref(e->catch_item_ref), ref(e->shimmer_npc_ref),
        ref(e->shimmer_item_ref), ref(e->banner_item_ref), ref(e->rescue_npc_ref)};
    if (!terraria_npc_manager_configure_named_extra(&e->npc, &e->extra, &refs))
        LOG_ERROR("[mod.npc] {}: 扩展配置失败", e->name);
}
static void lua_npc_interact(terraria_npc_handle_t *npc, patch_handle_t instance,
                             patch_handle_t player) {
    auto *e = npc_from_handle(npc);
    if (e->on_interact_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lualoader::StateLock state_lock(e->L);
    lua_rawgeti(e->L, LUA_REGISTRYINDEX, e->on_interact_ref);
    push_handle(e->L, instance);
    push_handle(e->L, player);
    pcall_log(e->L, 2, 0, "mod.npc.on_interact");
}

/// NPC.SetDefaults 回调：写入默认字段，并调用可选的 Lua defaults(npc)。

/// NPC.AI 回调：每帧调用 Lua 的 mod.npc.ai(npc)。
static void lua_npc_ai(terraria_npc_handle_t *current, patch_handle_t inst) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e || !inst || e->ai_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->ai_ref);
    push_handle(L, inst);
    pcall_log(L, 1, 0, "mod.npc.ai");
}

static bool lua_npc_pre_ai(terraria_npc_handle_t *current, patch_handle_t inst) {
    LuaNpcEntry *entry = npc_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return true;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->pre_ai_ref);
    push_handle(L, inst);
    if (pcall_log(L, 1, 1, "mod.npc.pre_ai") != LUA_OK)
        return true;
    const bool run = !lua_isboolean(L, -1) || lua_toboolean(L, -1);
    lua_pop(L, 1);
    return run;
}

static void lua_npc_post_ai(terraria_npc_handle_t *current, patch_handle_t inst) {
    LuaNpcEntry *entry = npc_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->post_ai_ref);
    push_handle(L, inst);
    pcall_log(L, 1, 0, "mod.npc.post_ai");
}

static bool lua_npc_pre_draw(terraria_npc_handle_t *current, patch_handle_t inst) {
    LuaNpcEntry *entry = npc_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return true;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->pre_draw_ref);
    push_handle(L, inst);
    if (pcall_log(L, 1, 1, "mod.npc.pre_draw") != LUA_OK)
        return true;
    const bool run = !lua_isboolean(L, -1) || lua_toboolean(L, -1);
    lua_pop(L, 1);
    return run;
}

static void lua_npc_post_draw(terraria_npc_handle_t *current, patch_handle_t inst) {
    LuaNpcEntry *entry = npc_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->post_draw_ref);
    push_handle(L, inst);
    pcall_log(L, 1, 0, "mod.npc.post_draw");
}

static void lua_npc_find_frame(terraria_npc_handle_t *current, patch_handle_t inst,
                               int frame_height) {
    LuaNpcEntry *entry = npc_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->find_frame_ref);
    push_handle(L, inst);
    lua_pushinteger(L, frame_height);
    pcall_log(L, 2, 0, "mod.npc.find_frame");
}

static void lua_npc_on_spawn(terraria_npc_handle_t *current, patch_handle_t inst,
                              patch_handle_t source) {
    LuaNpcEntry *entry = npc_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->on_spawn_ref);
    push_handle(L, inst);
    push_handle(L, source);
    pcall_log(L, 2, 0, "mod.npc.on_spawn");
}


static bool lua_npc_can_spawn(terraria_npc_handle_t *current, patch_handle_t player) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e || e->can_spawn_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return true;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->can_spawn_ref);
    push_handle(L, player);
    if (pcall_log(L, 1, 1, "mod.npc.spawn.can_spawn") != LUA_OK)
        return false;
    const bool allowed = lua_isnil(L, -1) || lua_toboolean(L, -1);
    lua_pop(L, 1);
    return allowed;
}

/// NPC 死亡回调。
static void lua_npc_on_death(terraria_npc_handle_t *current, patch_handle_t inst) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e || !inst)
        return;

    if (e->on_death_ref != LUA_NOREF && call_ctx_alive(e->L, e->owner)) {
        lua_State *L = e->L;
        lualoader::StateLock state_lock(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, e->on_death_ref);
        push_handle(L, inst);
        pcall_log(L, 1, 0, "mod.npc.on_death");
    }

}

static bool lua_npc_loot_condition(terraria_npc_handle_t *npc, patch_handle_t inst, size_t index) {
    auto *e = npc_from_handle(npc);
    const int ref = e->loot[index].condition_ref;
    if (ref == LUA_NOREF) return true;
    if (!call_ctx_alive(e->L, e->owner)) return false;
    lualoader::StateLock lock(e->L);
    lua_rawgeti(e->L, LUA_REGISTRYINDEX, ref);
    push_handle(e->L, inst);
    if (pcall_log(e->L, 1, 1, "mod.npc.loot.condition") != LUA_OK) return false;
    bool allowed = lua_isboolean(e->L, -1) && lua_toboolean(e->L, -1);
    lua_pop(e->L, 1);
    return allowed;
}

static patch_handle_t lua_npc_get_texture(terraria_npc_handle_t *current) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e)
        return PATCH_NULL;
    return e->texture_path.empty() ? PATCH_NULL : terraria_asset_load_png(e->texture_path.c_str());
}

static patch_handle_t lua_npc_get_boss_head(terraria_npc_handle_t *current) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e || e->boss_head_path.empty())
        return PATCH_NULL;
    return terraria_asset_load_png(e->boss_head_path.c_str());
}

static patch_handle_t lua_npc_get_shimmer_texture(terraria_npc_handle_t *current) {
    auto *entry = npc_from_handle(current);
    return terraria_asset_load_png(entry->shimmer_texture_path.c_str());
}

static patch_handle_t lua_npc_get_town_head(terraria_npc_handle_t *current) {
    auto *entry = npc_from_handle(current);
    return terraria_asset_load_png(entry->town_head_path.c_str());
}


static void update_npc_language(LuaNpcEntry *e) {
    terraria_language_manager_npc_moods(e, LUALOADER_PKG_ID, e->owner->mod_id.c_str(), e->name.c_str());
    const std::string suffix = std::string(LUALOADER_PKG_ID) + "_" + e->owner->mod_id;
    auto set = [e](int c, const std::string &category, const std::string &key, const std::string &value) {
        if (!value.empty())
            terraria_language_manager_set_text(e, static_cast<language_culture_t>(c),
                category.c_str(), key.c_str(), value.c_str());
    };
    for (const auto &l : e->lang) {
        set(l.first, "npc_name_" + suffix, e->name, l.second.first);
        set(l.first, "npc_bestiary_" + suffix, e->name, l.second.second);
    }
    const std::string category = std::string("TownNPCMood_TEF.NPC/") +
        LUALOADER_PKG_ID + "/" + e->owner->mod_id + "/" + e->name;
    for (int c = 1; c <= 12; ++c) {
        auto line = e->housing_lines.find(c);
        if (line == e->housing_lines.end()) line = e->housing_lines.find(1);
        if (line != e->housing_lines.end()) {
            set(c, "npc_no_home_" + suffix, e->name, line->second);
            set(c, category, "NoHome", line->second);
        }
        auto thanks = e->rescue_lines.find(c);
        if (thanks != e->rescue_lines.end())
            set(c, "npc_rescue_thanks_" + suffix, e->name, thanks->second);
        for (const auto &mood : e->mood_lines) {
            auto translation = mood.second.find(c);
            if (translation != mood.second.end())
                set(c, category, mood.first, translation->second);
        }
    }
}


void shutdown_npc_hooks() {
    for (auto *e : g_lua_npcs)
        terraria_language_manager_remove_texts(e);
}

static void read_npc_item_ref(lua_State *L, int idx, int *out_id, std::string *out_name) {
    if (lua_type(L, idx) == LUA_TNUMBER) {
        const int v = static_cast<int>(lua_tointeger(L, idx));
        if (v > 0 && out_id)
            *out_id = v;
    } else if (lua_type(L, idx) == LUA_TSTRING) {
        const char *name = check_content_reference(L, idx);
        if (out_name)
            *out_name = name;
    }
}

struct SpawnMaskName { const char *name; uint32_t bit; };

static uint32_t read_spawn_mask_value(lua_State *L, int index,
                                      const SpawnMaskName *names, size_t count,
                                      const char *field) {
    uint32_t mask = 0;
    const int abs = lua_absindex(L, index);
    if (lua_type(L, abs) == LUA_TSTRING) {
        const char *value = lua_tostring(L, abs);
        for (size_t i = 0; i < count; ++i)
            if (std::strcmp(value, names[i].name) == 0) return names[i].bit;
        LOG_WARN("[mod.npc] spawn.{} 包含未知值 {}", field, value);
    } else if (lua_istable(L, abs)) {
        const int n = static_cast<int>(lua_rawlen(L, abs));
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(L, abs, i);
            mask |= read_spawn_mask_value(L, -1, names, count, field);
            lua_pop(L, 1);
        }
    }
    return mask;
}

/// mod.npc.register{ ... } -> true | nil
/// 保存默认字段/回调/贴图/战利品，交给内核分配 NPC 运行时 ID。
static bool lua_npc_can_move_in(terraria_npc_handle_t *current) {
    auto *entry = npc_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return false;
    lua_State *L = entry->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->can_move_in_ref);
    if (pcall_log(L, 0, 1, "mod.npc.town.can_move_in") != LUA_OK)
        return false;
    const bool allowed = lua_isboolean(L, -1) && lua_toboolean(L, -1);
    lua_pop(L, 1);
    return allowed;
}

static bool read_name_pool(lua_State *L, int table, std::vector<std::string> &names) {
    if (!lua_istable(L, table))
        return false;
    table = lua_absindex(L, table);
    const size_t count = lua_rawlen(L, table);
    if (count > 256)
        return false;

    size_t seen = 0;
    lua_pushnil(L);
    while (lua_next(L, table)) {
        const auto index = lua_isinteger(L, -2) ? lua_tointeger(L, -2) : 0;
        const bool valid = index > 0 && static_cast<size_t>(index) <= count;
        lua_pop(L, 1);
        if (!valid) {
            lua_pop(L, 1);
            return false;
        }
        ++seen;
    }
    if (seen != count)
        return false;

    for (size_t i = 1; i <= count; ++i) {
        lua_rawgeti(L, table, static_cast<lua_Integer>(i));
        size_t length = 0;
        const char *name = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &length) : nullptr;
        const bool valid = name && length > 0 && std::strlen(name) == length;
        if (valid)
            names.emplace_back(name, length);
        lua_pop(L, 1);
        if (!valid)
            return false;
    }
    return true;
}

static bool read_town_names(lua_State *L, LuaNpcEntry *entry) {
    if (lua_isnil(L, -1))
        return true;
    if (!lua_istable(L, -1))
        return false;

    const int table = lua_absindex(L, -1);
    if (lua_rawlen(L, table) > 0) {
        if (!read_name_pool(L, table, entry->town_names[0].names))
            return false;
    } else {
        lua_pushnil(L);
        while (lua_next(L, table)) {
            const int culture = lua_type(L, -2) == LUA_TSTRING
                    ? culture_from_lang_key(lua_tostring(L, -2)) : 0;
            if (culture <= 0 || entry->town_names.count(culture) ||
                !read_name_pool(L, -1, entry->town_names[culture].names)) {
                lua_pop(L, 2);
                return false;
            }
            lua_pop(L, 1);
        }
    }

    for (auto &[culture, pool] : entry->town_names) {
        for (const auto &name : pool.names)
            pool.pointers.push_back(name.c_str());
        entry->town_name_pools.push_back({culture, pool.pointers.data(), pool.pointers.size()});
    }
    entry->extra.town_name_pools = entry->town_name_pools.data();
    entry->extra.town_name_pool_count = entry->town_name_pools.size();
    return true;
}

static bool valid_full_ref(const std::string &s);

static bool read_town_config(lua_State *L, LuaNpcEntry *entry, const lua_mod_handle_t *owner) {
    lua_getfield(L, 1, "town");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        return true;
    }
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    entry->town = true;
    const int town = lua_absindex(L, -1);
    lua_getfield(L, town, "head");
    bool valid = lua_isnil(L, -1) || lua_type(L, -1) == LUA_TSTRING;
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *path = lua_tostring(L, -1);
        entry->town_head_path = resolve_item_image(owner->private_dir, owner->mod_dir, path);
        if (entry->town_head_path.empty())
            LOG_WARN("[mod.npc] {}: 未找到城镇头像贴图 {}", entry->name, path);
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "names");
    if (!read_town_names(L, entry)) {
        LOG_WARN("[mod.npc] {}: invalid town.names", entry->name);
        valid = false;
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "shimmer_texture");
    valid = valid && (lua_isnil(L, -1) || lua_type(L, -1) == LUA_TSTRING);
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *path = lua_tostring(L, -1);
        entry->shimmer_texture_path = resolve_item_image(owner->private_dir, owner->mod_dir, path);
        if (entry->shimmer_texture_path.empty()) {
            LOG_WARN("[mod.npc] {}: 未找到微光贴图 {}", entry->name, path);
            valid = false;
        } else {
            entry->extra.get_shimmer_texture = lua_npc_get_shimmer_texture;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "dialogue");
    valid = valid && (lua_isnil(L, -1) || lua_istable(L, -1));
    if (lua_istable(L, -1)) {
        const size_t count = lua_rawlen(L, -1);
        for (size_t i = 1; i <= count && valid; ++i) {
            lua_rawgeti(L, -1, i);
            const char *text = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
            valid = text && *text;
            if (valid)
                entry->dialogue.emplace_back(text);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "chat");
    valid = valid && (lua_isnil(L, -1) || lua_isfunction(L, -1));
    if (valid && lua_isfunction(L, -1))
        entry->chat_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, town, "biomes");
    valid = valid && (lua_isnil(L, -1) || lua_istable(L, -1));
    if (valid && lua_istable(L, -1)) {
        static const char *const names[] = {
            "forest", "snow", "desert", "jungle", "ocean", "underground", "hallow", "mushroom"
        };
        for (size_t i = 0; i < 8; ++i) {
            lua_getfield(L, -1, names[i]);
            if (!lua_isnil(L, -1)) {
                const char *level = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
                if (level && std::strcmp(level, "love") == 0)
                    entry->biome_affection[i] = 100;
                else if (level && std::strcmp(level, "like") == 0)
                    entry->biome_affection[i] = 50;
                else if (level && std::strcmp(level, "dislike") == 0)
                    entry->biome_affection[i] = -50;
                else if (level && std::strcmp(level, "hate") == 0)
                    entry->biome_affection[i] = -100;
                else
                    valid = false;
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "shop");
    valid = valid && (lua_isnil(L, -1) || lua_istable(L, -1));
    if (valid && lua_istable(L, -1)) {
        const size_t count = lua_rawlen(L, -1);
        valid = count <= 40;
        for (size_t i = 1; i <= count && valid; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_istable(L, -1)) {
                lua_getfield(L, -1, "item");
                const lua_Integer item = lua_tointeger(L, -1);
                LuaNpcEntry::ShopCondition condition;
                if (lua_type(L, -1) == LUA_TSTRING) {
                    size_t length = 0;
                    const char *name = lua_tolstring(L, -1, &length);
                    condition.item_name.assign(name, length);
                    valid = condition.item_name.find('\0') == std::string::npos &&
                            valid_full_ref(condition.item_name);
                } else {
                    valid = lua_isinteger(L, -1) && item > 0 && item <= 32767;
                }
                lua_pop(L, 1);
                lua_getfield(L, -1, "copper");
                const lua_Integer copper = lua_tointeger(L, -1);
                valid = valid && lua_isinteger(L, -1) && copper > 0 && copper <= 100000000;
                lua_pop(L, 1);
                lua_getfield(L, -1, "moon_phase");
                if (!lua_isnil(L, -1)) {
                    const auto phase = lua_tointeger(L, -1);
                    valid = valid && lua_isinteger(L, -1) && phase >= 0 && phase <= 7;
                    if (valid)
                        condition.moon_phase = static_cast<int>(phase);
                }
                lua_pop(L, 1);
                const char *flags[] = {"hardmode", "daytime", "blood_moon"};
                for (size_t flag = 0; flag < 3; ++flag) {
                    lua_getfield(L, -1, flags[flag]);
                    if (!lua_isnil(L, -1)) {
                        valid = valid && lua_isboolean(L, -1);
                        condition.flags[flag] = lua_toboolean(L, -1);
                    }
                    lua_pop(L, 1);
                }
                lua_getfield(L, -1, "condition");
                valid = valid && (lua_isnil(L, -1) || lua_isfunction(L, -1));
                if (valid && lua_isfunction(L, -1))
                    condition.callback = luaL_ref(L, LUA_REGISTRYINDEX);
                else
                    lua_pop(L, 1);
                lua_getfield(L, -1, "price");
                valid = valid && (lua_isnil(L, -1) || lua_isfunction(L, -1));
                if (valid && lua_isfunction(L, -1))
                    condition.price_callback = luaL_ref(L, LUA_REGISTRYINDEX);
                else
                    lua_pop(L, 1);
                if (valid) {
                    entry->shop.push_back({condition.item_name.empty() ? static_cast<int>(item) : 0,
                                           static_cast<int>(copper)});
                    entry->shop_conditions.push_back(condition);
                } else {
                    luaL_unref(L, LUA_REGISTRYINDEX, condition.callback);
                    luaL_unref(L, LUA_REGISTRYINDEX, condition.price_callback);
                }
            } else {
                valid = false;
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "can_move_in");
    valid = valid && (lua_isnil(L, -1) || lua_isfunction(L, -1));
    if (valid && lua_isfunction(L, -1))
        entry->can_move_in_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    /* town.attack：敌怪靠近时主动近战（可选）。
     * damage/knockback/chance/time/frames 均可省略走默认值。 */
    lua_getfield(L, town, "attack");
    valid = valid && (lua_isnil(L, -1) || lua_istable(L, -1));
    if (valid && lua_istable(L, -1)) {
        const int attack = lua_absindex(L, -1);
        auto read_int = [&](const char *key, lua_Integer def) {
            lua_getfield(L, attack, key);
            const lua_Integer value =
                    lua_isinteger(L, -1) ? lua_tointeger(L, -1) : def;
            lua_pop(L, 1);
            return value;
        };
        auto read_num = [&](const char *key, lua_Number def) {
            lua_getfield(L, attack, key);
            const lua_Number value =
                    lua_type(L, -1) == LUA_TNUMBER ? lua_tonumber(L, -1) : def;
            lua_pop(L, 1);
            return value;
        };
        entry->attack.damage = static_cast<int>(read_int("damage", 15));
        entry->attack.knockback = static_cast<float>(read_num("knockback", 3.0));
        entry->attack.average_chance =
                static_cast<int>(read_int("chance", 300));
        entry->attack.attack_time = static_cast<int>(read_int("time", 30));
        entry->attack.frame_count = static_cast<int>(read_int("frames", 4));
        entry->attack.danger_range = static_cast<int>(read_int("danger_range", 200));
        valid = entry->attack.damage > 0 && entry->attack.knockback >= 0 &&
                entry->attack.average_chance > 0 &&
                entry->attack.attack_time > 0 && entry->attack.frame_count >= 0 &&
                entry->attack.danger_range >= 0;
        if (valid)
            entry->has_attack = true;
    }
    lua_pop(L, 2); // attack and town
    return valid;
}

static bool lua_shop_condition(terraria_npc_handle_t *npc, size_t index) {
    auto *entry = npc_from_handle(npc);
    const auto &condition = entry->shop_conditions[index];
    if (condition.callback == LUA_NOREF)
        return true;
    lua_State *L = entry->L;
    if (!call_ctx_alive(L, entry->owner))
        return false;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, condition.callback);
    if (pcall_log(L, 0, 1, "mod.npc.shop.condition") != LUA_OK)
        return false;
    const bool show = lua_isboolean(L, -1) && lua_toboolean(L, -1);
    lua_pop(L, 1);
    return show;
}

static const char *lua_npc_chat(terraria_npc_handle_t *npc, patch_handle_t instance) {
    LuaNpcEntry *entry = npc_from_handle(npc);
    if (!call_ctx_alive(entry->L, entry->owner))
        return nullptr;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->chat_ref);
    push_handle(L, instance);
    if (pcall_log(L, 1, 1, "mod.npc.town.chat") != LUA_OK)
        return nullptr;
    const char *result = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
    if (result)
        entry->chat_text = result;
    lua_pop(L, 1);
    return result ? entry->chat_text.c_str() : nullptr;
}

static int lua_shop_price(terraria_npc_handle_t *npc, size_t index, int base_price) {
    LuaNpcEntry *entry = npc_from_handle(npc);
    const int ref = entry->shop_conditions[index].price_callback;
    if (ref == LUA_NOREF)
        return base_price;
    if (!call_ctx_alive(entry->L, entry->owner))
        return 0;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_pushinteger(L, base_price);
    if (pcall_log(L, 1, 1, "mod.npc.shop.price") != LUA_OK)
        return 0;
    const lua_Integer price = lua_isinteger(L, -1) ? lua_tointeger(L, -1) : 0;
    lua_pop(L, 1);
    return price > 0 && price <= 100000000 ? static_cast<int>(price) : 0;
}

static bool configure_town(LuaNpcEntry *entry) {
    if (!entry->town)
        return true;
    if (!terraria_npc_manager_configure_town)
        return false;
    for (const auto &line : entry->dialogue)
        entry->dialogue_lines.push_back(line.c_str());
    const terraria_npc_town_config_t config{
        entry->dialogue_lines.data(), entry->dialogue_lines.size(),
        entry->shop.data(), entry->shop.size(),
        entry->can_move_in_ref != LUA_NOREF ? lua_npc_can_move_in : nullptr,
        entry->has_attack, entry->attack,
    };
    if (!terraria_npc_manager_configure_town(&entry->npc, &config))
        return false;
    static const char *const biomes[] = {
        "ForestBiome", "SnowBiome", "DesertBiome", "JungleBiome",
        "OceanBiome", "UndergroundBiome", "HallowBiome", "MushroomBiome"
    };
    for (size_t i = 0; i < 8; ++i) {
        if (entry->biome_affection[i] &&
            (!terraria_npc_manager_set_biome_affection ||
             !terraria_npc_manager_set_biome_affection(&entry->npc, biomes[i], entry->biome_affection[i])))
            return false;
    }
    if (entry->chat_ref != LUA_NOREF &&
        (!terraria_npc_manager_set_chat_callback ||
         !terraria_npc_manager_set_chat_callback(&entry->npc, lua_npc_chat)))
        return false;
    for (const auto &condition : entry->shop_conditions) {
        if (condition.price_callback == LUA_NOREF)
            continue;
        if (!terraria_npc_manager_set_shop_price_callback ||
            !terraria_npc_manager_set_shop_price_callback(&entry->npc, lua_shop_price))
            return false;
        break;
    }
    std::vector<terraria_npc_named_offer_t> offers;
    for (size_t i = 0; i < entry->shop_conditions.size(); ++i) {
        const auto &c = entry->shop_conditions[i];
        offers.push_back({c.item_name.empty() ? nullptr : c.item_name.c_str(),
            entry->shop[i].item_id, entry->shop[i].copper, c.moon_phase,
            c.flags[0], c.flags[1], c.flags[2]});
    }
    if (!terraria_npc_manager_set_named_shop(&entry->npc, offers.data(), offers.size(), lua_shop_condition))
        return false;
    if (entry->town_head_path.empty())
        return true;
    return terraria_npc_manager_configure_town_head &&
           terraria_npc_manager_configure_town_head(&entry->npc, lua_npc_get_town_head);
}

static bool valid_full_ref(const std::string &s) {
    const size_t p1 = s.find(':');
    if (p1 == std::string::npos || p1 == 0)
        return false;
    const size_t p2 = s.find(':', p1 + 1);
    return p2 != std::string::npos && p2 > p1 + 1 && p2 + 1 < s.size() &&
           s.find(':', p2 + 1) == std::string::npos;
}

static bool read_id_or_ref(lua_State *L, int idx, int *out_id, std::string *out_ref) {
    if (lua_isinteger(L, idx)) {
        *out_id = static_cast<int>(lua_tointeger(L, idx));
        out_ref->clear();
        return true;
    }
    if (lua_type(L, idx) == LUA_TSTRING) {
        const char *s = lua_tostring(L, idx);
        if (!s || !valid_full_ref(s))
            return false;
        *out_id = 0;
        *out_ref = s;
        return true;
    }
    return false;
}

static int parse_bestiary_kind(lua_State *L, int idx) {
    if (lua_isinteger(L, idx)) {
        const int v = static_cast<int>(lua_tointeger(L, idx));
        return v >= 0 && v <= 3 ? v : -1;
    }
    if (lua_type(L, idx) == LUA_TSTRING) {
        std::string s = lua_tostring(L, idx);
        for (char &c : s)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (s == "auto") return 0;
        if (s == "enemy") return 1;
        if (s == "critter" || s == "passive") return 2;
        if (s == "town" || s == "town_npc" || s == "townnpc") return 3;
    }
    return -1;
}

static bool read_extra_npc_options(lua_State *L, LuaNpcEntry *e) {
    e->extra.shimmer_to_npc = -1;
    e->extra.shimmer_to_item = -1;
    e->extra.outline_r = 120;
    e->extra.outline_g = 220;
    e->extra.outline_b = 255;
    e->extra.outline_a = 230;

    lua_getfield(L, 1, "catch_item");
    bool valid = lua_isnil(L, -1) ||
                 read_id_or_ref(L, -1, &e->extra.catch_item, &e->catch_item_ref);
    if (!lua_isnil(L, -1) && e->catch_item_ref.empty() &&
        (e->extra.catch_item <= 0 || e->extra.catch_item > 32767))
        valid = false;
    lua_pop(L, 1);

    lua_getfield(L, 1, "shimmer");
    if (!lua_isnil(L, -1)) {
        valid = valid && lua_istable(L, -1);
        if (lua_istable(L, -1)) {
            const int t = lua_absindex(L, -1);
            lua_getfield(L, t, "npc");
            if (!lua_isnil(L, -1)) {
                valid = valid && read_id_or_ref(L, -1, &e->extra.shimmer_to_npc,
                                                &e->shimmer_npc_ref);
                if (e->shimmer_npc_ref.empty() && e->extra.shimmer_to_npc < 0)
                    valid = false;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "item");
            if (!lua_isnil(L, -1)) {
                valid = valid && read_id_or_ref(L, -1, &e->extra.shimmer_to_item,
                                                &e->shimmer_item_ref);
                if (e->shimmer_item_ref.empty() && e->extra.shimmer_to_item <= 0)
                    valid = false;
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "rescue");
    if (!lua_isnil(L, -1)) {
        if (lua_istable(L, -1)) {
            const int t = lua_absindex(L, -1);
            lua_getfield(L, t, "once");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isboolean(L, -1);
                e->extra.rescue_once = lua_toboolean(L, -1) != 0;
            } else {
                e->extra.rescue_once = true;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "npc");
            valid = valid && !lua_isnil(L, -1) &&
                    read_id_or_ref(L, -1, &e->extra.rescue_to_npc, &e->rescue_npc_ref);
            lua_pop(L, 1);
        } else {
            e->extra.rescue_once = true;
            valid = valid && read_id_or_ref(L, -1, &e->extra.rescue_to_npc,
                                            &e->rescue_npc_ref);
        }
        if (e->rescue_npc_ref.empty() && e->extra.rescue_to_npc <= 0)
            valid = false;
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "banner");
    if (!lua_isnil(L, -1)) {
        valid = valid && lua_istable(L, -1);
        if (lua_istable(L, -1)) {
            const int t = lua_absindex(L, -1);
            lua_getfield(L, t, "item");
            valid = valid && !lua_isnil(L, -1) &&
                    read_id_or_ref(L, -1, &e->extra.banner_item, &e->banner_item_ref);
            lua_pop(L, 1);
            lua_getfield(L, t, "kills");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isinteger(L, -1) && lua_tointeger(L, -1) > 0 &&
                        lua_tointeger(L, -1) <= 100000000;
                e->extra.kills_to_banner = static_cast<int>(lua_tointeger(L, -1));
            } else {
                e->extra.kills_to_banner = 50;
            }
            lua_pop(L, 1);
            if (e->banner_item_ref.empty() && e->extra.banner_item <= 0)
                valid = false;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "bestiary");
    if (!lua_isnil(L, -1)) {
        if (lua_isboolean(L, -1)) {
            e->extra.bestiary_exclude = lua_toboolean(L, -1) == 0;
        } else if (lua_istable(L, -1)) {
            const int t = lua_absindex(L, -1);
            lua_getfield(L, t, "exclude");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isboolean(L, -1);
                e->extra.bestiary_exclude = lua_toboolean(L, -1) != 0;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "kind");
            if (!lua_isnil(L, -1)) {
                const int kind = parse_bestiary_kind(L, -1);
                if (kind < 0) valid = false;
                else e->extra.bestiary_kind = kind;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "stars");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isinteger(L, -1) && lua_tointeger(L, -1) >= 0 &&
                        lua_tointeger(L, -1) <= 5;
                e->extra.bestiary_stars = static_cast<int>(lua_tointeger(L, -1));
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "quick_unlock");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isboolean(L, -1);
                e->extra.bestiary_quick_unlock = lua_toboolean(L, -1) != 0;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "tags");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_istable(L, -1);
                if (lua_istable(L, -1)) {
                    const size_t n = lua_rawlen(L, -1);
                    for (size_t i = 1; i <= n && valid; ++i) {
                        lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
                        const char *tag = lua_type(L, -1) == LUA_TSTRING
                                ? lua_tostring(L, -1) : nullptr;
                        valid = tag && *tag;
                        if (valid)
                            e->bestiary_tags.emplace_back(tag);
                        lua_pop(L, 1);
                    }
                }
            }
            lua_pop(L, 1);
        } else {
            valid = false;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "interactable");
    if (!lua_isnil(L, -1)) {
        valid = valid && lua_isboolean(L, -1);
        e->extra.interactable = lua_toboolean(L, -1) != 0;
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "outline");
    if (!lua_isnil(L, -1)) {
        if (lua_isboolean(L, -1)) {
            e->extra.outline = lua_toboolean(L, -1) != 0;
        } else if (lua_istable(L, -1)) {
            const int t = lua_absindex(L, -1);
            e->extra.outline = true;
            lua_getfield(L, t, "always");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isboolean(L, -1);
                e->extra.outline_always = lua_toboolean(L, -1) != 0;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "color");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_istable(L, -1) && lua_rawlen(L, -1) >= 3 &&
                        lua_rawlen(L, -1) <= 4;
                if (lua_istable(L, -1)) {
                    uint8_t vals[4] = {e->extra.outline_r, e->extra.outline_g,
                                       e->extra.outline_b, e->extra.outline_a};
                    for (int i = 1; i <= 4; ++i) {
                        lua_rawgeti(L, t, i);
                        if (!lua_isnil(L, -1)) {
                            valid = valid && lua_isinteger(L, -1) &&
                                    lua_tointeger(L, -1) >= 0 && lua_tointeger(L, -1) <= 255;
                            if (valid) vals[i - 1] = static_cast<uint8_t>(lua_tointeger(L, -1));
                        }
                        lua_pop(L, 1);
                    }
                    e->extra.outline_r = vals[0];
                    e->extra.outline_g = vals[1];
                    e->extra.outline_b = vals[2];
                    e->extra.outline_a = vals[3];
                }
            }
            lua_pop(L, 1);
        } else {
            valid = false;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "on_interact");
    if (!lua_isnil(L, -1)) {
        if (lua_isfunction(L, -1)) {
            e->on_interact_ref = luaL_ref(L, LUA_REGISTRYINDEX);
            e->extra.interactable = true;
        } else {
            valid = false;
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }

    return valid;
}

static int l_npc_register(lua_State *L) {
    require_content_registration(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_mod_handle_t *handle = get_handle(L);
    if (!handle)
        return luaL_error(L, "mod handle missing");

    lua_getfield(L, 1, "name");
    const char *name = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
    if (!name || !*name) {
        lua_pop(L, 1);
        return luaL_error(L, "mod.npc.register: 缺少 name");
    }
    const std::string npc_name = name;
    lua_pop(L, 1);

    auto *e = new LuaNpcEntry();
    std::memset(&e->npc, 0, sizeof(e->npc));
    e->extra.shimmer_to_npc = -1;
    e->extra.shimmer_to_item = -1;
    e->on_interact_ref = LUA_NOREF;
    e->owner = handle;
    e->L = L;
    e->name = npc_name;
    e->ai_ref = LUA_NOREF;
    e->on_death_ref = LUA_NOREF;
    e->can_spawn_ref = LUA_NOREF;
    e->registered = false;

    // vanilla_ai：true = 原版 AI 先执行，再调用 ai
    lua_getfield(L, 1, "vanilla_ai");
    const bool vanilla_ai = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    // auto_facing：true = 内核自动把 spriteDirection 同步为 direction
    // （aiStyle == 7 的城镇 NPC 无需声明，内核恒自动处理）
    lua_getfield(L, 1, "auto_facing");
    e->npc.auto_facing = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    lua_getfield(L, 1, "spawn");
    if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "weight");
        e->npc.spawn_weight = static_cast<float>(luaL_optnumber(L, -1, 1.0));
        lua_pop(L, 1);
        if (e->npc.spawn_weight < 0.0f) e->npc.spawn_weight = 0.0f;

        static const SpawnMaskName times[] = {
            {"day", TEF_NPC_SPAWN_DAY}, {"night", TEF_NPC_SPAWN_NIGHT},
        };
        static const SpawnMaskName depths[] = {
            {"surface", TEF_NPC_SPAWN_SURFACE},
            {"underground", TEF_NPC_SPAWN_UNDERGROUND},
            {"cavern", TEF_NPC_SPAWN_CAVERN},
            {"underworld", TEF_NPC_SPAWN_UNDERWORLD},
        };
        static const SpawnMaskName biomes[] = {
            {"forest", TEF_NPC_SPAWN_FOREST}, {"desert", TEF_NPC_SPAWN_DESERT},
            {"snow", TEF_NPC_SPAWN_SNOW}, {"jungle", TEF_NPC_SPAWN_JUNGLE},
            {"ocean", TEF_NPC_SPAWN_OCEAN}, {"mushroom", TEF_NPC_SPAWN_MUSHROOM},
            {"hallow", TEF_NPC_SPAWN_HALLOW}, {"corruption", TEF_NPC_SPAWN_CORRUPTION},
            {"crimson", TEF_NPC_SPAWN_CRIMSON}, {"meteor", TEF_NPC_SPAWN_METEOR},
            {"dungeon", TEF_NPC_SPAWN_DUNGEON},
        };
        lua_getfield(L, -1, "time");
        e->npc.spawn_time = read_spawn_mask_value(L, -1, times, 2, "time");
        lua_pop(L, 1);
        lua_getfield(L, -1, "depth");
        e->npc.spawn_depth = read_spawn_mask_value(L, -1, depths, 4, "depth");
        lua_pop(L, 1);
        lua_getfield(L, -1, "biomes");
        e->npc.spawn_biomes = read_spawn_mask_value(L, -1, biomes, 11, "biomes");
        lua_pop(L, 1);
        lua_getfield(L, -1, "can_spawn");
        if (lua_isfunction(L, -1))
            e->can_spawn_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        else
            lua_pop(L, 1);
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "frames");
    e->npc.frames = static_cast<int>(luaL_optinteger(L, -1, 0));
    lua_pop(L, 1);
    if (e->npc.frames < 0)
        e->npc.frames = 0;

    static const char *const metadata[] = {
        "name", "texture", "boss_head", "frames", "hit_sound", "death_sound",
        "ai", "pre_ai", "post_ai", "pre_draw", "post_draw", "vanilla_scaling", "difficulty_stats", "find_frame", "on_spawn",
        "vanilla_ai", "auto_facing", "language", "loot", "on_death",
        "on_kill", "spawn", "town",
        "catch_item", "shimmer", "rescue", "banner", "bestiary",
        "interactable", "outline", "outline_texture", "on_interact",
    };
    read_flat_content_fields(L, 1, "NPC", "mod.npc.register",
                             npc_name.c_str(), metadata,
                             sizeof(metadata) / sizeof(metadata[0]), e->defaults);

    bool has_difficulty_stats = false;
    lua_getfield(L, 1, "difficulty_stats");
    if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TTABLE);
        static const char *const tiers[] = {"journey", "classic", "expert", "master", "legendary"};
        validate_content_keys(L, lua_gettop(L), "mod.npc.difficulty_stats", npc_name.c_str(), tiers, 5);
        static const char *const stats[] = {"lifeMax", "damage", "defense", "knockBackResist", "value"};
        for (int i = 0; i < 5; ++i) {
            lua_getfield(L, -1, tiers[i]);
            if (!lua_isnil(L, -1)) {
                luaL_checktype(L, -1, LUA_TTABLE);
                const int table = lua_gettop(L);
                validate_content_keys(L, table, "mod.npc.difficulty_stats", npc_name.c_str(), stats, 5);
                read_flat_content_fields(L, table, "NPC", "mod.npc.difficulty_stats",
                                         npc_name.c_str(), nullptr, 0, e->difficulty_stats[i]);
                has_difficulty_stats |= !e->difficulty_stats[i].empty();
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "ai");
    if (lua_isfunction(L, -1))
        e->ai_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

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
    lua_getfield(L, 1, "find_frame");
    if (lua_isfunction(L, -1))
        e->find_frame_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);
    lua_getfield(L, 1, "on_spawn");
    if (lua_isfunction(L, -1))
        e->on_spawn_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "on_death");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, 1, "on_kill");
    }
    if (lua_isfunction(L, -1))
        e->on_death_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "loot");
    if (lua_istable(L, -1)) {
        const int n = (int)lua_rawlen(L, -1);
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_istable(L, -1)) {
                LuaNpcLoot l;
                lua_getfield(L, -1, "id");
                read_npc_item_ref(L, -1, &l.item_id, &l.item_name);
                lua_pop(L, 1);
                if (l.item_id <= 0 && l.item_name.empty()) {
                    lua_getfield(L, -1, "item");
                    read_npc_item_ref(L, -1, &l.item_id, &l.item_name);
                    lua_pop(L, 1);
                }
                if (l.item_id <= 0 && l.item_name.empty()) {
                    lua_getfield(L, -1, "name");
                    read_npc_item_ref(L, -1, &l.item_id, &l.item_name);
                    lua_pop(L, 1);
                }

                lua_getfield(L, -1, "count");
                if (lua_isnil(L, -1)) {
                    lua_pop(L, 1);
                    lua_getfield(L, -1, "stack");
                }
                if (lua_isnumber(L, -1)) {
                    const int c = static_cast<int>(lua_tointeger(L, -1));
                    if (c > 0)
                        l.min_stack = l.max_stack = c;
                }
                lua_pop(L, 1);

                lua_getfield(L, -1, "min_stack");
                if (lua_isnil(L, -1)) {
                    lua_pop(L, 1);
                    lua_getfield(L, -1, "min");
                }
                if (lua_isnumber(L, -1)) {
                    const int v = static_cast<int>(lua_tointeger(L, -1));
                    if (v > 0)
                        l.min_stack = v;
                }
                lua_pop(L, 1);

                lua_getfield(L, -1, "max_stack");
                if (lua_isnil(L, -1)) {
                    lua_pop(L, 1);
                    lua_getfield(L, -1, "max");
                }
                if (lua_isnumber(L, -1)) {
                    const int v = static_cast<int>(lua_tointeger(L, -1));
                    if (v > 0)
                        l.max_stack = v;
                }
                lua_pop(L, 1);
                if (l.max_stack < l.min_stack)
                    l.max_stack = l.min_stack;

                lua_getfield(L, -1, "chance_numerator");
                lua_getfield(L, -2, "chance_denominator");
                if (lua_isnumber(L, -2) || lua_isnumber(L, -1)) {
                    l.chance_num = static_cast<int>(luaL_optinteger(L, -2, 1));
                    l.chance_den = static_cast<int>(luaL_optinteger(L, -1, 1));
                    if (l.chance_den <= 0)
                        l.chance_den = 1;
                    lua_pop(L, 2);
                } else {
                    lua_pop(L, 2);
                    lua_getfield(L, -1, "chance");
                    if (lua_isnumber(L, -1)) {
                        double p = lua_tonumber(L, -1);
                        if (p < 0.0) p = 0.0;
                        if (p > 1.0) p = 1.0;
                        l.chance_den = 10000;
                        l.chance_num = static_cast<int>(std::lround(p * 10000.0));
                    }
                    lua_pop(L, 1);
                }

                lua_getfield(L, -1, "condition");
                if (lua_isfunction(L, -1))
                    l.condition_ref = luaL_ref(L, LUA_REGISTRYINDEX);
                else
                    lua_pop(L, 1);

                if (l.item_id > 0 || !l.item_name.empty())
                    e->loot.push_back(l);
                else {
                    luaL_unref(L, LUA_REGISTRYINDEX, l.condition_ref);
                    LOG_WARN("[mod.npc] {}: loot 需要物品 id 或物品名", npc_name);
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "language");
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            if (lua_type(L, -2) == LUA_TSTRING) {
                const int culture = culture_from_lang_key(lua_tostring(L, -2));
                if (culture > 0) {
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        e->lang[culture].first = lua_tostring(L, -1);
                    } else if (lua_istable(L, -1)) {
                        lua_getfield(L, -1, "rescue_thanks");
                        if (lua_type(L, -1) == LUA_TSTRING)
                            e->rescue_lines[culture] = lua_tostring(L, -1);
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "no_home");
                        if (lua_type(L, -1) == LUA_TSTRING)
                            e->housing_lines[culture] = lua_tostring(L, -1);
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "mood");
                        if (lua_istable(L, -1)) {
                            // 每句独立覆盖，省略时沿用对应语言的兜底台词。
                            lua_pushnil(L);
                            while (lua_next(L, -2)) {
                                if (lua_type(L, -2) == LUA_TSTRING &&
                                    lua_type(L, -1) == LUA_TSTRING)
                                    e->mood_lines[lua_tostring(L, -2)][culture] = lua_tostring(L, -1);
                                lua_pop(L, 1);
                            }
                        }
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "name");
                        if (lua_type(L, -1) == LUA_TSTRING)
                            e->lang[culture].first = lua_tostring(L, -1);
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "bestiary");
                        if (lua_type(L, -1) != LUA_TSTRING) {
                            lua_pop(L, 1);
                            lua_getfield(L, -1, "flavor");
                        }
                        if (lua_type(L, -1) != LUA_TSTRING) {
                            lua_pop(L, 1);
                            lua_getfield(L, -1, "description");
                        }
                        if (lua_type(L, -1) == LUA_TSTRING)
                            e->lang[culture].second = lua_tostring(L, -1);
                        lua_pop(L, 1);
                    }
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "texture");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *rel = lua_tostring(L, -1);
        e->texture_path = resolve_item_image(handle->private_dir, handle->mod_dir, rel);
        if (e->texture_path.empty())
            LOG_WARN("[mod.npc] {}: 未找到贴图 {}", npc_name, rel);
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "boss_head");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *rel = lua_tostring(L, -1);
        e->boss_head_path = resolve_item_image(handle->private_dir, handle->mod_dir, rel);
        if (e->boss_head_path.empty())
            LOG_WARN("[mod.npc] {}: 未找到 Boss 头像贴图 {}", npc_name, rel);
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "hit_sound");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const std::string name = lua_tostring(L, -1);
        if (is_sound_file(name))
            e->hit_wav = load_bound_sound(L, name.c_str());
        else
            e->hit_sound = name;
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "death_sound");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const std::string name = lua_tostring(L, -1);
        if (is_sound_file(name))
            e->death_wav = load_bound_sound(L, name.c_str());
        else
            e->death_sound = name;
    }
    lua_pop(L, 1);

    e->npc.parent_modloader_id = LUALOADER_PKG_ID;
    e->npc.parent_id = handle->mod_id.c_str();
    e->npc.internal_name = e->name.c_str();
    e->npc.runtime_id = -1;
    e->npc.ai_after_vanilla = vanilla_ai;
    e->npc.npc_ops.early_init = nullptr;
    e->npc.npc_ops.init_static = lua_npc_init_static;
    e->npc.npc_ops.set_defaults = nullptr;
    e->npc.npc_ops.ai = (e->ai_ref != LUA_NOREF) ? lua_npc_ai : nullptr;
    e->npc.npc_ops.get_texture = lua_npc_get_texture;
    e->npc.npc_ops.get_boss_head = lua_npc_get_boss_head;
    e->npc.npc_ops.on_death = (e->on_death_ref != LUA_NOREF) ? lua_npc_on_death : nullptr;
    e->npc.npc_ops.can_spawn = (e->can_spawn_ref != LUA_NOREF) ? lua_npc_can_spawn : nullptr;

    bool valid_extra = read_extra_npc_options(L, e);
    if (e->on_interact_ref != LUA_NOREF) {
        e->extra.on_interact = lua_npc_interact;
    }
    lua_getfield(L, 1, "outline_texture");
    if (!lua_isnil(L, -1)) {
        if (lua_type(L, -1) == LUA_TSTRING)
            e->outline_path = resolve_item_image(handle->private_dir, handle->mod_dir,
                                                 lua_tostring(L, -1));
        if (e->outline_path.empty()) {
            LOG_ERROR("[mod.npc] {}: outline_texture requires a readable PNG", npc_name);
            valid_extra = false;
        } else {
            e->extra.outline = true;
            e->extra.outline_texture_path = e->outline_path.c_str();
        }
    }
    lua_pop(L, 1);
    const bool valid_town = valid_extra && read_town_config(L, e, handle);
    e->extra.close_interaction_chat = !e->town;
    if (!valid_extra)
        LOG_ERROR("[mod.npc] {}: 扩展配置字段类型或值无效", npc_name);
    const bool registered = valid_town && terraria_npc_manager_register_npc(&e->npc);
    const bool defaults_ok = registered &&
        register_content_defaults(TERRARIA_CONTENT_NPC, &e->npc, e->defaults);
    std::vector<terraria_npc_loot_t> loot_rules;
    for (const auto &l : e->loot)
        loot_rules.push_back({l.item_name.empty() ? nullptr : l.item_name.c_str(), l.item_id,
            l.chance_num, l.chance_den, l.min_stack, l.max_stack, lua_npc_loot_condition});
    const bool loot_ok = defaults_ok && (loot_rules.empty() ||
        terraria_npc_manager_set_loot(&e->npc, loot_rules.data(), loot_rules.size()));
    const bool sounds_ok = loot_ok &&
        (e->hit_sound.empty() || terraria_content_bind_vanilla_sound(TERRARIA_CONTENT_NPC, &e->npc, "HitSound", e->hit_sound.c_str())) &&
        (e->death_sound.empty() || terraria_content_bind_vanilla_sound(TERRARIA_CONTENT_NPC, &e->npc, "DeathSound", e->death_sound.c_str())) &&
        (!(e->hit_wav || e->death_wav) ||
        (terraria_content_bind_sound &&
         (!e->hit_wav || terraria_content_bind_sound(TERRARIA_CONTENT_NPC, &e->npc,
             TERRARIA_SOUND_HIT, bound_sound_source(e->hit_wav))) &&
         (!e->death_wav || terraria_content_bind_sound(TERRARIA_CONTENT_NPC, &e->npc,
             TERRARIA_SOUND_DEATH, bound_sound_source(e->death_wav)))));
    const bool callbacks_ok = sounds_ok &&
        ((e->pre_ai_ref == LUA_NOREF && e->post_ai_ref == LUA_NOREF) ||
         (terraria_npc_manager_set_ai_callbacks &&
          terraria_npc_manager_set_ai_callbacks(
              &e->npc, e->pre_ai_ref == LUA_NOREF ? nullptr : lua_npc_pre_ai,
              e->post_ai_ref == LUA_NOREF ? nullptr : lua_npc_post_ai)));
    const bool frame_ok = callbacks_ok &&
        (e->find_frame_ref == LUA_NOREF ||
         (terraria_npc_manager_set_frame_callback &&
          terraria_npc_manager_set_frame_callback(&e->npc, lua_npc_find_frame)));
    const bool spawn_ok = frame_ok &&
        (e->on_spawn_ref == LUA_NOREF ||
         (terraria_npc_manager_set_spawn_callback &&
          terraria_npc_manager_set_spawn_callback(&e->npc, lua_npc_on_spawn)));
    const bool draw_ok = spawn_ok &&
        ((e->pre_draw_ref == LUA_NOREF && e->post_draw_ref == LUA_NOREF) ||
         (terraria_npc_manager_set_draw_callbacks &&
          terraria_npc_manager_set_draw_callbacks(
              &e->npc, e->pre_draw_ref == LUA_NOREF ? nullptr : lua_npc_pre_draw,
              e->post_draw_ref == LUA_NOREF ? nullptr : lua_npc_post_draw)));
    lua_getfield(L, 1, "vanilla_scaling");
    const bool vanilla_scaling = lua_toboolean(L, -1);
    lua_pop(L, 1);
    const bool scaling_ok = draw_ok && (!vanilla_scaling ||
        (terraria_npc_manager_enable_scaling && terraria_npc_manager_enable_scaling(&e->npc)));
    bool difficulty_ok = scaling_ok;
    if (difficulty_ok && has_difficulty_stats) {
        difficulty_ok = terraria_content_set_npc_difficulty_default != nullptr;
        for (int tier = 0; difficulty_ok && tier < 5; ++tier) {
            for (const auto &field : e->difficulty_stats[tier]) {
                difficulty_ok = terraria_content_set_npc_difficulty_default(
                    &e->npc, tier, field.name.c_str(), field.type, &field.value);
                if (!difficulty_ok)
                    break;
            }
        }
    }
    if (!difficulty_ok || !configure_town(e)) {
        if (registered)
            terraria_npc_manager_unregister_npc(&e->npc);
        luaL_unref(L, LUA_REGISTRYINDEX, e->can_move_in_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->chat_ref);
        for (const auto &condition : e->shop_conditions)
            luaL_unref(L, LUA_REGISTRYINDEX, condition.callback);
        for (const auto &condition : e->shop_conditions)
            luaL_unref(L, LUA_REGISTRYINDEX, condition.price_callback);
        for (const auto &loot : e->loot)
            luaL_unref(L, LUA_REGISTRYINDEX, loot.condition_ref);
        LOG_ERROR("[mod.npc] {}: 注册失败", npc_name);
        if (e->ai_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->ai_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->pre_ai_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->post_ai_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->pre_draw_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->post_draw_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->find_frame_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->on_spawn_ref);
        if (e->on_death_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->on_death_ref);
        if (e->can_spawn_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->can_spawn_ref);
        if (e->on_interact_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->on_interact_ref);
        unref_default_values(L, e->defaults);
        for (auto &stats : e->difficulty_stats)
            unref_default_values(L, stats);
        delete e;
        lua_pushnil(L);
        return 1;
    }

    e->registered = true;
    g_lua_npcs.push_back(e);
    update_npc_language(e);
    lua_pushboolean(L, true);
    return 1;
}

/// mod.npc.spawn(name, x, y) -> index | nil
/// 在指定世界坐标生成完整名称对应的 NPC。
static int l_npc_spawn(lua_State *L) {
    const char *name = check_content_reference(L, 1);
    const float x = static_cast<float>(luaL_checknumber(L, 2));
    const float y = static_cast<float>(luaL_checknumber(L, 3));
    const int id = resolve_content_id(TERRARIA_CONTENT_NPC, name);
    const int index = id >= 0 ? terraria_npc_manager_spawn(id, x, y) : -1;
    if (index >= 0)
        lua_pushinteger(L, index);
    else
        lua_pushnil(L);
    return 1;
}

/// mod.npc.is_rescued(name) -> bool
static int l_npc_is_rescued(lua_State *L) {
    const char *name = check_content_reference(L, 1);
    const int id = resolve_content_id(TERRARIA_CONTENT_NPC, name);
    const bool rescued = id >= 0 && terraria_npc_manager_is_npc_rescued &&
                         terraria_npc_manager_is_npc_rescued(id);
    lua_pushboolean(L, rescued ? 1 : 0);
    return 1;
}

/// mod.npc.drop_item(id, x, y[, stack]) -> 在指定位置生成掉落物
static int l_npc_drop_item(lua_State *L) {
    const int id = lua_type(L, 1) == LUA_TSTRING
                       ? resolve_content_id(TERRARIA_CONTENT_ITEM, check_content_reference(L, 1))
                       : static_cast<int>(luaL_checkinteger(L, 1));
    if (id <= 0) {
        lua_pushnil(L);
        return 1;
    }
    const float x = (float)luaL_checknumber(L, 2);
    const float y = (float)luaL_checknumber(L, 3);
    const int count = (int)luaL_optinteger(L, 4, 1);
    const int index = terraria_npc_manager_drop_item(id, x, y, count);
    if (index >= 0)
        lua_pushinteger(L, index);
    else
        lua_pushnil(L);
    return 1;
}

static const luaL_Reg mod_npc_functions[] = {
    {"register", l_npc_register},    {"spawn", l_npc_spawn},       {"drop_item", l_npc_drop_item},
    {"is_rescued", l_npc_is_rescued},
    {nullptr, nullptr},
};

/// 注销某个 Mod 的所有 NPC：内核注销 → 释放 Lua 引用/托管句柄 → 删条目。
void unregister_npcs(lua_mod_handle_t *handle) {
    if (!handle)
        return;
    for (size_t i = g_lua_npcs.size(); i-- > 0;) {
        LuaNpcEntry *e = g_lua_npcs[i];
        if (e->owner != handle)
            continue;
        if (e->registered)
            terraria_npc_manager_unregister_npc(&e->npc);
        if (handle->L) {
            if (e->ai_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->ai_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->pre_ai_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->post_ai_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->pre_draw_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->post_draw_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->find_frame_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->on_spawn_ref);
            if (e->on_death_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->on_death_ref);
            if (e->can_spawn_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->can_spawn_ref);
            if (e->on_interact_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->on_interact_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->can_move_in_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->chat_ref);
            for (const auto &condition : e->shop_conditions)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, condition.callback);
            for (const auto &condition : e->shop_conditions)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, condition.price_callback);
            for (const auto &loot : e->loot)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, loot.condition_ref);
            unref_default_values(handle->L, e->defaults);
            for (auto &stats : e->difficulty_stats)
                unref_default_values(handle->L, stats);
        }
        terraria_language_manager_remove_texts(e);
        delete e;
        g_lua_npcs.erase(g_lua_npcs.begin() + static_cast<long>(i));
    }
}

/// 把 mod.npc 相关函数注册到当前 table。
void add_npc(lua_State *L) {
    luaL_setfuncs(L, mod_npc_functions, 0);
}

} // namespace lualoader::lua_api
