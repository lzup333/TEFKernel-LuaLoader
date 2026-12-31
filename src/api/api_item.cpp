#include "api_internal.hpp"

#include <cstring>

namespace lualoader::lua_api {

// ========================================================================
// mod.item：Lua 侧注册自定义物品
//
//   mod.item.register{
//     name      = "test_sword",            -- 内部名（同 Mod 内唯一，必填）
//     texture   = "sword.png",             -- PNG，相对 Resources/Image 或 lib/Image
//     tooltip   = true,                    -- 是否显示简介
//     sacrifice = 1,                       -- 研究所需数量（0 = 不可研究）
//     damage=25, useTime=20, useStyle=1, autoReuse=true,
//     shoot="lzup333.lualoader:example.mod:my_projectile", -- 字符串会在 SetDefaults 时解析 runtime_id
//     can_use   = function(player, item, ignore) return true end,
//     language  = { en = {name=,tooltip=}, zh = {...} },
//   } -> true | nil
// ========================================================================

/// 内核以 terraria_item_handle_t* 回调，故 item 必须是首成员。
struct LuaItemEntry {
    terraria_item_handle_t item;
    lua_mod_handle_t *owner;
    lua_State *L;
    std::string name;
    std::vector<LuaItemFieldValue> defaults;
    int can_use_ref;
    int use_ref;
    int hold_ref = LUA_NOREF;
    int shoot_ref = LUA_NOREF;
    int shoot_stats_ref = LUA_NOREF;
    int consume_ref = LUA_NOREF;
    int stack_ref = LUA_NOREF;
    int pickup_ref = LUA_NOREF;
    int tooltip_ref = LUA_NOREF;
    int bag_ref = LUA_NOREF;
    int alt_ref = LUA_NOREF, ammo_ref = LUA_NOREF, hit_ref = LUA_NOREF, on_hit_ref = LUA_NOREF;
    int pre_reforge_ref = LUA_NOREF, post_reforge_ref = LUA_NOREF;
    std::string dynamic_tooltip;
    int inventory_ref = LUA_NOREF;
    int equip_effect_ref = LUA_NOREF;
    int armor_effect_ref = LUA_NOREF;
    std::string texture_path;
    int prefix_class; // 0=不可重铸；见 mod.item.register 的 prefixes
    std::map<int, std::pair<std::string, std::string>> lang;
    BoundSoundPtr use_wav;
    std::string use_sound;
    std::string deferred_shoot_name; // 顶层 shoot 写成弹幕名时，SetDefaults 阶段解析
    std::string shimmer_name;
    int shimmer_id = 0;
    std::string deferred_create_tile_name;
    std::string equip_slot;   // back / front / neck / ...
    std::string equip_texture_path;
    int equip_slot_index;
    int wing_frames = 4;
    bool has_wing_stats;
    int wing_fly_time;
    float wing_speed;
    float wing_acceleration;
    bool wing_hover;
    float wing_hover_speed;
    float wing_hover_acceleration;
    bool registered;
};

static std::vector<LuaItemEntry *> g_lua_items;

static LuaItemEntry *find_lua_item(patch_handle_t item) {
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    if (!item || !field) return nullptr;
    int type = 0;
    patchlib_field_get_value(field, item, &type);
    for (auto *entry : g_lua_items)
        if (entry->item.runtime_id == type && call_ctx_alive(entry->L, entry->owner)) return entry;
    return nullptr;
}

static bool item_event_bool(patch_handle_t player, patch_handle_t item,
                            patch_handle_t ammo, bool alt) {
    auto *entry = find_lua_item(item);
    if (!entry) return true;
    int ref = alt ? entry->alt_ref : entry->ammo_ref;
    if (ref == LUA_NOREF) return true;
    auto *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    push_handle(L, player);
    push_handle(L, item);
    if (!alt) push_handle(L, ammo);
    if (pcall_log(L, alt ? 2 : 3, 1, alt ? "mod.item.alt_use" : "mod.item.consume_ammo") != LUA_OK)
        return false;
    bool allowed = lua_isnil(L, -1) || lua_toboolean(L, -1);
    lua_pop(L, 1);
    return allowed;
}

static bool item_alt(patch_handle_t player, patch_handle_t item) {
    return item_event_bool(player, item, nullptr, true);
}
static bool item_ammo(patch_handle_t player, patch_handle_t item, patch_handle_t ammo) {
    return item_event_bool(player, item, ammo, false);
}
static void item_hit(patch_handle_t player, patch_handle_t item, patch_handle_t npc,
                     int *damage, float *knockback) {
    auto *entry = find_lua_item(item);
    if (!entry || entry->hit_ref == LUA_NOREF) return;
    auto *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->hit_ref);
    push_handle(L, player);
    push_handle(L, item);
    push_handle(L, npc);
    lua_pushinteger(L, *damage);
    lua_pushnumber(L, *knockback);
    if (pcall_log(L, 5, 2, "mod.item.modify_hit_npc") != LUA_OK) return;
    if (lua_isinteger(L, -2)) *damage = (int)lua_tointeger(L, -2);
    if (lua_isnumber(L, -1)) *knockback = (float)lua_tonumber(L, -1);
    lua_pop(L, 2);
}
static void item_on_hit(patch_handle_t player, patch_handle_t item, patch_handle_t npc, int damage) {
    auto *entry = find_lua_item(item);
    if (!entry || entry->on_hit_ref == LUA_NOREF) return;
    auto *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->on_hit_ref);
    push_handle(L, player);
    push_handle(L, item);
    push_handle(L, npc);
    lua_pushinteger(L, damage);
    pcall_log(L, 4, 0, "mod.item.on_hit_npc");
}
static void item_reforge(patch_handle_t item, bool after) {
    auto *entry = find_lua_item(item);
    if (!entry) return;
    int ref = after ? entry->post_reforge_ref : entry->pre_reforge_ref;
    if (ref == LUA_NOREF) return;
    auto *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    push_handle(L, item);
    pcall_log(L, 1, 0, after ? "mod.item.post_reforge" : "mod.item.pre_reforge");
}
static void item_pre_reforge(patch_handle_t item) { item_reforge(item, false); }
static void item_post_reforge(patch_handle_t item) { item_reforge(item, true); }

/// 内核回调里拿到的 handle 实际就是 LuaItemEntry*（注册时直接转型）。
static LuaItemEntry *item_from_handle(terraria_item_handle_t *h) {
    return reinterpret_cast<LuaItemEntry *>(h);
}


/// Item.UseItem 回调：调用 Lua 的 mod.item.use(player, item)。
static void lua_item_use(terraria_item_handle_t *current, patch_handle_t player, patch_handle_t item) {
    LuaItemEntry *e = item_from_handle(current);
    if (!e)
        return;
    if (e->use_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->use_ref);
    push_handle(L, player);
    push_handle(L, item);
    pcall_log(L, 2, 0, "mod.item.use");
}

