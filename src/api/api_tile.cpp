#include "api_internal.hpp"
#include "tile_draw_light.hpp"

#include <algorithm>
#include <array>

namespace lualoader::lua_api {

// ========================================================================
// Shared Localization & PNG Texture Helpers (used by NPC / Tile APIs)
// ========================================================================

int culture_from_lang_key(const char *key) {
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

std::string json_escape_str(const std::string &in) {
    std::string o;
    o.reserve(in.size() + 8);
    for (char ch : in) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"':
            o += "\\\"";
            break;
        case '\\':
            o += "\\\\";
            break;
        case '\n':
            o += "\\n";
            break;
        case '\r':
            o += "\\r";
            break;
        case '\t':
            o += "\\t";
            break;
        default:
            if (c < 0x20) {
                char b[8];
                std::snprintf(b, sizeof b, "\\u%04x", c);
                o += b;
            } else {
                o += static_cast<char>(c);
            }
        }
    }
    return o;
}

// ========================================================================
// mod.tile：Lua 侧注册自定义图格
// ========================================================================

struct LuaTileEntry {
    terraria_tile_handle_t tile; // 必须是首成员
    lua_mod_handle_t *owner = nullptr;
    lua_State *L = nullptr;
    std::string name;
    std::string texture_path;
    std::string outline_path;
    std::string drop_item_name;
    std::vector<int> merge_ids;
    std::vector<std::string> merge_names;
    std::vector<int> adj_ids;
    std::vector<std::string> adj_names;
    std::array<int, 3> coordinate_heights{};
    int on_drop_ref = LUA_NOREF;
    int on_interact_ref = LUA_NOREF;
    int on_wire_ref = LUA_NOREF;
    int random_update_ref = LUA_NOREF;
    int can_place_ref = LUA_NOREF;
    int can_kill_ref = LUA_NOREF;
    BoundSoundPtr interact_sound;
    std::map<int, std::string> lang; // culture -> map name
    bool registered = false;
};

static std::vector<LuaTileEntry *> g_lua_tiles;

static LuaTileEntry *tile_from_handle(terraria_tile_handle_t *h) {
    return reinterpret_cast<LuaTileEntry *>(h);
}

static int object_row_count(terraria_tile_object_style_t style) {
    switch (style) {
    case TERRARIA_TILE_OBJECT_CHAIR:
    case TERRARIA_TILE_OBJECT_TABLE:
    case TERRARIA_TILE_OBJECT_SAPLING:
    case TERRARIA_TILE_OBJECT_STYLE_1X2:
    case TERRARIA_TILE_OBJECT_STYLE_2X2:
    case TERRARIA_TILE_OBJECT_STYLE_3X2:
        return 2;
    case TERRARIA_TILE_OBJECT_BANNER:
    case TERRARIA_TILE_OBJECT_CLOSED_DOOR:
    case TERRARIA_TILE_OBJECT_STYLE_3X3:
    case TERRARIA_TILE_OBJECT_STYLE_3X3_WALL:
        return 3;
    default:
        return 1;
    }
}

