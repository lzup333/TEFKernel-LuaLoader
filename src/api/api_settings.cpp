#include "api_internal.hpp"
#include "tefkernel/terraria/mod_settings.h"
#include <array>
#include <climits>
#include <memory>
#include <utility>
#include <vector>

namespace lualoader::lua_api {
namespace {
struct Row {
    std::string label;
    std::array<std::string, 12> labels;
    std::array<const char *, 12> choices{};
    int value = 0;
};
struct Page {
    lua_mod_handle_t *owner = nullptr;
    lua_State *state = nullptr;
    std::string title;
    std::string group_title;
    std::vector<Row> rows;
    std::vector<terraria_mod_setting_t> descriptions;
    int change = LUA_NOREF;
    terraria_mod_settings_t native{};
};
constexpr size_t max_pages = TERRARIA_MOD_SETTINGS_MAX_PAGES;
std::array<std::unique_ptr<Page>, max_pages> pages;
unsigned long long next_label;

template<size_t Slot>
int get_value(size_t index) { return pages[Slot]->rows[index].value; }

template<size_t Slot>
bool set_value(size_t index, int value) {
    const auto &page = pages[Slot];
    const auto &spec = page->descriptions[index];
    if (value < spec.min || value > spec.max) return false;
    auto &current = page->rows[index].value;
    if (spec.step && value == current) return true;
    if (page->change != LUA_NOREF) {
        auto *L = page->state;
        lualoader::StateLock lock(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, page->change);
        lua_pushinteger(L, static_cast<lua_Integer>(index + 1));
        lua_pushinteger(L, value);
        if (lua_pcall(L, 2, 1, 0) != LUA_OK) {
            const char *error = lua_tostring(L, -1);
            LOG_ERROR("settings.on_change failed: {}", error ? error : "<non-string error>");
            lua_pop(L, 1);
            return false;
        }
        const bool accepted = !lua_isboolean(L, -1) || lua_toboolean(L, -1);
        lua_pop(L, 1);
        if (!accepted) return false;
    }
    current = value;
    return true;
}

template<size_t... Slots>
constexpr auto getters(std::index_sequence<Slots...>) { return std::array{&get_value<Slots>...}; }
template<size_t... Slots>
constexpr auto setters(std::index_sequence<Slots...>) { return std::array{&set_value<Slots>...}; }
constexpr auto get_callbacks = getters(std::make_index_sequence<max_pages>{});
constexpr auto set_callbacks = setters(std::make_index_sequence<max_pages>{});

bool text_at(lua_State *L, int index, std::string &out) {
    if (lua_type(L, index) != LUA_TSTRING) return false;
    size_t size = 0;
    const char *text = lua_tolstring(L, index, &size);
    if (!size || size > 255) return false;
    out.assign(text, size);
    return out.find('\0') == std::string::npos;
}

bool read_int(lua_State *L, int table, const char *key, int &out) {
    lua_pushstring(L, key);
    lua_rawget(L, table);
    bool valid = lua_isinteger(L, -1);
    const lua_Integer value = valid ? lua_tointeger(L, -1) : 0;
    lua_pop(L, 1);
    valid = valid && value >= INT_MIN && value <= INT_MAX;
    if (valid) out = static_cast<int>(value);
    return valid;
}

bool read_row(lua_State *L, Row &row, terraria_mod_setting_t &spec) {
    const int table = lua_gettop(L);
    lua_pushliteral(L, "label");
    lua_rawget(L, table);
    const bool has_label = read_ui_label(L, -1, row.label);
    lua_pop(L, 1);
    if (!has_label) return false;
    spec.label = row.label.c_str();
    spec.step = 1;
    lua_pushliteral(L, "kind");
    lua_rawget(L, table);
    std::string kind;
    const bool has_kind = text_at(L, -1, kind);
    lua_pop(L, 1);
    if (!has_kind) return false;
    if (kind == "action") {
        spec.step = 0;
        return true;
    }
    if (!read_int(L, table, "value", row.value)) return false;
    if (kind == "toggle") {
        static const char *const labels[]{"TEFModSettings.Off", "TEFModSettings.On"};
        spec.max = 1;
        spec.choices = labels;
    } else if (kind == "choice") {
        lua_pushliteral(L, "choices");
        lua_rawget(L, table);
        const auto count = lua_istable(L, -1) ? lua_rawlen(L, -1) : 0;
        if (count < 2 || count > row.labels.size()) return false;
        for (size_t i = 0; i < count; ++i) {
            lua_rawgeti(L, -1, static_cast<lua_Integer>(i + 1));
            if (!read_ui_label(L, -1, row.labels[i])) return false;
            lua_pop(L, 1);
            row.choices[i] = row.labels[i].c_str();
        }
        lua_pop(L, 1);
        spec.min = 1;
        spec.max = static_cast<int>(count);
        spec.choices = row.choices.data();
    } else if (kind == "integer") {
        if (!read_int(L, table, "min", spec.min) || !read_int(L, table, "max", spec.max)) return false;
    } else return false;
    return row.value >= spec.min && row.value <= spec.max;
}

int fail(lua_State *L, const char *message) {
    lua_pushnil(L);
    lua_pushstring(L, message);
    return 2;
}

int register_page(lua_State *L, bool allow_multiple, bool grouped = false) {
    luaL_checktype(L, 2, LUA_TTABLE);
    if (!lua_isnoneornil(L, 3)) luaL_checktype(L, 3, LUA_TFUNCTION);
    auto *owner = get_handle(L);
    if (!owner) return fail(L, "no Lua Mod owner");
    size_t slot = max_pages;
    for (size_t i = 0; i < max_pages; ++i) {
        if (!allow_multiple && pages[i] && pages[i]->owner == owner)
            return fail(L, "this Mod already has a settings page");
        if (!pages[i] && slot == max_pages) slot = i;
    }
    if (slot == max_pages) return fail(L, "settings page limit reached");
    if (!terraria_mod_settings_register_page || !terraria_mod_settings_unregister_page)
        return fail(L, "this kernel does not support mod settings");
    auto pending = std::make_unique<Page>();
    if (grouped && (!terraria_mod_settings_register_category || !read_ui_label(L, 4, pending->group_title)))
        return fail(L, "settings categories require a compatible kernel and a group title");
    const auto count = lua_rawlen(L, 2);
    if (!read_ui_label(L, 1, pending->title) || !count || count > TERRARIA_MOD_SETTINGS_MAX_ROWS)
        return fail(L, "expected a title and 1–128 settings");
    pending->rows.resize(static_cast<size_t>(count));
    pending->descriptions.resize(static_cast<size_t>(count));
    for (size_t i = 0; i < count; ++i) {
        const int top = lua_gettop(L);
        lua_rawgeti(L, 2, static_cast<lua_Integer>(i + 1));
        const bool valid = lua_istable(L, -1) && read_row(L, pending->rows[i], pending->descriptions[i]);
        lua_settop(L, top);
        if (!valid || (!pending->descriptions[i].step && (!grouped || !lua_isfunction(L, 3)))) {
            lua_pushnil(L);
            lua_pushfstring(L, "invalid setting at index %d", static_cast<int>(i + 1));
            return 2;
        }
    }
    pending->owner = owner;
    pending->state = owner->L;
    pending->native = {pending->title.c_str(), pending->descriptions.data(), static_cast<size_t>(count),
                       get_callbacks[slot], set_callbacks[slot], nullptr};
    if (lua_isfunction(L, 3)) {
        lua_pushvalue(L, 3);
        pending->change = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    const bool registered = grouped
        ? terraria_mod_settings_register_category(owner, pending->group_title.c_str(), &pending->native)
        : terraria_mod_settings_register_page(&pending->native);
    if (!registered) {
        luaL_unref(L, LUA_REGISTRYINDEX, pending->change);
        return fail(L, "settings page unavailable (kernel limit reached)");
    }
    pages[slot] = std::move(pending);
    lua_pushboolean(L, true);
    return 1;
}

int register_single_page(lua_State *L) {
    return register_page(L, false);
}

int register_additional_page(lua_State *L) {
    return register_page(L, true);
}

int register_category(lua_State *L) {
    lua_settop(L, 4);
    lua_rotate(L, 1, -1);
    return register_page(L, true, true);
}

int sync_values(lua_State *L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    const auto *owner = get_handle(L);
    if (!owner) return fail(L, "no Lua Mod owner");
    const size_t count = lua_rawlen(L, 1);
    std::vector<std::pair<int *, int>> updates;
    for (const auto &page : pages) {
        if (!page || page->owner != owner) continue;
        for (size_t i = 0; i < page->rows.size(); ++i) {
            if (!page->descriptions[i].step) continue;
            if (updates.size() >= count) return fail(L, "missing setting values");
            lua_rawgeti(L, 1, static_cast<lua_Integer>(updates.size() + 1));
            const bool integer = lua_isinteger(L, -1);
            const lua_Integer value = lua_tointeger(L, -1);
            lua_pop(L, 1);
            const auto &spec = page->descriptions[i];
            if (!integer || value < spec.min || value > spec.max) return fail(L, "setting value out of range");
            updates.emplace_back(&page->rows[i].value, static_cast<int>(value));
        }
    }
    if (updates.empty() || updates.size() != count) return fail(L, "unexpected setting value count");
    for (const auto &[destination, value] : updates) *destination = value;
    lua_pushboolean(L, true);
    return 1;
}
}

bool read_ui_label(lua_State *L, int index, std::string &out, size_t max_bytes) {
    if (lua_type(L, index) != LUA_TTABLE) return text_at(L, index, out) && out.size() <= max_bytes;
    auto *owner = get_handle(L);
    if (!owner || !terraria_language_manager_set_text) return false;
    index = lua_absindex(L, index);
    std::array<std::string, 13> labels;
    lua_pushnil(L);
    while (lua_next(L, index)) {
        const int culture = lua_type(L, -2) == LUA_TSTRING ? culture_from_lang_key(lua_tostring(L, -2)) : 0;
        if (!culture || !labels[culture].empty() || !text_at(L, -1, labels[culture])
            || labels[culture].size() > max_bytes) {
            lua_pop(L, 2);
            return false;
        }
        lua_pop(L, 1);
    }
    if (labels[LANGUAGE_ENGLISH].empty()) return false;
    const std::string key = "lua_" + std::to_string(++next_label);
    for (size_t i = 1; i < labels.size(); ++i) {
        if (!labels[i].empty() && !terraria_language_manager_set_text(owner, static_cast<language_culture_t>(i),
                "TEFModUI", key.c_str(), labels[i].c_str())) return false;
    }
    out = "TEFModUI." + key;
    return true;
}

void add_settings(lua_State *L) {
    lua_pushcfunction(L, register_single_page);
    lua_setfield(L, -2, "register");
    lua_pushcfunction(L, register_additional_page);
    lua_setfield(L, -2, "register_page");
    lua_pushcfunction(L, register_category);
    lua_setfield(L, -2, "register_category");
    lua_pushcfunction(L, sync_values);
    lua_setfield(L, -2, "sync_values");
}

void unregister_settings(lua_mod_handle_t *handle) {
    if (terraria_language_manager_remove_texts) terraria_language_manager_remove_texts(handle);
    for (auto &page : pages) {
        if (!page || page->owner != handle) continue;
        terraria_mod_settings_unregister_page(&page->native);
        luaL_unref(page->state, LUA_REGISTRYINDEX, page->change);
        page.reset();
    }
}
} // namespace lualoader::lua_api