/// Item.CanUseItem 回调：Lua 返回 false 时禁止使用；出错时退化为允许（true）。
static bool lua_item_can_use(terraria_item_handle_t *current, const patch_handle_t player, const patch_handle_t item,
                             const bool ignore_cursed) {
    LuaItemEntry *e = item_from_handle(current);
    if (!e || e->can_use_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return true;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->can_use_ref);
    push_handle(L, player);
    push_handle(L, item);
    lua_pushboolean(L, ignore_cursed);
    if (pcall_log(L, 3, 1, "mod.item.can_use") != LUA_OK) {
        return true;
    }
    const bool r = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return r;
}

/// 懒加载并创建 Item 的 Texture2D。只有第一次调用会解码 PNG。
/// 返回的句柄由内核对纹理/Asset 管理，创建完即可释放本地临时句柄。
static patch_handle_t lua_item_get_texture(terraria_item_handle_t *current) {
    auto *e = item_from_handle(current);
    if (!e) return PATCH_NULL;
    return e->texture_path.empty() ? PATCH_NULL : terraria_asset_load_png(e->texture_path.c_str());
}

/* 文本由内核按语言合并；Lua 只提供翻译。 */
static void update_item_language(LuaItemEntry *e) {
    const std::string suffix = std::string(LUALOADER_PKG_ID) + "_" + e->owner->mod_id;
    for (const auto &entry : e->lang) {
        auto culture = static_cast<language_culture_t>(entry.first);
        if (!entry.second.first.empty())
            terraria_language_manager_set_text(e, culture, ("item_name_" + suffix).c_str(),
                                              e->name.c_str(), entry.second.first.c_str());
        if (!entry.second.second.empty())
            terraria_language_manager_set_text(e, culture, ("item_tooltip_" + suffix).c_str(),
                                              e->name.c_str(), entry.second.second.c_str());
    }
}

void shutdown_item_hooks() {
    for (auto *e : g_lua_items)
        terraria_language_manager_remove_texts(e);
}

/// 贴图相对路径解析：依次尝试 lib/Image、lib、<Resources>/Image、<Resources>/Resources/Image、<Resources>。
std::string resolve_item_image(const std::string &private_dir, const std::string &mod_dir, const std::string &rel) {
    namespace fs = std::filesystem;
    if (rel.empty())
        return {};
    const fs::path r(rel);
    std::error_code ec;
    if (r.is_absolute())
        return fs::is_regular_file(r, ec) ? r.string() : std::string();
    for (const auto &part : r)
        if (part == "..")
            return {};
    std::vector<fs::path> bases;
    if (!mod_dir.empty()) {
        bases.emplace_back(fs::path(mod_dir) / "Image");
        bases.emplace_back(fs::path(mod_dir));
    }
    if (!private_dir.empty()) {
        bases.emplace_back(fs::path(private_dir) / "Image");
        bases.emplace_back(fs::path(private_dir) / "Resources" / "Image");
        bases.emplace_back(fs::path(private_dir));
    }
    for (const auto &b : bases) {
        const fs::path full = b / r;
        if (fs::is_regular_file(full, ec))
            return full.string();
    }
    return {};
}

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

/// mod.item.register{ name=..., ... } -> true | nil
/// 注册一个自定义物品：保存默认字段/回调/贴图/本地化/配方，交给内核分配 runtime_id。
static void lua_hold_item(patch_handle_t player, patch_handle_t item);
static bool lua_item_shoot(patch_handle_t player, patch_handle_t item, int damage);
static void lua_item_shoot_stats(patch_handle_t player, patch_handle_t item,
                                 terraria_item_shoot_stats_t *stats);
static bool lua_item_consume(patch_handle_t player, patch_handle_t item);
static bool lua_item_stack(patch_handle_t destination, patch_handle_t source);
static bool lua_item_pickup(patch_handle_t player, patch_handle_t item);
static const char *lua_item_tooltip(patch_handle_t item);
static bool lua_item_bag(patch_handle_t player, patch_handle_t item);
static void lua_inventory_item(patch_handle_t player, patch_handle_t item);