static terraria_tile_object_style_t parse_object_style(lua_State *L, int idx) {
    if (lua_type(L, idx) == LUA_TNUMBER) {
        const int v = static_cast<int>(lua_tointeger(L, idx));
        if (v >= TERRARIA_TILE_OBJECT_NONE && v <= TERRARIA_TILE_OBJECT_STYLE_3X3_WALL)
            return static_cast<terraria_tile_object_style_t>(v);
        return TERRARIA_TILE_OBJECT_NONE;
    }
    if (lua_type(L, idx) != LUA_TSTRING)
        return TERRARIA_TILE_OBJECT_NONE;

    std::string s(lua_tostring(L, idx));
    for (char &ch : s)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (s == "torch")
        return TERRARIA_TILE_OBJECT_TORCH;
    if (s == "platform")
        return TERRARIA_TILE_OBJECT_PLATFORM;
    if (s == "chair")
        return TERRARIA_TILE_OBJECT_CHAIR;
    if (s == "workbench" || s == "work_bench")
        return TERRARIA_TILE_OBJECT_WORKBENCH;
    if (s == "table")
        return TERRARIA_TILE_OBJECT_TABLE;
    if (s == "sapling")
        return TERRARIA_TILE_OBJECT_SAPLING;
    if (s == "banner")
        return TERRARIA_TILE_OBJECT_BANNER;
    if (s == "closed_door" || s == "door")
        return TERRARIA_TILE_OBJECT_CLOSED_DOOR;
    if (s == "1x1" || s == "style_1x1")
        return TERRARIA_TILE_OBJECT_STYLE_1X1;
    if (s == "1x2" || s == "style_1x2")
        return TERRARIA_TILE_OBJECT_STYLE_1X2;
    if (s == "2x1" || s == "style_2x1")
        return TERRARIA_TILE_OBJECT_STYLE_2X1;
    if (s == "2x2" || s == "style_2x2")
        return TERRARIA_TILE_OBJECT_STYLE_2X2;
    if (s == "3x2" || s == "style_3x2")
        return TERRARIA_TILE_OBJECT_STYLE_3X2;
    if (s == "3x3" || s == "style_3x3")
        return TERRARIA_TILE_OBJECT_STYLE_3X3;
    if (s == "3x3_wall" || s == "painting_3x3" || s == "style_3x3_wall")
        return TERRARIA_TILE_OBJECT_STYLE_3X3_WALL;
    return TERRARIA_TILE_OBJECT_NONE;
}

static bool read_table_bool_opt(lua_State *L, int tbl_idx, const char *key, bool fallback) {
    lua_getfield(L, tbl_idx, key);
    bool out = fallback;
    if (lua_isboolean(L, -1))
        out = (lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
    return out;
}

static int read_table_int_opt(lua_State *L, int tbl_idx, const char *key, int fallback) {
    lua_getfield(L, tbl_idx, key);
    int out = fallback;
    if (lua_isnumber(L, -1))
        out = static_cast<int>(lua_tointeger(L, -1));
    lua_pop(L, 1);
    return out;
}

static double read_table_num_opt(lua_State *L, int tbl_idx, const char *key, double fallback) {
    lua_getfield(L, tbl_idx, key);
    double out = fallback;
    if (lua_isnumber(L, -1))
        out = lua_tonumber(L, -1);
    lua_pop(L, 1);
    return out;
}

static void read_rgb_triple(lua_State *L, int tbl_idx, const char *field_name, bool *out_has,
                            double *out_r, double *out_g, double *out_b) {
    lua_getfield(L, tbl_idx, field_name);
    if (lua_istable(L, -1)) {
        *out_has = true;
        lua_getfield(L, -1, "r");
        if (!lua_isnumber(L, -1)) {
            lua_pop(L, 1);
            lua_rawgeti(L, -1, 1);
        }
        *out_r = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
        lua_pop(L, 1);

        lua_getfield(L, -1, "g");
        if (!lua_isnumber(L, -1)) {
            lua_pop(L, 1);
            lua_rawgeti(L, -1, 2);
        }
        *out_g = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
        lua_pop(L, 1);

        lua_getfield(L, -1, "b");
        if (!lua_isnumber(L, -1)) {
            lua_pop(L, 1);
            lua_rawgeti(L, -1, 3);
        }
        *out_b = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}


static patch_handle_t lua_tile_get_texture(terraria_tile_handle_t *current) {
    LuaTileEntry *e = tile_from_handle(current);
    return !e || e->texture_path.empty() ? PATCH_NULL : terraria_asset_load_png(e->texture_path.c_str());
}

static patch_handle_t lua_tile_get_outline(terraria_tile_handle_t *current) {
    LuaTileEntry *e = tile_from_handle(current);
    if (!e) return PATCH_NULL;
    return terraria_asset_load_png(e->outline_path.c_str());
}

static bool lua_tile_on_interact(terraria_tile_handle_t *tile, int x, int y, int player) {
    LuaTileEntry *e = tile_from_handle(tile);
    if (!e || e->on_interact_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return false;

    lua_State *L = e->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->on_interact_ref);
    lua_pushinteger(L, x);
    lua_pushinteger(L, y);
    lua_pushinteger(L, player);
    const bool ok = lua_pcall(L, 3, 1, 0) == LUA_OK;
    if (!ok)
        LOG_ERROR("[mod.tile.on_interact] {}", lua_tostring(L, -1) ? lua_tostring(L, -1) : "<non-string error>");
    const bool handled = ok && lua_toboolean(L, -1);
    lua_pop(L, 1);
    return handled;
}

static void lua_tile_on_wire(terraria_tile_handle_t *tile, int x, int y) {
    LuaTileEntry *entry = tile_from_handle(tile);
    if (!entry || entry->on_wire_ref == LUA_NOREF || !call_ctx_alive(entry->L, entry->owner))
        return;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->on_wire_ref);
    lua_pushinteger(L, x);
    lua_pushinteger(L, y);
    pcall_log(L, 2, 0, "mod.tile.on_wire");
}

static bool call_tile_rule(terraria_tile_handle_t *tile, int x, int y,
                           int LuaTileEntry::*ref, const char *name) {
    LuaTileEntry *entry = tile_from_handle(tile);
    if (!call_ctx_alive(entry->L, entry->owner))
        return true;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->*ref);
    lua_pushinteger(L, x);
    lua_pushinteger(L, y);
    if (pcall_log(L, 2, 1, name) != LUA_OK)
        return false;
    const bool allowed = !lua_isboolean(L, -1) || lua_toboolean(L, -1);
    lua_pop(L, 1);
    return allowed;
}

