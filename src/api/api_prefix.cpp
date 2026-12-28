#include "api_internal.hpp"
#include "tefkernel/terraria/wrapper/prefix_manager.h"
#include "tefkernel/terraria/wrapper/language_manager.h"

namespace lualoader::lua_api {

struct LuaPrefix {
    terraria_prefix_handle_t prefix{};
    lua_mod_handle_t *owner;
    std::string name;
    std::map<int, std::string> translations;
    float damage = 1, knockback = 1, use_time = 1, scale = 1;
    float shoot_speed = 1, mana = 1, value = 1, weight = 1;
    int crit = 0, tag_damage = 0, armor_penetration = 0;
    int can_roll_ref = LUA_NOREF, weight_ref = LUA_NOREF;
};

static std::vector<LuaPrefix *> prefixes;
static void update_prefix_language(LuaPrefix *entry) {
    const std::string category = "prefix_name_" + std::string(LUALOADER_PKG_ID) + "_" + entry->owner->mod_id;
    for (int c = 1; c <= 12; ++c) {
        auto text = entry->translations.find(c);
        if (text == entry->translations.end()) text = entry->translations.find(1);
        terraria_language_manager_set_text(entry, static_cast<language_culture_t>(c),
            category.c_str(), entry->name.c_str(),
            text == entry->translations.end() ? entry->name.c_str() : text->second.c_str());
    }
}

static float roll_chance(terraria_prefix_handle_t *prefix, patch_handle_t item) {
    auto *entry = reinterpret_cast<LuaPrefix *>(prefix);
    if (entry->weight_ref == LUA_NOREF || !call_ctx_alive(entry->owner->L, entry->owner))
        return entry->weight;
    lua_State *L = entry->owner->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->weight_ref);
    push_handle(L, item);
    if (pcall_log(L, 1, 1, "mod.prefix.weight") != LUA_OK) return 0;
    float weight = lua_isnumber(L, -1) ? (float)lua_tonumber(L, -1) : 0;
    lua_pop(L, 1);
    return weight;
}

static bool can_roll(terraria_prefix_handle_t *prefix, patch_handle_t item) {
    auto *entry = reinterpret_cast<LuaPrefix *>(prefix);
    if (entry->can_roll_ref == LUA_NOREF) return true;
    lua_State *L = entry->owner->L;
    if (!call_ctx_alive(L, entry->owner)) return false;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->can_roll_ref);
    push_handle(L, item);
    if (pcall_log(L, 1, 1, "mod.prefix.can_roll") != LUA_OK) return false;
    bool allowed = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return allowed;
}

static bool apply_stats(terraria_prefix_handle_t *prefix, patch_handle_t item,
                        float *damage, float *knockback, float *use_time, float *scale,
                        float *shoot_speed, float *mana, int *crit, int *tag_damage,
                        int *armor_penetration) {
    (void)item;
    auto *entry = reinterpret_cast<LuaPrefix *>(prefix);
    *damage = entry->damage;
    *knockback = entry->knockback;
    *use_time = entry->use_time;
    *scale = entry->scale;
    *shoot_speed = entry->shoot_speed;
    *mana = entry->mana;
    *crit = entry->crit;
    *tag_damage = entry->tag_damage;
    *armor_penetration = entry->armor_penetration;
    return true;
}

static void modify_value(terraria_prefix_handle_t *prefix, patch_handle_t item, float *value) {
    (void)item;
    *value = reinterpret_cast<LuaPrefix *>(prefix)->value;
}

static int register_prefix(lua_State *L) {
    require_content_registration(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    auto *owner = get_handle(L);
    lua_getfield(L, 1, "name");
    const char *name = luaL_checkstring(L, -1);
    std::string internal_name = name;
    lua_pop(L, 1);
    if (internal_name.empty())
        return luaL_error(L, "mod.prefix.register: 名称不能为空");

    static const char *const categories[] = {
        "melee", "spear", "ranged", "magic", "summon", "thrown", "accessory", "any", nullptr
    };
    lua_getfield(L, 1, "category");
    const int category = luaL_checkoption(L, -1, nullptr, categories) + 1;
    lua_pop(L, 1);

    auto *entry = new LuaPrefix();
    entry->owner = owner;
    entry->name = internal_name;
    const auto number = [&](const char *key, float &out) {
        lua_getfield(L, 1, key);
        if (lua_isnumber(L, -1))
            out = static_cast<float>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    };
    const auto integer = [&](const char *key, int &out) {
        lua_getfield(L, 1, key);
        if (lua_isinteger(L, -1))
            out = static_cast<int>(lua_tointeger(L, -1));
        lua_pop(L, 1);
    };
    number("damage", entry->damage);
    number("knockback", entry->knockback);
    number("use_time", entry->use_time);
    number("scale", entry->scale);
    number("shoot_speed", entry->shoot_speed);
    number("mana", entry->mana);
    number("value", entry->value);
    lua_getfield(L, 1, "weight");
    if (lua_isfunction(L, -1))
        entry->weight_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else {
        if (lua_isnumber(L, -1)) entry->weight = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
    }
    lua_getfield(L, 1, "can_roll");
    if (lua_isfunction(L, -1))
        entry->can_roll_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);
    integer("crit", entry->crit);
    integer("tag_damage", entry->tag_damage);
    integer("armor_penetration", entry->armor_penetration);

    lua_getfield(L, 1, "language");
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            if (lua_type(L, -2) == LUA_TSTRING && lua_type(L, -1) == LUA_TSTRING) {
                const int culture = culture_from_lang_key(lua_tostring(L, -2));
                if (culture > 0)
                    entry->translations[culture] = lua_tostring(L, -1);
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    entry->prefix.parent_modloader_id = LUALOADER_PKG_ID;
    entry->prefix.parent_id = owner->mod_id.c_str();
    entry->prefix.internal_name = entry->name.c_str();
    entry->prefix.runtime_id = -1;
    entry->prefix.category = static_cast<terraria_prefix_category_t>(category);
    entry->prefix.prefix_ops.roll_chance = roll_chance;
    entry->prefix.prefix_ops.can_roll = can_roll;
    entry->prefix.prefix_ops.apply_stats = apply_stats;
    entry->prefix.prefix_ops.modify_value = modify_value;
    if (!terraria_prefix_manager_register_prefix || !terraria_prefix_manager_unregister_prefix ||
        !terraria_prefix_manager_register_prefix(&entry->prefix)) {
        luaL_unref(L, LUA_REGISTRYINDEX, entry->can_roll_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, entry->weight_ref);
        delete entry;
        return luaL_error(L, "mod.prefix.register: 内核注册失败");
    }
    prefixes.push_back(entry);
    update_prefix_language(entry);
    return 0;
}

void add_prefix(lua_State *L) {
    lua_pushcfunction(L, register_prefix);
    lua_setfield(L, -2, "register");
}

void unregister_prefixes(lua_mod_handle_t *owner) {
    for (size_t i = prefixes.size(); i-- > 0;) {
        LuaPrefix *entry = prefixes[i];
        if (entry->owner != owner)
            continue;
        terraria_prefix_manager_unregister_prefix(&entry->prefix);
        terraria_language_manager_remove_texts(entry);
        luaL_unref(owner->L, LUA_REGISTRYINDEX, entry->can_roll_ref);
        luaL_unref(owner->L, LUA_REGISTRYINDEX, entry->weight_ref);
        prefixes.erase(prefixes.begin() + i);
        delete entry;
    }
}

void shutdown_prefix_hooks() {
    for (auto *entry : prefixes) terraria_language_manager_remove_texts(entry);
}

} // namespace lualoader::lua_api
