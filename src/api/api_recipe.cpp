#include "api_internal.hpp"

#include <algorithm>
#include <climits>
#include <memory>

namespace lualoader::lua_api {

// ---------------- mod.recipe：任意配方（含原版物品） ----------------
//
// 在 load() 中登记，等原版构建配方表时再解析物品、图格和材料组。

struct ContentReference {
    int vanilla_id{-1};
    std::string name;
};


static ContentReference read_reference(lua_State *L, int fallback) {
    if (lua_type(L, -1) == LUA_TSTRING) {
        return {-1, check_content_reference(L, -1)};
    }
    return {static_cast<int>(luaL_optinteger(L, -1, fallback)), {}};
}

struct RecipeMaterial {
    ContentReference item;
    std::string group;
    int count;
};

struct LuaRecipeCondition {
    lua_State *state;
    lua_mod_handle_t *owner;
    int ref;
};

struct LuaRecipeEntry {
    lua_mod_handle_t *owner;
    ContentReference result;
    unsigned int environment = 0;
    int result_stack;
    ContentReference station;
    std::vector<RecipeMaterial> materials;
    std::unique_ptr<LuaRecipeCondition> condition;
};

static std::vector<LuaRecipeEntry> g_lua_recipes;

struct LuaRecipeGroup {
    lua_mod_handle_t *owner;
    std::string reference;
    std::string label_key;
    std::vector<ContentReference> items;
    int group_id = -1;
    int placeholder = -1;
};

static std::vector<LuaRecipeGroup> g_lua_recipe_groups;
static bool g_recipe_hooked = false;

static bool check_recipe_condition(patch_handle_t player, void *user) {
    auto *condition = static_cast<LuaRecipeCondition *>(user);
    lua_State *L = condition->state;
    if (!call_ctx_alive(L, condition->owner))
        return false;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, condition->ref);
    push_handle(L, player);
    if (pcall_log(L, 1, 1, "mod.recipe.condition") != LUA_OK)
        return false;
    const bool allowed = lua_isboolean(L, -1) && lua_toboolean(L, -1);
    lua_pop(L, 1);
    return allowed;
}

/// 在游戏构建配方表时提交给内核解析名称。
static void lua_recipe_apply() {
    terraria_recipe_apply_named_groups();
    auto ref = [](const ContentReference &r) -> terraria_recipe_ref_t {
        return {r.vanilla_id, r.name.empty() ? nullptr : r.name.c_str()};
    };
    for (const auto &r : g_lua_recipes) {
        std::vector<terraria_recipe_ingredient_t> materials;
        for (const auto &m : r.materials)
            materials.push_back({ref(m.item), m.count, m.group.empty() ? nullptr : m.group.c_str()});
        const terraria_recipe_config_t config{ref(r.result), r.result_stack, ref(r.station),
            materials.data(), materials.size(), r.environment};
        if (!terraria_recipe_add_config(&config, r.condition ? check_recipe_condition : nullptr,
                                        r.condition.get()))
            LOG_WARN("[mod.recipe] {}: unresolved or invalid recipe", r.owner->mod_id);
    }
}

/// 懒注册内核回调；全局只注册一次。
static void ensure_recipe_hooks() {
    if (g_recipe_hooked)
        return;
    g_recipe_hooked = true;
    terraria_recipe_manager_register_callback(lua_recipe_apply);
}