static bool lua_tile_can_place(terraria_tile_handle_t *tile, int x, int y) {
    return call_tile_rule(tile, x, y, &LuaTileEntry::can_place_ref, "mod.tile.can_place");
}

static bool lua_tile_can_kill(terraria_tile_handle_t *tile, int x, int y) {
    return call_tile_rule(tile, x, y, &LuaTileEntry::can_kill_ref, "mod.tile.can_kill");
}

static void lua_tile_random_update(terraria_tile_handle_t *tile, int x, int y) {
    LuaTileEntry *entry = tile_from_handle(tile);
    if (!entry || entry->random_update_ref == LUA_NOREF || !call_ctx_alive(entry->L, entry->owner))
        return;
    lua_State *L = entry->L;
    lualoader::StateLock lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->random_update_ref);
    lua_pushinteger(L, x);
    lua_pushinteger(L, y);
    pcall_log(L, 2, 0, "mod.tile.random_update");
}

static bool lua_tile_get_drop(terraria_tile_handle_t *current, int x, int y,
                              int *out_item_id, int *out_stack) {
    LuaTileEntry *e = tile_from_handle(current);
    if (!e || e->on_drop_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return false;

    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    const int base_top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->on_drop_ref);
    lua_pushinteger(L, x);
    lua_pushinteger(L, y);
    if (lua_pcall(L, 2, 2, 0) != LUA_OK) {
        const char *err = lua_tostring(L, -1);
        LOG_ERROR("[mod.tile.on_drop] {}", err ? err : "<non-string error>");
        lua_settop(L, base_top);
        return false;
    }

    bool handled = false;
    const int r1_idx = base_top + 1;
    const int r2_idx = base_top + 2;
    if (lua_isboolean(L, r1_idx) && !lua_toboolean(L, r1_idx)) {
        if (out_item_id) *out_item_id = -1;
        if (out_stack) *out_stack = 0;
        handled = true;
    } else if (lua_type(L, r1_idx) == LUA_TNUMBER) {
        const int id = static_cast<int>(lua_tointeger(L, r1_idx));
        const int stack = lua_isnumber(L, r2_idx) ? static_cast<int>(lua_tointeger(L, r2_idx)) : 1;
        if (out_item_id) *out_item_id = (id > 0) ? id : -1;
        if (out_stack) *out_stack = (stack > 0) ? stack : 1;
        handled = true;
    } else if (lua_type(L, r1_idx) == LUA_TSTRING) {
        const char *iname = lua_tostring(L, r1_idx);
        const int id = iname ? resolve_content_id(TERRARIA_CONTENT_ITEM, iname) : -1;
        if (id > 0) {
            const int stack = lua_isnumber(L, r2_idx) ? static_cast<int>(lua_tointeger(L, r2_idx)) : 1;
            if (out_item_id) *out_item_id = id;
            if (out_stack) *out_stack = (stack > 0) ? stack : 1;
            handled = true;
        }
    }
    lua_settop(L, base_top);
    return handled;
}