static int l_item_register(lua_State *L) {
    require_content_registration(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_mod_handle_t *handle = get_handle(L);
    if (!handle)
        return luaL_error(L, "mod handle missing");

    lua_getfield(L, 1, "name");
    const char *name = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
    if (!name || !*name) {
        lua_pop(L, 1);
        return luaL_error(L, "mod.item.register: 缺少 name");
    }
    const std::string item_name = name;
    lua_pop(L, 1);

    auto *e = new LuaItemEntry();
    std::memset(&e->item, 0, sizeof(e->item));
    e->owner = handle;
    e->L = L;
    e->name = item_name;
    e->can_use_ref = LUA_NOREF;
    e->use_ref = LUA_NOREF;
    e->equip_slot_index = -1;
    e->has_wing_stats = false;
    // 默认复制雏翼（CreativeWings）的 WingStats
    e->wing_fly_time = 25;
    e->wing_speed = 3.0f;
    e->wing_acceleration = 1.0f;
    e->wing_hover = false;
    e->wing_hover_speed = -1.0f;
    e->wing_hover_acceleration = 1.0f;
    e->registered = false;

    lua_getfield(L, 1, "tooltip");
    e->item.has_tooltip = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    lua_getfield(L, 1, "sacrifice");
    e->item.sacrifice_count = static_cast<int>(luaL_optinteger(L, -1, 0));
    lua_pop(L, 1);

    // animation = { ticks = 8, frames = 9 }：竖向帧图动画（DrawAnimationVertical）
    lua_getfield(L, 1, "animation");
    if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "ticks");
        e->item.anim_ticks = static_cast<int>(luaL_optinteger(L, -1, 8));
        lua_pop(L, 1);
        lua_getfield(L, -1, "frames");
        e->item.anim_frames = static_cast<int>(luaL_optinteger(L, -1, 0));
        lua_pop(L, 1);
        if (e->item.anim_frames < 0)
            e->item.anim_frames = 0;
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "use_sound");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const std::string name = lua_tostring(L, -1);
        if (is_sound_file(name))
            e->use_wav = load_bound_sound(L, name.c_str());
        else
            e->use_sound = name;
    }
    lua_pop(L, 1);

    // shoot 可写弹幕完整名称；其余 Item 字段统一由顶层字段解析器处理。
    lua_getfield(L, 1, "shoot");
    const bool named_shoot = lua_type(L, -1) == LUA_TSTRING;
    if (named_shoot)
        e->deferred_shoot_name = check_content_reference(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, 1, "create_tile");
    if (!lua_isnil(L, -1)) {
        if (lua_type(L, -1) == LUA_TSTRING) {
            e->deferred_create_tile_name = check_content_reference(L, -1);
            lua_pop(L, 1);
        } else {
            lua_getfield(L, 1, "createTile");
            const bool has_create_tile = !lua_isnil(L, -1);
            lua_pop(L, 1);
            if (!has_create_tile)
                lua_setfield(L, 1, "createTile");
            else
                lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
    static const char *const metadata_with_shoot[] = {
        "name", "texture", "tooltip", "sacrifice", "prefixes", "can_use",
        "language", "equip", "animation", "use_sound", "use", "on_use", "shoot",
        "create_tile", "hold", "update_inventory", "shimmer", "on_shoot", "modify_shoot_stats", "consume", "can_stack", "can_pickup", "modify_tooltip", "open_bag",
        "alt_use", "consume_ammo", "modify_hit_npc", "on_hit_npc", "pre_reforge", "post_reforge",
    };
    static const char *const metadata_without_shoot[] = {
        "name", "texture", "tooltip", "sacrifice", "prefixes", "can_use",
        "language", "equip", "animation", "use_sound", "use", "on_use",
        "create_tile", "hold", "update_inventory", "shimmer", "on_shoot", "modify_shoot_stats", "consume", "can_stack", "can_pickup", "modify_tooltip", "open_bag",
        "alt_use", "consume_ammo", "modify_hit_npc", "on_hit_npc", "pre_reforge", "post_reforge",
    };
    const char *const *metadata = named_shoot ? metadata_with_shoot : metadata_without_shoot;
    const size_t metadata_count = named_shoot
        ? sizeof(metadata_with_shoot) / sizeof(metadata_with_shoot[0])
        : sizeof(metadata_without_shoot) / sizeof(metadata_without_shoot[0]);
    read_flat_content_fields(L, 1, "Item", "mod.item.register",
                             item_name.c_str(), metadata, metadata_count, e->defaults);

    // prefixes：声明可重铸的词缀池（不写 = 不可重铸）
    //   sword/melee → 1, spear → 2, gun/bow/ranged → 3, magic → 4,
    //   summon → 5, boomerang/thrown → 6, accessory → 7
    lua_getfield(L, 1, "prefixes");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *pv = lua_tostring(L, -1);
        if (!pv)
            pv = "";
        if (!strcmp(pv, "sword") || !strcmp(pv, "melee"))
            e->prefix_class = 1;
        else if (!strcmp(pv, "spear"))
            e->prefix_class = 2;
        else if (!strcmp(pv, "gun") || !strcmp(pv, "bow") || !strcmp(pv, "ranged"))
            e->prefix_class = 3;
        else if (!strcmp(pv, "magic"))
            e->prefix_class = 4;
        else if (!strcmp(pv, "summon"))
            e->prefix_class = 5;
        else if (!strcmp(pv, "boomerang") || !strcmp(pv, "thrown"))
            e->prefix_class = 6;
        else if (!strcmp(pv, "accessory"))
            e->prefix_class = 7;
        else
            LOG_WARN("[mod.item] {}: 未知 prefixes 值 {}（忽略）", item_name, pv);
    } else if (lua_type(L, -1) == LUA_TNUMBER) {
        e->prefix_class = (int)lua_tointeger(L, -1);
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "can_use");
    if (lua_isfunction(L, -1))
        e->can_use_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "use");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, 1, "on_use");
    }
    if (lua_isfunction(L, -1))
        e->use_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    // language：{ en = {name=, tooltip=}, zh = {...} }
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
                std::string dn, dt;
                lua_getfield(L, -1, "name");
                if (lua_type(L, -1) == LUA_TSTRING)
                    dn = lua_tostring(L, -1);
                lua_pop(L, 1);
                lua_getfield(L, -1, "tooltip");
                if (lua_type(L, -1) == LUA_TSTRING)
                    dt = lua_tostring(L, -1);
                lua_pop(L, 1);
                e->lang[culture] = std::make_pair(dn, dt);
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "hold");
    if (lua_isfunction(L, -1))
        e->hold_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "on_shoot");
    if (lua_isfunction(L, -1))
        e->shoot_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "modify_shoot_stats");
    if (lua_isfunction(L, -1))
        e->shoot_stats_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "consume");
    if (lua_isfunction(L, -1))
        e->consume_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "can_stack");
    if (lua_isfunction(L, -1))
        e->stack_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "can_pickup");
    if (lua_isfunction(L, -1))
        e->pickup_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "modify_tooltip");
    if (lua_isfunction(L, -1))
        e->tooltip_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "open_bag");
    if (lua_isfunction(L, -1))
        e->bag_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    struct EventField { const char *name; int *ref; };
    EventField events[] = {{"alt_use", &e->alt_ref}, {"consume_ammo", &e->ammo_ref},
        {"modify_hit_npc", &e->hit_ref}, {"on_hit_npc", &e->on_hit_ref}, {"pre_reforge", &e->pre_reforge_ref},
        {"post_reforge", &e->post_reforge_ref}};
    for (auto &event : events) {
        lua_getfield(L, 1, event.name);
        if (lua_isfunction(L, -1))
            *event.ref = luaL_ref(L, LUA_REGISTRYINDEX);
        else
            lua_pop(L, 1);
    }

    lua_getfield(L, 1, "update_inventory");
    if (lua_isfunction(L, -1))
        e->inventory_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "shimmer");
    if (lua_type(L, -1) == LUA_TSTRING) {
        e->shimmer_name = check_content_reference(L, -1);
    } else if (lua_isinteger(L, -1)) {
        const lua_Integer id = lua_tointeger(L, -1);
        if (id > 0 && id <= INT32_MAX)
            e->shimmer_id = static_cast<int>(id);
        else
            LOG_WARN("[mod.item] {}: shimmer 物品 ID 无效", item_name);
    } else if (!lua_isnil(L, -1)) {
        LOG_WARN("[mod.item] {}: shimmer 须为物品 ID 或完整名称", item_name);
    }
    lua_pop(L, 1);

    // texture
    lua_getfield(L, 1, "texture");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *rel = lua_tostring(L, -1);
        e->texture_path = resolve_item_image(handle->private_dir, handle->mod_dir, rel);
        if (e->texture_path.empty())
            LOG_WARN("[mod.item] {}: 未找到贴图 {}", item_name, rel);
    }
    lua_pop(L, 1);

    // equip：{ slot = "back"/"front"/..., texture = "..." } 外观饰品
    lua_getfield(L, 1, "equip");
    if (lua_istable(L, -1)) {
        std::string slot, tex;
        lua_getfield(L, -1, "slot");
        if (lua_type(L, -1) == LUA_TSTRING) slot = lua_tostring(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "texture");
        if (lua_type(L, -1) == LUA_TSTRING) tex = lua_tostring(L, -1);
        lua_pop(L, 1);

        // wing_stats：{ fly_time, speed, acceleration, hover, hover_speed, hover_acceleration }
        lua_getfield(L, -1, "wing_stats");
        if (lua_istable(L, -1)) {
            e->has_wing_stats = true;
            lua_getfield(L, -1, "fly_time");
            if (lua_isnumber(L, -1))
                e->wing_fly_time = static_cast<int>(lua_tointeger(L, -1));
            lua_pop(L, 1);
            lua_getfield(L, -1, "speed");
            if (lua_isnumber(L, -1))
                e->wing_speed = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            lua_getfield(L, -1, "acceleration");
            if (lua_isnumber(L, -1))
                e->wing_acceleration = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            lua_getfield(L, -1, "hover");
            if (lua_type(L, -1) == LUA_TBOOLEAN)
                e->wing_hover = lua_toboolean(L, -1) != 0;
            else if (lua_isnumber(L, -1))
                e->wing_hover = lua_tonumber(L, -1) != 0.0;
            lua_pop(L, 1);
            lua_getfield(L, -1, "hover_speed");
            if (lua_isnumber(L, -1))
                e->wing_hover_speed = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            lua_getfield(L, -1, "hover_acceleration");
            if (lua_isnumber(L, -1))
                e->wing_hover_acceleration = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
        }
        lua_pop(L, 1);

        if (slot == "legs") slot = "leg";
        if (slot == "wing") {
            lua_getfield(L, -1, "frames");
            if (!lua_isnil(L, -1)) {
                int valid = 0;
                const auto frames = lua_tointegerx(L, -1, &valid);
                e->wing_frames = valid && frames >= 1 && frames <= 4
                    ? static_cast<int>(frames) : 0;
            }
            lua_pop(L, 1);
        }
        if (!slot.empty()) {
            e->equip_slot = slot;
            if (terraria_item_manager_reserve_accessory_slot)
                e->equip_slot_index =
                        terraria_item_manager_reserve_accessory_slot(slot.c_str());
            if (e->equip_slot_index < 0) {
                if (!terraria_item_manager_reserve_accessory_slot)
                    LOG_WARN("[mod.item] {}: 当前 TEFKernel 不支持外观槽位（缺少 reserve API），请更新内核",
                             item_name);
                else
                    LOG_WARN("[mod.item] {}: 外观槽位 {} 预留失败（看内核日志）",
                             item_name, slot);
            } else {
                if (slot == "wing" && e->has_wing_stats &&
                    (!terraria_item_manager_set_wing_stats ||
                     !terraria_item_manager_set_wing_stats(
                             e->equip_slot_index, e->wing_fly_time,
                             e->wing_speed, e->wing_acceleration,
                             e->wing_hover, e->wing_hover_speed,
                             e->wing_hover_acceleration)))
                    LOG_WARN("[mod.item] {}: 设置翅膀属性失败", item_name);
                lua_getfield(L, -1, "sets");
                if (lua_istable(L, -1)) {
                    lua_pushnil(L);
                    while (lua_next(L, -2)) {
                        if (lua_type(L, -2) == LUA_TSTRING && lua_isboolean(L, -1)) {
                            const char *flag = lua_tostring(L, -2);
                            if (!terraria_item_manager_set_equip_flag ||
                                !terraria_item_manager_set_equip_flag(slot.c_str(),
                                     e->equip_slot_index, flag, lua_toboolean(L, -1)))
                                LOG_WARN("[mod.item] {}: 无法设置外观标记 {}.{}", item_name, slot, flag);
                        }
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1);
                if (!tex.empty()) {
                    e->equip_texture_path = resolve_item_image(
                            handle->private_dir, handle->mod_dir, tex);
                    if (e->equip_texture_path.empty())
                        LOG_WARN("[mod.item] {}: 未找到外观贴图 {}", item_name, tex);
                }
            }
        }
    }
    lua_pop(L, 1);

    // 组装内核句柄
    e->item.parent_modloader_id = LUALOADER_PKG_ID;
    e->item.parent_id = handle->mod_id.c_str();
    e->item.internal_name = e->name.c_str();
    e->item.runtime_id = -1;
    e->item.item_ops.early_init = nullptr;
    e->item.item_ops.init_static = nullptr;
    e->item.item_ops.set_defaults = nullptr;
    e->item.item_ops.can_use = (e->can_use_ref != LUA_NOREF) ? lua_item_can_use : nullptr;
    e->item.item_ops.use = e->use_ref != LUA_NOREF ? lua_item_use : nullptr;
    e->item.item_ops.get_texture = lua_item_get_texture;

    const bool item_registered = terraria_item_manager_register_item(&e->item);
    const bool equipment_ok = e->equip_slot_index < 0 || e->equip_texture_path.empty() ||
        (item_registered && terraria_item_manager_set_equipment(&e->item, e->equip_slot.c_str(),
            e->equip_slot_index, e->equip_texture_path.c_str(), e->equip_slot == "wing" ? e->wing_frames : 1));
    const bool defaults_ok = item_registered && equipment_ok &&
        register_content_defaults(TERRARIA_CONTENT_ITEM, &e->item, e->defaults) &&
        (e->deferred_shoot_name.empty() || (terraria_content_set_reference &&
         terraria_content_set_reference(TERRARIA_CONTENT_ITEM, &e->item, "shoot",
             TERRARIA_CONTENT_PROJECTILE, e->deferred_shoot_name.c_str(), 0))) &&
        (e->deferred_create_tile_name.empty() || (terraria_content_set_reference &&
         terraria_content_set_reference(TERRARIA_CONTENT_ITEM, &e->item, "createTile",
             TERRARIA_CONTENT_TILE, e->deferred_create_tile_name.c_str(), -1)));
    const bool sound_bound = (e->use_sound.empty() || (item_registered &&
        terraria_content_bind_vanilla_sound(TERRARIA_CONTENT_ITEM, &e->item, "UseSound", e->use_sound.c_str()))) &&
        (!e->use_wav || (terraria_content_bind_sound &&
        (item_registered && terraria_content_bind_sound(TERRARIA_CONTENT_ITEM, &e->item,
            TERRARIA_SOUND_USE, bound_sound_source(e->use_wav)))));
    if (item_registered && (!sound_bound || !defaults_ok))
        terraria_item_manager_unregister_item(&e->item);
    if (!item_registered || !sound_bound || !defaults_ok) {
        LOG_ERROR("[mod.item] {}: 注册失败", item_name);
        if (e->can_use_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->can_use_ref);
        if (e->use_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->use_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->hold_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->shoot_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->shoot_stats_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->consume_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->stack_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->pickup_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->tooltip_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->bag_ref);
        for (auto &event : events) luaL_unref(L, LUA_REGISTRYINDEX, *event.ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->inventory_ref);
        unref_default_values(L, e->defaults);
        delete e;
        lua_pushnil(L);
        return 1;
    }

    const bool hold_ready = e->hold_ref == LUA_NOREF ||
        (terraria_item_manager_set_hold_callback &&
         terraria_item_manager_set_hold_callback(&e->item, lua_hold_item));
    const bool shoot_ready = e->shoot_ref == LUA_NOREF ||
        (terraria_item_manager_set_shoot_callback &&
         terraria_item_manager_set_shoot_callback(&e->item, lua_item_shoot));
    const bool stats_ready = e->shoot_stats_ref == LUA_NOREF ||
        (terraria_item_manager_set_shoot_stats_callback &&
         terraria_item_manager_set_shoot_stats_callback(&e->item, lua_item_shoot_stats));
    const bool consume_ready = e->consume_ref == LUA_NOREF ||
        (terraria_item_manager_set_consume_callback &&
         terraria_item_manager_set_consume_callback(&e->item, lua_item_consume));
    const bool stack_ready = e->stack_ref == LUA_NOREF ||
        (terraria_item_manager_set_stack_callback &&
         terraria_item_manager_set_stack_callback(&e->item, lua_item_stack));
    const bool pickup_ready = e->pickup_ref == LUA_NOREF ||
        (terraria_item_manager_set_pickup_callback &&
         terraria_item_manager_set_pickup_callback(&e->item, lua_item_pickup));
    const bool tooltip_ready = e->tooltip_ref == LUA_NOREF ||
        (terraria_item_manager_set_tooltip_callback &&
         terraria_item_manager_set_tooltip_callback(&e->item, lua_item_tooltip));
    const bool bag_ready = e->bag_ref == LUA_NOREF ||
        (terraria_item_manager_set_bag_callback &&
         terraria_item_manager_set_bag_callback(&e->item, lua_item_bag));
    terraria_item_events_t item_events = {
        e->alt_ref != LUA_NOREF ? item_alt : nullptr,
        e->ammo_ref != LUA_NOREF ? item_ammo : nullptr,
        e->hit_ref != LUA_NOREF ? item_hit : nullptr,
        e->on_hit_ref != LUA_NOREF ? item_on_hit : nullptr,
        e->pre_reforge_ref != LUA_NOREF ? item_pre_reforge : nullptr,
        e->post_reforge_ref != LUA_NOREF ? item_post_reforge : nullptr
    };
    const bool events_ready = (e->alt_ref == LUA_NOREF && e->ammo_ref == LUA_NOREF &&
        e->hit_ref == LUA_NOREF && e->on_hit_ref == LUA_NOREF && e->pre_reforge_ref == LUA_NOREF && e->post_reforge_ref == LUA_NOREF) ||
        (terraria_item_manager_set_events && terraria_item_manager_set_events(&e->item, &item_events));
    const bool inventory_ready = e->inventory_ref == LUA_NOREF ||
        (terraria_item_manager_set_inventory_callback &&
         terraria_item_manager_set_inventory_callback(&e->item, lua_inventory_item));
    const bool shimmer_ready = (e->shimmer_id == 0 && e->shimmer_name.empty()) ||
        terraria_item_manager_set_shimmer_target(&e->item,
            e->shimmer_name.empty() ? nullptr : e->shimmer_name.c_str(), e->shimmer_id);
    if (!hold_ready || !shoot_ready || !stats_ready || !consume_ready || !stack_ready || !pickup_ready || !tooltip_ready || !bag_ready || !events_ready || !inventory_ready || !shimmer_ready) {
        terraria_item_manager_unregister_item(&e->item);
        luaL_unref(L, LUA_REGISTRYINDEX, e->hold_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->shoot_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->shoot_stats_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->consume_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->stack_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->pickup_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->tooltip_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->bag_ref);
        for (auto &event : events) luaL_unref(L, LUA_REGISTRYINDEX, *event.ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->inventory_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->can_use_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->use_ref);
        unref_default_values(L, e->defaults);
        delete e;
        return luaL_error(L, "内核未启用所需的物品回调");
    }

    // 声明可重铸类别（不声明 = 不可重铸）
    if (e->prefix_class > 0)
        terraria_item_manager_set_prefix_class(&e->item, e->prefix_class);

    e->registered = true;
    g_lua_items.push_back(e);
    update_item_language(e);
    lua_pushboolean(L, true);
    return 1;
}