static int l_recipe_register_group(lua_State *L) {
    require_content_registration(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    if (!terraria_recipe_register_group)
        return luaL_error(L, "Custom recipe groups require a compatible TEFKernel");

    lua_getfield(L, 1, "name");
    size_t length = 0;
    const char *name = luaL_checklstring(L, -1, &length);
    if (length == 0 || std::strlen(name) != length || std::strchr(name, ':'))
        return luaL_error(L, "Invalid recipe group name");
    lua_getfield(L, 1, "label_key");
    const char *label_key = luaL_checkstring(L, -1);
    if (!*label_key)
        return luaL_error(L, "A recipe group needs a localization key");
    lua_getfield(L, 1, "items");
    luaL_checktype(L, -1, LUA_TTABLE);
    const size_t count = lua_rawlen(L, -1);
    if (count == 0 || count > INT_MAX)
        return luaL_error(L, "Invalid recipe group size");
    for (size_t i = 1; i <= count; ++i) {
        lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
        if (lua_type(L, -1) == LUA_TSTRING) {
            check_content_reference(L, -1);
        } else if (!lua_isinteger(L, -1) || lua_tointeger(L, -1) <= 0 ||
                   lua_tointeger(L, -1) > INT_MAX) {
            return luaL_error(L, "Recipe group members must be item IDs or full names");
        }
        lua_pop(L, 1);
    }

    auto *owner = get_handle(L);
    if (!owner)
        return luaL_error(L, "mod handle missing");
    std::string reference = std::string(LUALOADER_PKG_ID) + ":" + owner->mod_id + ":" + name;
    for (const auto &group : g_lua_recipe_groups) {
        if (group.reference == reference) {
            LOG_WARN("Duplicate recipe group {}", reference);
            lua_pushboolean(L, false);
            return 1;
        }
    }

    LuaRecipeGroup group{owner, std::move(reference), label_key, {}};
    group.items.reserve(count);
    for (size_t i = 1; i <= count; ++i) {
        lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
        auto item = read_reference(L, -1);
        const auto duplicate = std::find_if(group.items.begin(), group.items.end(),
            [&item](const auto &member) {
                return member.vanilla_id == item.vanilla_id && member.name == item.name;
            });
        if (duplicate == group.items.end())
            group.items.push_back(std::move(item));
        lua_pop(L, 1);
    }
    std::vector<terraria_recipe_ref_t> members;
    for (const auto &item : group.items)
        members.push_back({item.vanilla_id, item.name.empty() ? nullptr : item.name.c_str()});
    if (!terraria_recipe_register_named_group(group.reference.c_str(), group.label_key.c_str(),
                                               members.data(), members.size())) {
        lua_pushboolean(L, false);
        return 1;
    }
    ensure_recipe_hooks();
    g_lua_recipe_groups.push_back(std::move(group));
    lua_pushboolean(L, true);
    return 1;
}

/// 注销内核回调（加载器关闭时调用）。
void shutdown_recipe_hooks() {
    if (!g_recipe_hooked)
        return;
    if (terraria_recipe_manager_unregister_callback)
        terraria_recipe_manager_unregister_callback(lua_recipe_apply);
    g_recipe_hooked = false;
}

static int l_recipe_add(lua_State *L) {
    require_content_registration(L);
    lua_mod_handle_t *h = get_handle(L);
    if (!h)
        return luaL_error(L, "mod handle missing");
    luaL_checktype(L, 1, LUA_TTABLE);

    static const char *const conditions[] = {"water", "honey", "lava", "snow", "graveyard"};
    unsigned int environment = 0;
    lua_getfield(L, 1, "conditions");
    if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TTABLE);
        for (size_t i = 1; i <= lua_rawlen(L, -1); ++i) {
            lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
            const char *name = luaL_checkstring(L, -1);
            size_t index = 0;
            while (index < sizeof(conditions) / sizeof(conditions[0]) &&
                   std::strcmp(name, conditions[index]) != 0)
                ++index;
            if (index == sizeof(conditions) / sizeof(conditions[0]))
                return luaL_error(L, "Unknown recipe condition: %s", name);
            environment |= 1u << index;
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    if (environment && !terraria_recipe_set_environment)
        return luaL_error(L, "Recipe conditions require a compatible TEFKernel");

    lua_getfield(L, 1, "condition");
    const bool custom_condition = !lua_isnil(L, -1);
    if (custom_condition) {
        luaL_checktype(L, -1, LUA_TFUNCTION);
        if (!terraria_recipe_set_condition || !terraria_recipe_remove_condition)
            return luaL_error(L, "Custom recipe conditions require a compatible TEFKernel");
    }
    lua_pop(L, 1);

    LuaRecipeEntry e{};
    e.owner = h;
    e.environment = environment;

    e.result_stack = 1;

    lua_getfield(L, 1, "result");
    if (lua_isnumber(L, -1) || (lua_type(L, -1) == LUA_TSTRING)) {
        e.result = read_reference(L, 0);
    } else if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "id");
        e.result = read_reference(L, 0);
        lua_pop(L, 1);
        lua_getfield(L, -1, "count");
        e.result_stack = static_cast<int>(luaL_optinteger(L, -1, 1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    if (e.result.vanilla_id <= 0 && e.result.name.empty())
        return luaL_error(L, "mod.recipe.add: result 无效");
    if (e.result_stack <= 0)
        e.result_stack = 1;

    lua_getfield(L, 1, "station");
    e.station = read_reference(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, 1, "materials");
    if (lua_istable(L, -1)) {
        const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, -1));
        if (n > 15)
            return luaL_error(L, "A recipe supports at most 15 material slots");
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, static_cast<int>(i));
            if (lua_istable(L, -1)) {
                lua_getfield(L, -1, "group");
                const char *group = nullptr;
                if (!lua_isnil(L, -1)) {
                    size_t length = 0;
                    group = luaL_checklstring(L, -1, &length);
                    if (length == 0 || std::strlen(group) != length)
                        return luaL_error(L, "Expected a recipe group name");
                    if (!terraria_recipe_resolve_vanilla_group || !terraria_recipe_set_groups)
                        return luaL_error(L, "Recipe groups require a compatible TEFKernel");
                }
                lua_getfield(L, -2, "id");
                if (group && !lua_isnil(L, -1))
                    return luaL_error(L, "A recipe material takes either id or group");
                auto reference = read_reference(L, 0);
                lua_pop(L, 1);

                lua_getfield(L, -2, "count");
                int count = static_cast<int>(luaL_optinteger(L, -1, 1));
                lua_pop(L, 1);

                if (group || reference.vanilla_id > 0 || !reference.name.empty()) {
                    if (count <= 0)
                        count = 1;
                    e.materials.push_back({std::move(reference), group ? group : "", count});
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    if (e.materials.empty())
        return luaL_error(L, "mod.recipe.add: materials 不能为空");

    if (custom_condition) {
        lua_getfield(L, 1, "condition");
        const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        e.condition = std::make_unique<LuaRecipeCondition>(LuaRecipeCondition{L, h, ref});
    }
    ensure_recipe_hooks();
    g_lua_recipes.push_back(std::move(e));
    return 0;
}

static const luaL_Reg mod_recipe_functions[] = {
    {"add", l_recipe_add},
    {"register_group", l_recipe_register_group},
    {nullptr, nullptr},
};

void add_recipe(lua_State *L) {
    luaL_setfuncs(L, mod_recipe_functions, 0);
}

/// 移除某个 Mod 登记的所有配方（倒序遍历，erase 不会打乱未处理的下标）。
void unregister_recipes(lua_mod_handle_t *handle) {
    if (!handle)
        return;
    for (const auto &group : g_lua_recipe_groups)
        if (group.owner == handle)
            terraria_recipe_unregister_named_group(group.reference.c_str());
    g_lua_recipe_groups.erase(
        std::remove_if(g_lua_recipe_groups.begin(), g_lua_recipe_groups.end(),
                       [handle](const auto &group) { return group.owner == handle; }),
        g_lua_recipe_groups.end());
    for (size_t i = g_lua_recipes.size(); i-- > 0;) {
        if (g_lua_recipes[i].owner == handle) {
            if (const auto &condition = g_lua_recipes[i].condition) {
                terraria_recipe_remove_condition(condition.get());
                luaL_unref(condition->state, LUA_REGISTRYINDEX, condition->ref);
            }
            g_lua_recipes.erase(g_lua_recipes.begin() + static_cast<long>(i));
        }
    }
}

} // namespace lualoader::lua_api