static void update_tile_language(LuaTileEntry *e) {
    const std::string category = "tile_name_" + std::string(LUALOADER_PKG_ID) + "_" + e->owner->mod_id;
    for (const auto &l : e->lang)
        if (!l.second.empty())
            terraria_language_manager_set_text(e, static_cast<language_culture_t>(l.first),
                category.c_str(), e->name.c_str(), l.second.c_str());
}
void shutdown_tile_hooks() {
    for (auto *e : g_lua_tiles) terraria_language_manager_remove_texts(e);
}

static int l_tile_register(lua_State *L) {
    require_content_registration(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_mod_handle_t *handle = get_handle(L);
    if (!handle)
        return luaL_error(L, "mod handle missing");

    lua_getfield(L, 1, "name");
    const char *name = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
    if (!name || !*name) {
        lua_pop(L, 1);
        return luaL_error(L, "mod.tile.register: 缺少 name");
    }
    const std::string tile_name = name;
    lua_pop(L, 1);

    static const char *const allowed[] = {
        "name", "texture", "outline_texture", "object_style", "coordinate_heights", "object_height", "origin_x", "origin_y",
        "solid", "solid_top", "merge_dirt",
        "block_light", "frame_important", "min_pick", "mine_resist", "cut",
        "no_fail", "no_attach", "table", "lava_death", "water_death", "shine",
        "spelunker", "bouncy", "blend_all", "lava_immune_object", "dust_type",
        "hit_sound", "drop", "drop_stack", "on_drop", "merge_with", "adj_tiles",
        "light", "map_color", "language", "on_interact", "on_wire", "random_update", "animation", "can_place", "can_kill", "interact_sound", "container", "container_slots",
    };
    validate_content_keys(L, 1, "mod.tile.register", tile_name.c_str(), allowed,
                          sizeof(allowed) / sizeof(allowed[0]));

    bool interaction = false;
    int frames = 0, frame_height = 0, ticks = 0, start_y = 0;
    lua_getfield(L, 1, "animation");
    if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TTABLE);
        lua_getfield(L, -1, "trigger");
        static const char *const triggers[] = {"loop", "interact", nullptr};
        interaction = luaL_checkoption(L, -1, "loop", triggers) == 1;
        lua_pop(L, 1);
        frames = read_table_int_opt(L, -1, "frames", 0);
        frame_height = read_table_int_opt(L, -1, "frame_height", 0);
        ticks = read_table_int_opt(L, -1, "ticks_per_frame", 0);
        start_y = read_table_int_opt(L, -1, "start_y", 0);
        if (start_y < 0 || start_y > 32767 || (interaction && start_y != 0))
            return luaL_error(L, "Invalid animation.start_y");
        if (start_y > 0 && !terraria_tile_manager_set_loop_start_y)
            return luaL_error(L, "animation.start_y requires TEFKernel 1.5.4 on Android");
        if (frames < 2 || frame_height <= 0 || ticks <= 0)
            return luaL_error(L, "Invalid tile animation");
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "object_style");
    const terraria_tile_object_style_t style = parse_object_style(L, -1);
    lua_pop(L, 1);
    const int object_height = read_table_int_opt(L, 1, "object_height", 0);
    const int origin_x = read_table_int_opt(L, 1, "origin_x", 0);
    const int origin_y = read_table_int_opt(L, 1, "origin_y", 0);
    const int rows = object_height > 0 ? object_height : object_row_count(style);
    if (object_height < 0 || object_height > 3 || origin_x < 0 || origin_x > 2 || origin_y < 0 || origin_y >= rows)
        return luaL_error(L, "invalid tile object height or origin");
    std::array<int, 3> heights{};
    int height_count = 0;
    lua_getfield(L, 1, "coordinate_heights");
    if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TTABLE);
        height_count = rows;
        if (style == TERRARIA_TILE_OBJECT_NONE || lua_rawlen(L, -1) != static_cast<size_t>(height_count))
            return luaL_error(L, "coordinate_heights must match the number of rows in object_style");
        for (int i = 0; i < height_count; ++i) {
            lua_rawgeti(L, -1, i + 1);
            const lua_Integer height = luaL_checkinteger(L, -1);
            if (height < 1 || height > 255)
                return luaL_error(L, "coordinate_heights entries must be between 1 and 255");
            heights[i] = static_cast<int>(height);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    auto *e = new LuaTileEntry();
    std::memset(&e->tile, 0, sizeof(e->tile));
    e->owner = handle;
    e->L = L;
    e->name = tile_name;
    e->tile.object_style = style;
    e->tile.tile_height = object_height;
    e->tile.origin_x = origin_x;
    e->tile.origin_y = origin_y;
    if (height_count > 0) {
        e->coordinate_heights = heights;
        e->tile.coordinate_heights = e->coordinate_heights.data();
        e->tile.coordinate_height_count = height_count;
    }

    const bool is_none = (style == TERRARIA_TILE_OBJECT_NONE);
    const bool def_solid =
        is_none || style == TERRARIA_TILE_OBJECT_PLATFORM || style == TERRARIA_TILE_OBJECT_CLOSED_DOOR;
    const bool def_solid_top = (style == TERRARIA_TILE_OBJECT_PLATFORM);

    e->tile.solid = read_table_bool_opt(L, 1, "solid", def_solid);
    e->tile.solid_top = read_table_bool_opt(L, 1, "solid_top", def_solid_top);
    e->tile.merge_dirt = read_table_bool_opt(L, 1, "merge_dirt", false);
    const bool def_block_light =
        is_none ? e->tile.solid : (style == TERRARIA_TILE_OBJECT_CLOSED_DOOR);
    e->tile.block_light = read_table_bool_opt(L, 1, "block_light", def_block_light);
    e->tile.frame_important = read_table_bool_opt(L, 1, "frame_important", !is_none);

    e->tile.min_pick = read_table_int_opt(L, 1, "min_pick", 0);
    e->tile.mine_resist = static_cast<float>(read_table_num_opt(L, 1, "mine_resist", 1.0));
    e->tile.cut = read_table_bool_opt(L, 1, "cut", false);
    e->tile.no_fail = read_table_bool_opt(L, 1, "no_fail", false);
    e->tile.no_attach = read_table_bool_opt(L, 1, "no_attach", false);
    e->tile.table = read_table_bool_opt(L, 1, "table", false);
    e->tile.lava_death = read_table_bool_opt(L, 1, "lava_death", false);
    e->tile.water_death = read_table_bool_opt(L, 1, "water_death", false);
    e->tile.shine = read_table_int_opt(L, 1, "shine", 0);
    e->tile.spelunker = read_table_bool_opt(L, 1, "spelunker", false);
    e->tile.bouncy = read_table_bool_opt(L, 1, "bouncy", false);
    e->tile.blend_all = read_table_bool_opt(L, 1, "blend_all", false);
    e->tile.lava_immune_object = read_table_bool_opt(L, 1, "lava_immune_object", false);

    lua_getfield(L, 1, "dust_type");
    if (lua_isnumber(L, -1)) {
        e->tile.has_dust_type = true;
        e->tile.dust_type = static_cast<int>(lua_tointeger(L, -1));
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "hit_sound");
    if (lua_isnumber(L, -1)) {
        e->tile.has_hit_sound = true;
        e->tile.hit_sound_type = static_cast<int>(lua_tointeger(L, -1));
        e->tile.hit_sound_style = 1;
    } else if (lua_istable(L, -1)) {
        e->tile.has_hit_sound = true;
        e->tile.hit_sound_type = read_table_int_opt(L, -1, "type", 0);
        e->tile.hit_sound_style = read_table_int_opt(L, -1, "style", 1);
    }
    lua_pop(L, 1);

    e->tile.drop_stack = 1;
    lua_getfield(L, 1, "drop");
    if (lua_isboolean(L, -1) && !lua_toboolean(L, -1)) {
        e->tile.drop_item_id = -1;
        e->tile.drop_stack = 0;
    } else if (lua_type(L, -1) == LUA_TNUMBER) {
        const int id = static_cast<int>(lua_tointeger(L, -1));
        e->tile.drop_item_id = (id > 0) ? id : -1;
    } else if (lua_type(L, -1) == LUA_TSTRING) {
        e->drop_item_name = check_content_reference(L, -1);
        e->tile.drop_item_id = -1;
    } else if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "id");
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_getfield(L, -1, "item");
        }
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_getfield(L, -1, "name");
        }
        if (lua_type(L, -1) == LUA_TNUMBER) {
            const int id = static_cast<int>(lua_tointeger(L, -1));
            e->tile.drop_item_id = (id > 0) ? id : -1;
        } else if (lua_type(L, -1) == LUA_TSTRING) {
            e->drop_item_name = check_content_reference(L, -1);
            e->tile.drop_item_id = -1;
        }
        lua_pop(L, 1);

        int stack = read_table_int_opt(L, -1, "count", -1);
        if (stack <= 0)
            stack = read_table_int_opt(L, -1, "stack", 1);
        if (stack > 0)
            e->tile.drop_stack = stack;
    }
    lua_pop(L, 1);

    const int top_stack = read_table_int_opt(L, 1, "drop_stack", 0);
    if (top_stack > 0)
        e->tile.drop_stack = top_stack;

    lua_getfield(L, 1, "on_drop");
    if (lua_isfunction(L, -1))
        e->on_drop_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "merge_with");
    if (lua_istable(L, -1)) {
        const int n = static_cast<int>(lua_rawlen(L, -1));
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_type(L, -1) == LUA_TNUMBER) {
                const int id = static_cast<int>(lua_tointeger(L, -1));
                if (id >= 0)
                    e->merge_ids.push_back(id);
            } else if (lua_type(L, -1) == LUA_TSTRING) {
                e->merge_names.emplace_back(check_content_reference(L, -1));
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "adj_tiles");
    if (lua_istable(L, -1)) {
        const int n = static_cast<int>(lua_rawlen(L, -1));
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_type(L, -1) == LUA_TNUMBER) {
                const int id = static_cast<int>(lua_tointeger(L, -1));
                if (id >= 0)
                    e->adj_ids.push_back(id);
            } else if (lua_type(L, -1) == LUA_TSTRING) {
                e->adj_names.emplace_back(check_content_reference(L, -1));
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    bool has_light = false;
    double lr = 0.0, lg = 0.0, lb = 0.0;
    read_rgb_triple(L, 1, "light", &has_light, &lr, &lg, &lb);
    if (has_light) {
        e->tile.lighted = true;
        e->tile.light_r = static_cast<float>(lr);
        e->tile.light_g = static_cast<float>(lg);
        e->tile.light_b = static_cast<float>(lb);
    }

    bool has_map = false;
    double mr = 0.0, mg = 0.0, mb = 0.0;
    read_rgb_triple(L, 1, "map_color", &has_map, &mr, &mg, &mb);
    if (has_map) {
        auto clamp_u8 = [](double v) -> unsigned char {
            const int iv = static_cast<int>(v);
            return static_cast<unsigned char>(std::max(0, std::min(255, iv)));
        };
        e->tile.has_map_color = true;
        e->tile.map_r = clamp_u8(mr);
        e->tile.map_g = clamp_u8(mg);
        e->tile.map_b = clamp_u8(mb);
    }

    lua_getfield(L, 1, "language");
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            if (lua_type(L, -2) == LUA_TSTRING) {
                const int culture = culture_from_lang_key(lua_tostring(L, -2));
                if (culture > 0) {
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        e->lang[culture] = lua_tostring(L, -1);
                    } else if (lua_istable(L, -1)) {
                        lua_getfield(L, -1, "name");
                        if (lua_type(L, -1) == LUA_TSTRING)
                            e->lang[culture] = lua_tostring(L, -1);
                        lua_pop(L, 1);
                    }
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    e->tile.has_map_name = !e->lang.empty();

    lua_getfield(L, 1, "texture");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *rel = lua_tostring(L, -1);
        e->texture_path = resolve_item_image(handle->private_dir, handle->mod_dir, rel);
        if (e->texture_path.empty())
            LOG_WARN("[mod.tile] {}: 未找到贴图 {}", tile_name, rel);
    }
    lua_pop(L, 1);

    e->tile.parent_modloader_id = LUALOADER_PKG_ID;
    e->tile.parent_id = handle->mod_id.c_str();
    e->tile.internal_name = e->name.c_str();
    e->tile.runtime_id = -1;
    e->tile.tile_ops.get_texture = lua_tile_get_texture;
    e->tile.tile_ops.get_drop = (e->on_drop_ref != LUA_NOREF) ? lua_tile_get_drop : nullptr;
    e->tile.tile_ops.get_light = nullptr;
    e->tile.container = read_table_bool_opt(L, 1, "container", false);
    e->tile.container_slots = read_table_int_opt(L, 1, "container_slots", 0);
    lua_getfield(L, 1, "on_interact");
    if (lua_isfunction(L, -1)) {
        e->on_interact_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        e->tile.interactable = true;
        e->tile.tile_ops.on_interact = lua_tile_on_interact;
        lua_getfield(L, 1, "interact_sound");
        if (lua_type(L, -1) == LUA_TSTRING)
            e->interact_sound = load_bound_sound(L, lua_tostring(L, -1));
        lua_pop(L, 1);
    } else {
        lua_pop(L, 1);
    }

    lua_getfield(L, 1, "outline_texture");
    const bool has_outline = !lua_isnil(L, -1);
    if (lua_type(L, -1) == LUA_TSTRING) {
        e->outline_path = resolve_item_image(handle->private_dir, handle->mod_dir,
                                             lua_tostring(L, -1));
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "on_wire");
    if (lua_isfunction(L, -1))
        e->on_wire_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);
    lua_getfield(L, 1, "random_update");
    if (lua_isfunction(L, -1))
        e->random_update_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "can_place");
    if (lua_isfunction(L, -1))
        e->can_place_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);
    lua_getfield(L, 1, "can_kill");
    if (lua_isfunction(L, -1))
        e->can_kill_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    bool registered = false;
    if (!has_outline) {
        registered = terraria_tile_manager_register_tile(&e->tile);
    } else if (e->outline_path.empty()) {
        LOG_ERROR("[mod.tile] {}: outline_texture 必须指向可读取的 PNG", tile_name);
    } else if (!terraria_tile_manager_register_with_outline) {
        LOG_ERROR("[mod.tile] {}: 当前内核不支持 outline_texture", tile_name);
    } else {
        registered = terraria_tile_manager_register_with_outline(&e->tile, lua_tile_get_outline);
    }
    if (registered) {
        std::vector<const char *> merge, adjacent;
        for (const auto &name : e->merge_names) merge.push_back(name.c_str());
        for (const auto &name : e->adj_names) adjacent.push_back(name.c_str());
        if (!terraria_tile_manager_set_references(&e->tile,
                e->drop_item_name.empty() ? nullptr : e->drop_item_name.c_str(),
                merge.data(), merge.size(), e->merge_ids.data(), e->merge_ids.size(),
                adjacent.data(), adjacent.size(), e->adj_ids.data(), e->adj_ids.size())) {
            terraria_tile_manager_unregister_tile(&e->tile);
            registered = false;
        }
    }
    if (registered && e->interact_sound && (!terraria_content_bind_sound ||
        !terraria_content_bind_sound(TERRARIA_CONTENT_TILE, &e->tile, TERRARIA_SOUND_INTERACT,
                                     bound_sound_source(e->interact_sound)))) {
        terraria_tile_manager_unregister_tile(&e->tile);
        registered = false;
    }
    if (registered && e->on_wire_ref != LUA_NOREF &&
        (!terraria_tile_manager_set_wire_callback ||
         !terraria_tile_manager_set_wire_callback(&e->tile, lua_tile_on_wire))) {
        terraria_tile_manager_unregister_tile(&e->tile);
        registered = false;
    }
    if (registered && e->random_update_ref != LUA_NOREF &&
        (!terraria_tile_manager_set_random_update_callback ||
         !terraria_tile_manager_set_random_update_callback(&e->tile, lua_tile_random_update))) {
        terraria_tile_manager_unregister_tile(&e->tile);
        registered = false;
    }
    if (registered && (e->can_place_ref != LUA_NOREF || e->can_kill_ref != LUA_NOREF) &&
        (!terraria_tile_manager_set_rules ||
         !terraria_tile_manager_set_rules(
             &e->tile, e->can_place_ref == LUA_NOREF ? nullptr : lua_tile_can_place,
             e->can_kill_ref == LUA_NOREF ? nullptr : lua_tile_can_kill))) {
        terraria_tile_manager_unregister_tile(&e->tile);
        registered = false;
    }
    auto set_animation = interaction ? terraria_tile_manager_set_interaction_animation
                                     : terraria_tile_manager_set_animation;
    if (registered && frames > 0 &&
        (!set_animation || !set_animation(&e->tile, frames, frame_height, ticks) ||
         (start_y > 0 && !terraria_tile_manager_set_loop_start_y(&e->tile, start_y)))) {
        terraria_tile_manager_unregister_tile(&e->tile);
        registered = false;
    }
    if (!registered) {
        LOG_ERROR("[mod.tile] {}: 注册失败", tile_name);
        if (e->on_drop_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->on_drop_ref);
        if (e->on_interact_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->on_interact_ref);
        if (e->on_wire_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->on_wire_ref);
        if (e->random_update_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->random_update_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->can_place_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, e->can_kill_ref);
        delete e;
        lua_pushnil(L);
        return 1;
    }

    e->registered = true;
    g_lua_tiles.push_back(e);
    if (!e->lang.empty()) {
        update_tile_language(e);
    }
    lua_pushboolean(L, true);
    return 1;
}