static void lua_item_effect(patch_handle_t player, patch_handle_t item, bool armor) {
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    if (!patchlib_is_valid(field)) return;
    int type = 0;
    patchlib_field_get_value(field, item, &type);
    if (type <= 0) return;
    for (auto *e : g_lua_items) {
        if (e->item.runtime_id != type) continue;
        const int ref = armor ? e->armor_effect_ref : e->equip_effect_ref;
        if (ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner)) return;
        lualoader::StateLock lock(e->L);
        lua_rawgeti(e->L, LUA_REGISTRYINDEX, ref);
        push_handle(e->L, player);
        push_handle(e->L, item);
        pcall_log(e->L, 2, 0, armor ? "mod.item.armor_effect" : "mod.item.equip_effect");
        return;
    }
}

static void lua_accessory_effect(patch_handle_t player, patch_handle_t item) {
    lua_item_effect(player, item, false);
}

static void lua_item_update(patch_handle_t player, patch_handle_t item, bool inventory) {
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    int type = 0;
    if (!patchlib_is_valid(field))
        return;
    patchlib_field_get_value(field, item, &type);
    for (auto *entry : g_lua_items) {
        const int ref = inventory ? entry->inventory_ref : entry->hold_ref;
        if (entry->item.runtime_id != type || ref == LUA_NOREF ||
            !call_ctx_alive(entry->L, entry->owner))
            continue;
        lualoader::StateLock lock(entry->L);
        lua_rawgeti(entry->L, LUA_REGISTRYINDEX, ref);
        push_handle(entry->L, player);
        push_handle(entry->L, item);
        pcall_log(entry->L, 2, 0, inventory ? "mod.item.update_inventory" : "mod.item.hold");
        return;
    }
}

static void lua_hold_item(patch_handle_t player, patch_handle_t item) {
    lua_item_update(player, item, false);
}

static bool lua_item_shoot(patch_handle_t player, patch_handle_t item, int damage) {
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    int type = 0;
    if (!patchlib_is_valid(field)) return true;
    patchlib_field_get_value(field, item, &type);
    for (auto *entry : g_lua_items) {
        if (entry->item.runtime_id != type || entry->shoot_ref == LUA_NOREF ||
            !call_ctx_alive(entry->L, entry->owner)) continue;
        lualoader::StateLock lock(entry->L);
        lua_rawgeti(entry->L, LUA_REGISTRYINDEX, entry->shoot_ref);
        push_handle(entry->L, player);
        push_handle(entry->L, item);
        lua_pushinteger(entry->L, damage);
        if (pcall_log(entry->L, 3, 1, "mod.item.on_shoot") != LUA_OK) return true;
        bool allow = lua_isnil(entry->L, -1) || lua_toboolean(entry->L, -1) != 0;
        lua_pop(entry->L, 1);
        return allow;
    }
    return true;
}

static void push_shoot_vector(lua_State *L, terraria_shoot_vector_t vector) {
    lua_createtable(L, 0, 2);
    lua_pushnumber(L, vector.x);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, vector.y);
    lua_setfield(L, -2, "y");
}

static void read_shoot_vector(lua_State *L, const char *name, terraria_shoot_vector_t *vector) {
    lua_getfield(L, -1, name);
    if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "x");
        if (lua_isnumber(L, -1)) vector->x = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "y");
        if (lua_isnumber(L, -1)) vector->y = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