static const luaL_Reg mod_tile_functions[] = {
#if defined(__ANDROID__)
    {"set_draw_lights", tile_light::set},
#endif
    {"register", l_tile_register},
    {nullptr, nullptr},
};

void unregister_tiles(lua_mod_handle_t *handle) {
#if defined(__ANDROID__)
    if (handle) tile_light::replace(handle, {});
#endif
    if (!handle)
        return;
    for (size_t i = g_lua_tiles.size(); i-- > 0;) {
        LuaTileEntry *e = g_lua_tiles[i];
        if (e->owner != handle)
            continue;
        if (e->registered)
            terraria_tile_manager_unregister_tile(&e->tile);
        if (handle->L && e->on_drop_ref != LUA_NOREF)
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->on_drop_ref);
        if (handle->L && e->on_interact_ref != LUA_NOREF)
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->on_interact_ref);
        if (handle->L && e->on_wire_ref != LUA_NOREF)
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->on_wire_ref);
        if (handle->L && e->random_update_ref != LUA_NOREF)
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->random_update_ref);
        if (handle->L) {
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->can_place_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->can_kill_ref);
        }
        terraria_language_manager_remove_texts(e);
        delete e;
        g_lua_tiles.erase(g_lua_tiles.begin() + static_cast<long>(i));
    }
}

void add_tile(lua_State *L) {
    luaL_setfuncs(L, mod_tile_functions, 0);
    lua_pushboolean(L, true);
    lua_setfield(L, -2, "coordinate_heights_supported");
#if defined(__ANDROID__)
    lua_pushboolean(L, terraria_tile_manager_set_loop_start_y != nullptr);
#else
    lua_pushboolean(L, false);
#endif
    lua_setfield(L, -2, "loop_start_y_supported");
}

} // namespace lualoader::lua_api