static void lua_item_shoot_stats(patch_handle_t player, patch_handle_t item,
                                 terraria_item_shoot_stats_t *stats) {
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    if (!patchlib_is_valid(field)) return;
    int type = 0;
    patchlib_field_get_value(field, item, &type);
    for (auto *entry : g_lua_items) {
        if (entry->item.runtime_id != type || entry->shoot_stats_ref == LUA_NOREF ||
            !call_ctx_alive(entry->L, entry->owner)) continue;
        lualoader::StateLock lock(entry->L);
        lua_rawgeti(entry->L, LUA_REGISTRYINDEX, entry->shoot_stats_ref);
        push_handle(entry->L, player);
        push_handle(entry->L, item);
        lua_createtable(entry->L, 0, 5);
        push_shoot_vector(entry->L, stats->position);
        lua_setfield(entry->L, -2, "position");
        push_shoot_vector(entry->L, stats->velocity);
        lua_setfield(entry->L, -2, "velocity");
        lua_pushinteger(entry->L, stats->type);
        lua_setfield(entry->L, -2, "type");
        lua_pushinteger(entry->L, stats->damage);
        lua_setfield(entry->L, -2, "damage");
        lua_pushnumber(entry->L, stats->knockback);
        lua_setfield(entry->L, -2, "knockback");
        /* 保留参数表，回调直接修改它。 */
        lua_pushvalue(entry->L, -1);
        lua_insert(entry->L, -5);
        if (pcall_log(entry->L, 3, 0, "mod.item.modify_shoot_stats") != LUA_OK) {
            lua_pop(entry->L, 1);
            return;
        }
        read_shoot_vector(entry->L, "position", &stats->position);
        read_shoot_vector(entry->L, "velocity", &stats->velocity);
        lua_getfield(entry->L, -1, "type");
        if (lua_isinteger(entry->L, -1)) {
            stats->type = (int)lua_tointeger(entry->L, -1);
        } else if (lua_type(entry->L, -1) == LUA_TSTRING) {
            int type = resolve_content_id(TERRARIA_CONTENT_PROJECTILE, lua_tostring(entry->L, -1));
            if (type >= 0) stats->type = type;
        }
        lua_pop(entry->L, 1);
        lua_getfield(entry->L, -1, "damage");
        if (lua_isinteger(entry->L, -1)) stats->damage = (int)lua_tointeger(entry->L, -1);
        lua_pop(entry->L, 1);
        lua_getfield(entry->L, -1, "knockback");
        if (lua_isnumber(entry->L, -1)) stats->knockback = (float)lua_tonumber(entry->L, -1);
        lua_pop(entry->L, 1);
        lua_pop(entry->L, 1);
        return;
    }
}

static bool lua_item_consume(patch_handle_t player, patch_handle_t item) {
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    if (!patchlib_is_valid(field)) return true;
    int type = 0;
    patchlib_field_get_value(field, item, &type);
    for (auto *entry : g_lua_items) {
        if (entry->item.runtime_id != type || entry->consume_ref == LUA_NOREF ||
            !call_ctx_alive(entry->L, entry->owner)) continue;
        lualoader::StateLock lock(entry->L);
        lua_rawgeti(entry->L, LUA_REGISTRYINDEX, entry->consume_ref);
        push_handle(entry->L, player);
        push_handle(entry->L, item);
        if (pcall_log(entry->L, 2, 1, "mod.item.consume") != LUA_OK) return true;
        bool consume = lua_isnil(entry->L, -1) || lua_toboolean(entry->L, -1);
        lua_pop(entry->L, 1);
        return consume;
    }
    return true;
}

static bool lua_item_stack(patch_handle_t destination, patch_handle_t source) {
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    if (!patchlib_is_valid(field)) return true;
    int type = 0;
    patchlib_field_get_value(field, destination, &type);
    for (auto *entry : g_lua_items) {
        if (entry->item.runtime_id != type || entry->stack_ref == LUA_NOREF ||
            !call_ctx_alive(entry->L, entry->owner)) continue;
        lualoader::StateLock lock(entry->L);
        lua_rawgeti(entry->L, LUA_REGISTRYINDEX, entry->stack_ref);
        push_handle(entry->L, destination);
        push_handle(entry->L, source);
        if (pcall_log(entry->L, 2, 1, "mod.item.can_stack") != LUA_OK) return false;
        bool allowed = lua_toboolean(entry->L, -1) != 0;
        lua_pop(entry->L, 1);
        return allowed;
    }
    return true;
}

static bool lua_item_pickup(patch_handle_t player, patch_handle_t item) {
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    if (!patchlib_is_valid(field)) return true;
    int type = 0;
    patchlib_field_get_value(field, item, &type);
    for (auto *entry : g_lua_items) {
        if (entry->item.runtime_id != type || entry->pickup_ref == LUA_NOREF ||
            !call_ctx_alive(entry->L, entry->owner)) continue;
        lualoader::StateLock lock(entry->L);
        lua_rawgeti(entry->L, LUA_REGISTRYINDEX, entry->pickup_ref);
        push_handle(entry->L, player);
        push_handle(entry->L, item);
        if (pcall_log(entry->L, 2, 1, "mod.item.can_pickup") != LUA_OK) return false;
        bool allowed = lua_toboolean(entry->L, -1) != 0;
        lua_pop(entry->L, 1);
        return allowed;
    }
    return true;
}

static const char *lua_item_tooltip(patch_handle_t item) {
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    if (!patchlib_is_valid(field)) return nullptr;
    int type = 0;
    patchlib_field_get_value(field, item, &type);
    for (auto *entry : g_lua_items) {
        if (entry->item.runtime_id != type || entry->tooltip_ref == LUA_NOREF ||
            !call_ctx_alive(entry->L, entry->owner)) continue;
        lualoader::StateLock lock(entry->L);
        lua_rawgeti(entry->L, LUA_REGISTRYINDEX, entry->tooltip_ref);
        push_handle(entry->L, item);
        if (pcall_log(entry->L, 1, 1, "mod.item.modify_tooltip") != LUA_OK) return nullptr;
        const char *text = lua_tostring(entry->L, -1);
        entry->dynamic_tooltip = text ? text : "";
        lua_pop(entry->L, 1);
        return entry->dynamic_tooltip.c_str();
    }
    return nullptr;
}

static bool lua_item_bag(patch_handle_t player, patch_handle_t item) {
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    if (!patchlib_is_valid(field)) return false;
    int type = 0;
    patchlib_field_get_value(field, item, &type);
    for (auto *entry : g_lua_items) {
        if (entry->item.runtime_id != type || entry->bag_ref == LUA_NOREF ||
            !call_ctx_alive(entry->L, entry->owner)) continue;
        lualoader::StateLock lock(entry->L);
        lua_rawgeti(entry->L, LUA_REGISTRYINDEX, entry->bag_ref);
        push_handle(entry->L, player);
        push_handle(entry->L, item);
        if (pcall_log(entry->L, 2, 1, "mod.item.open_bag") != LUA_OK) return false;
        bool consume = lua_isnil(entry->L, -1) || lua_toboolean(entry->L, -1);
        lua_pop(entry->L, 1);
        return consume;
    }
    return false;
}

static void lua_inventory_item(patch_handle_t player, patch_handle_t item) {
    lua_item_update(player, item, true);
}

static void lua_armor_effect(patch_handle_t player, patch_handle_t head) {
    lua_item_effect(player, head, true);
}

static LuaItemEntry *check_own_item(lua_State *L, int arg) {
    const char *name = luaL_checkstring(L, arg);
    const auto *owner = get_handle(L);
    for (auto *e : g_lua_items)
        if (e->owner == owner && e->name == name) return e;
    luaL_argerror(L, arg, "需要当前 Mod 已注册的物品名");
    return nullptr;
}

static int l_item_equip_effect(lua_State *L) {
    require_content_registration(L);
    auto *e = check_own_item(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (e->equip_effect_ref != LUA_NOREF)
        return luaL_error(L, "物品已注册装备效果");
    if (!terraria_item_manager_set_equip_effect ||
        !terraria_item_manager_set_equip_effect(&e->item, lua_accessory_effect))
        return luaL_error(L, "内核未启用装备效果");
    lua_pushvalue(L, 2);
    e->equip_effect_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushboolean(L, true);
    return 1;
}

static int l_item_armor_effect(lua_State *L) {
    require_content_registration(L);
    auto *head = check_own_item(L, 1);
    auto *body = check_own_item(L, 2);
    auto *legs = check_own_item(L, 3);
    luaL_checktype(L, 4, LUA_TFUNCTION);
    if (head == body || head == legs || body == legs)
        return luaL_error(L, "套装需要三件不同的物品");
    if (head->armor_effect_ref != LUA_NOREF)
        return luaL_error(L, "每件头盔只能注册一组套装效果");
    if (!lua_isnoneornil(L, 5)) {
        size_t length;
        luaL_checktype(L, 5, LUA_TSTRING);
        const char *description = lua_tolstring(L, 5, &length);
        if (!length || std::strlen(description) != length)
            return luaL_argerror(L, 5, "套装描述须为非空字符串且不能包含 NUL");
        if (!terraria_item_manager_set_armor_effect_with_tooltip ||
            !terraria_item_manager_set_armor_effect_with_tooltip(
                &head->item, &body->item, &legs->item, lua_armor_effect, description))
            return luaL_error(L, "内核未启用套装提示");
    } else if (!terraria_item_manager_set_armor_effect ||
               !terraria_item_manager_set_armor_effect(&head->item, &body->item, &legs->item,
                                                       lua_armor_effect)) {
        return luaL_error(L, "内核未启用套装效果");
    }
    lua_pushvalue(L, 4);
    head->armor_effect_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushboolean(L, true);
    return 1;
}

static bool instance_data_available() {
    return terraria_item_instance_data_available && terraria_item_instance_data_read
        && terraria_item_instance_data_write && terraria_item_instance_data_available();
}

static patch_handle_t owned_item(lua_State *L) {
    const auto item = to_handle(L, 1);
    const auto *entry = patchlib_is_valid(item) ? find_lua_item(item) : nullptr;
    luaL_argcheck(L, entry && entry->owner == get_handle(L), 1, "expected an item registered by this mod");
    return item;
}

static int l_item_instance_data_available(lua_State *L) {
    lua_pushboolean(L, instance_data_available());
    return 1;
}

// 新内核先查长度，旧内核仅支持一次性读取。缓冲区由Lua管理，错误跳转时也能回收。
template<class Read>
static int push_instance_data(lua_State *L, Read read, bool empty_string = false) {
    const bool dynamic = terraria_item_instance_data_limit != nullptr;
    const size_t capacity = dynamic ? read(nullptr, 0) : 8192;
    if (capacity > TEF_ITEM_INSTANCE_DATA_MAX) return luaL_error(L, "invalid instance data length");
    char *buffer = capacity ? static_cast<char *>(lua_newuserdatauv(L, capacity, 0)) : nullptr;
    const size_t size = capacity ? read(buffer, capacity) : 0;
    if (size > capacity || (dynamic && size != capacity))
        return luaL_error(L, "instance data changed while reading");
    if (size) lua_pushlstring(L, buffer, size);
    else if (empty_string) lua_pushliteral(L, "");
    else lua_pushnil(L);
    return 1;
}

// 旧内核不支持空缓冲区查询，返回nil以区分无法查询和没有数据。
static int l_item_instance_data_size(lua_State *L) {
    if (!instance_data_available() || !terraria_item_instance_data_limit) {
        lua_pushnil(L);
        return 1;
    }
    const size_t size = terraria_item_instance_data_read(owned_item(L), nullptr, 0);
    if (size > TEF_ITEM_INSTANCE_DATA_MAX) return luaL_error(L, "invalid instance data length");
    lua_pushinteger(L, static_cast<lua_Integer>(size));
    return 1;
}

static int l_item_instance_data_read(lua_State *L) {
    if (!instance_data_available()) { lua_pushnil(L); return 1; }
    const auto item = owned_item(L);
    return push_instance_data(L, [&](void *data, size_t capacity) {
        return terraria_item_instance_data_read(item, data, capacity);
    });
}

static int l_item_instance_data_write(lua_State *L) {
    if (!instance_data_available()) { lua_pushboolean(L, false); return 1; }
    const auto item = owned_item(L);
    size_t size = 0;
    const char *data = lua_isnoneornil(L, 2) ? nullptr : luaL_checklstring(L, 2, &size);
    luaL_argcheck(L, size <= TEF_ITEM_INSTANCE_DATA_MAX, 2, "instance data exceeds 1 MiB");
    lua_pushboolean(L, terraria_item_instance_data_write(item, data, size));
    return 1;
}

// 通用容器按完整内容引用搬运附加数据，不依赖物品注册者所属的加载器。
static patch_handle_t storage_item(lua_State *L) {
    const auto item = to_handle(L, 1);
    const auto reference = check_content_reference(L, 2);
    const auto id = resolve_content_id(TERRARIA_CONTENT_ITEM, reference);
    static const auto cls = patchlib_type_get_type("Terraria", "Item");
    static const auto field = patchlib_type_get_field(cls, "type");
    int actual = 0;
    luaL_argcheck(L, field && patchlib_is_valid(item) && id > 0, 1, "expected a registered item");
    patchlib_field_get_value(field, item, &actual);
    luaL_argcheck(L, actual == id, 2, "storage item reference mismatch");
    return item;
}

static int l_storage_item_read(lua_State *L) {
    const auto item = storage_item(L);
    if (!instance_data_available()) return luaL_error(L, "item instance storage unavailable");
    return push_instance_data(L, [&](void *data, size_t capacity) {
        return terraria_item_instance_data_read(item, data, capacity);
    }, true);
}

static int l_storage_item_write(lua_State *L) {
    const auto item = storage_item(L);
    size_t size = 0;
    const auto data = luaL_checklstring(L, 3, &size);
    luaL_argcheck(L, size <= TEF_ITEM_INSTANCE_DATA_MAX, 3, "instance data exceeds 1 MiB");
    lua_pushboolean(L, instance_data_available() && terraria_item_instance_data_write(item, data, size));
    return 1;
}

static int l_vanilla_item_data_read(lua_State *L) {
    const auto item = to_handle(L, 1);
    if (!terraria_vanilla_item_instance_data_read || !instance_data_available() || !patchlib_is_valid(item)) {
        lua_pushnil(L);
        return 1;
    }
    return push_instance_data(L, [&](void *data, size_t capacity) {
        return terraria_vanilla_item_instance_data_read(item, data, capacity);
    });
}

static int l_vanilla_item_data_write(lua_State *L) {
    const auto item = to_handle(L, 1);
    size_t size = 0;
    const auto *data = lua_isnoneornil(L, 2) ? nullptr : luaL_checklstring(L, 2, &size);
    luaL_argcheck(L, size <= TEF_ITEM_INSTANCE_DATA_MAX, 2, "instance data exceeds 1 MiB");
    lua_pushboolean(L, terraria_vanilla_item_instance_data_write && instance_data_available()
        && patchlib_is_valid(item) && terraria_vanilla_item_instance_data_write(item, data, size));
    return 1;
}

static int l_vanilla_item_data_available(lua_State *L) {
    lua_pushboolean(L, terraria_vanilla_item_instance_data_read && terraria_vanilla_item_instance_data_write
        && instance_data_available());
    return 1;
}

static int l_chest_slot_copy_available(lua_State *L) {
    lua_pushboolean(L, terraria_chest_slot_copy_instance_data && instance_data_available());
    return 1;
}

static bool chest_slot_data_available() {
    return terraria_chest_slot_read_instance_data && terraria_chest_slot_write_instance_data
        && instance_data_available();
}

static int l_chest_slot_data_available(lua_State *L) {
    lua_pushboolean(L, chest_slot_data_available());
    return 1;
}

static int l_chest_slot_read_data(lua_State *L) {
    const auto chest = to_handle(L, 1);
    const auto slot = luaL_checkinteger(L, 2);
    if (!chest_slot_data_available() || !patchlib_is_valid(chest) || slot < 0 || slot > INT32_MAX) {
        lua_pushnil(L);
        return 1;
    }
    return push_instance_data(L, [&](void *data, size_t capacity) {
        return terraria_chest_slot_read_instance_data(chest, static_cast<int>(slot), data, capacity);
    });
}

static int l_chest_slot_write_data(lua_State *L) {
    const auto chest = to_handle(L, 1);
    const auto slot = luaL_checkinteger(L, 2);
    size_t size = 0;
    const auto *data = lua_isnoneornil(L, 3) ? nullptr : luaL_checklstring(L, 3, &size);
    luaL_argcheck(L, size <= TEF_ITEM_INSTANCE_DATA_MAX, 3, "instance data exceeds 1 MiB");
    lua_pushboolean(L, chest_slot_data_available() && patchlib_is_valid(chest) && slot >= 0 && slot <= INT32_MAX
        && terraria_chest_slot_write_instance_data(chest, static_cast<int>(slot), data, size));
    return 1;
}

static int l_chest_slot_copy_instance_data(lua_State *L) {
    const auto source = to_handle(L, 1);
    const auto destination = to_handle(L, 2);
    const auto slot = luaL_checkinteger(L, 3);
    lua_pushboolean(L, terraria_chest_slot_copy_instance_data && instance_data_available()
        && patchlib_is_valid(source) && patchlib_is_valid(destination)
        && slot >= 0 && slot <= INT32_MAX
        && terraria_chest_slot_copy_instance_data(source, destination, static_cast<int>(slot)));
    return 1;
}

struct LuaTooltipProvider {
    lua_mod_handle_t *owner;
    int ref;
};

static std::vector<LuaTooltipProvider> tooltip_providers;

static void provide_item_tooltip(patch_handle_t item, terraria_item_tooltip_append_fn append, void *context) {
    const size_t count = tooltip_providers.size();
    for (size_t i = 0; i < count && i < tooltip_providers.size(); ++i) {
        const auto provider = tooltip_providers[i];
        lua_State *L = provider.owner->L;
        if (!call_ctx_alive(L, provider.owner)) continue;
        lualoader::StateLock lock(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, provider.ref);
        push_handle(L, item);
        if (pcall_log(L, 1, 1, "mod.item.add_tooltip_provider") != LUA_OK) continue;
        if (lua_type(L, -1) == LUA_TSTRING) {
            append(context, lua_tostring(L, -1));
        } else if (lua_istable(L, -1)) {
            const auto size = lua_rawlen(L, -1);
            for (size_t line = 1; line <= size && line <= 16; ++line) {
                lua_rawgeti(L, -1, line);
                if (lua_type(L, -1) == LUA_TSTRING) append(context, lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
}

static int l_add_tooltip_provider(lua_State *L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    auto *owner = get_handle(L);
    if (!owner || !terraria_item_manager_set_tooltip_provider ||
        !terraria_item_manager_set_tooltip_provider(provide_item_tooltip)) {
        lua_pushboolean(L, false);
        return 1;
    }
    lua_pushvalue(L, 1);
    tooltip_providers.push_back({owner, luaL_ref(L, LUA_REGISTRYINDEX)});
    lua_pushboolean(L, true);
    return 1;
}

static const luaL_Reg mod_item_functions[] = {
    {"register", l_item_register},
    {"add_tooltip_provider", l_add_tooltip_provider},
    {"equip_effect", l_item_equip_effect},
    {"armor_effect", l_item_armor_effect},
    {"read_storage_data", l_storage_item_read},
    {"write_storage_data", l_storage_item_write},
    {"instance_data_available", l_item_instance_data_available},
    {"read_instance_data", l_item_instance_data_read},
    {"instance_data_size", l_item_instance_data_size},
    {"write_instance_data", l_item_instance_data_write},
    {"vanilla_instance_data_available", l_vanilla_item_data_available},
    {"read_vanilla_instance_data", l_vanilla_item_data_read},
    {"write_vanilla_instance_data", l_vanilla_item_data_write},
    {"chest_slot_copy_available", l_chest_slot_copy_available},
    {"copy_chest_slot_instance_data", l_chest_slot_copy_instance_data},
    {"chest_slot_data_available", l_chest_slot_data_available},
    {"read_chest_slot_instance_data", l_chest_slot_read_data},
    {"write_chest_slot_instance_data", l_chest_slot_write_data},
    {nullptr, nullptr},
};

/// 注销某个 Mod 注册的所有物品：内核注销 → 释放 Lua 引用/托管句柄 → 删条目。
/// 倒序遍历，erase 不影响后续下标。
void unregister_items(lua_mod_handle_t *handle) {
    if (!handle)
        return;
    for (size_t i = tooltip_providers.size(); i-- > 0;) {
        const auto provider = tooltip_providers[i];
        if (provider.owner != handle) continue;
        if (handle->L) luaL_unref(handle->L, LUA_REGISTRYINDEX, provider.ref);
        tooltip_providers.erase(tooltip_providers.begin() + i);
    }
    if (tooltip_providers.empty() && terraria_item_manager_set_tooltip_provider)
        terraria_item_manager_set_tooltip_provider(nullptr);
    for (size_t i = g_lua_items.size(); i-- > 0;) {
        LuaItemEntry *e = g_lua_items[i];
        if (e->owner != handle)
            continue;
        if (e->registered)
            terraria_item_manager_unregister_item(&e->item);
        if (handle->L) {
            if (e->can_use_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->can_use_ref);
            if (e->use_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->use_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->hold_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->shoot_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->shoot_stats_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->consume_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->stack_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->pickup_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->tooltip_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->bag_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->alt_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->ammo_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->hit_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->on_hit_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->pre_reforge_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->post_reforge_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->inventory_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->equip_effect_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->armor_effect_ref);
            unref_default_values(handle->L, e->defaults);
        }
        terraria_language_manager_remove_texts(e);
        delete e;
        g_lua_items.erase(g_lua_items.begin() + static_cast<long>(i));
    }
}

/// 把 mod.item 相关函数注册到当前 table。
void add_item(lua_State *L) {
    luaL_setfuncs(L, mod_item_functions, 0);
}

} // namespace lualoader::lua_api
