#if defined(__ANDROID__)
#include "controls.hpp"
#else
#include "keybind.hpp"
#endif
/*******************************************************************************
 * LuaLoader - lua engine
 * Copyright (C) 2026 lzup333
 * Author: lzup333
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 *******************************************************************************/

#include "lua_engine.hpp"
#include "lua_api.hpp"
#include "lua_state_lock.hpp"

#include <filesystem>
#include <cstdint>
#include <cstring>
#include <limits>
#include <cmath>
#include <cstdlib>

#include "tefkernel/patchlib/field.h"
#include <optional>
#include <string>
#include <vector>

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

#include "logger.hpp"
#include "platform.hpp"

namespace lualoader::lua_engine {

static int traceback(lua_State *L) {
    const char *msg = lua_tostring(L, 1);
    if (msg) {
        luaL_traceback(L, L, msg, 1);
    } else {
        lua_pushliteral(L, "<error object>");
    }
    return 1;
}

/// 打开全部 Lua 标准库（base/table/string/math/utf8/coroutine/io/os/debug/package）。
/// 说明：LuaLoader 不再限制 Lua 能力；Mod 是否可信由玩家自行审查 Mod 包决定。
static void open_all_libs(lua_State *L) {
    luaL_openlibs(L);
}

/// 配置 package：把 Mod 目录加入 package.path，保证 require 能加载 Mod 自带的 Lua 模块。
/// 原生 C 模块不再支持（不注入 cpath、不分发 SDK，写 C 请用 KernelLoaderMod）；
/// package 库保持 Lua 原样——只"不提供"，不"阻断"。
static void configure_package(lua_State *L, const std::string &mod_dir) {
    lua_getglobal(L, "package");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }

    // 在默认搜索路径前追加 Mod 目录
    lua_getfield(L, -1, "path");
    const char *default_path = lua_tostring(L, -1);
    const std::string mod_pattern = mod_dir + "/?.lua;" + mod_dir + "/?/init.lua;";
    const std::string pattern = mod_pattern + (default_path ? default_path : "");
    lua_pop(L, 1);
    lua_pushstring(L, pattern.c_str());
    lua_setfield(L, -2, "path");

    lua_pop(L, 1);
}

/// 执行 Mod 入口脚本。
static bool run_entry(lua_State *L, const std::string &path, std::string &err) {
    lualoader::StateLock state_lock(L);
    if (luaL_loadfile(L, path.c_str()) != LUA_OK) {
        const char *msg = lua_tostring(L, -1);
        err = msg ? msg : "failed to load lua file";
        lua_pop(L, 1);
        return false;
    }

    lua_pushcfunction(L, traceback);
    lua_insert(L, 1);
    if (lua_pcall(L, 0, 1, 1) != LUA_OK) {
        const char *msg = lua_tostring(L, -1);
        err = msg ? msg : "failed to run lua file";
        lua_pop(L, 2); // error + traceback function
        return false;
    }
    lua_remove(L, 1); // traceback function
    return true;
}

/// 调用生命周期函数，第一个参数是全局 mod 表。
static void protected_call(lua_State *L, const int ref, const char *what,
                           std::optional<bool> server_character = std::nullopt) {
    if (ref == LUA_NOREF)
        return;
    lualoader::StateLock state_lock(L);
    const int base = lua_gettop(L);
    lua_pushcfunction(L, traceback);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_getglobal(L, "mod");
    if (server_character.has_value())
        lua_pushboolean(L, *server_character);
    if (lua_pcall(L, server_character.has_value() ? 2 : 1, 0, base + 1) != LUA_OK) {
        const char *msg = lua_tostring(L, -1);
        LOG_ERROR("[lua] {} failed: {}", what, msg ? msg : "unknown error");
    }
    lua_settop(L, base);
}

/// 从入口脚本的全局环境保存生命周期函数。函数不存在时允许省略，类型错误则拒绝加载。
static bool ref_lifecycle_field(lua_State *L, const int table_idx, const char *key, int &out,
                                std::string &err) {
    lua_getfield(L, table_idx, key);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        out = LUA_NOREF;
        return true;
    }
    if (!lua_isfunction(L, -1)) {
        err = std::string("entry lifecycle field '") + key + "' must be a function";
        lua_pop(L, 1);
        return false;
    }
    int ref = LUA_NOREF;
    ref = luaL_ref(L, LUA_REGISTRYINDEX);
    out = ref;
    return true;
}



/// 解析入口脚本路径。优先使用内核部署 Mod 资源的位置 <private_dir>/lib/，
/// 与 KernelLoader 查找动态库的约定保持一致，并提供若干回退路径便于本地开发。
static std::vector<std::filesystem::path> entry_candidates(const lua_mod_handle_t *handle,
                                                           const std::string &config_dir) {
    const std::vector<std::filesystem::path> dirs = {
        std::filesystem::path(handle->private_dir) / "lib",
        std::filesystem::path(handle->private_dir),
        std::filesystem::path(config_dir),
        std::filesystem::path(config_dir) / "Resources" / "lib",
    };
    std::vector<std::filesystem::path> candidates;
    for (const auto &dir : dirs) {
        candidates.push_back(dir / handle->entry);
    }
    return candidates;
}

/// 为单个 Mod 建立独立的 Lua 状态机并执行入口脚本。
///
/// 顺序很重要：
///   1. 定位入口脚本（同时确定 mod_dir，package.path 依赖它）
///   2. 创建 Lua 状态机
///   3. 打开标准库 → 配置 package.path（不注入 Mod 原生库目录）
///   4. 注入全局 mod 表（日志/文件/patch/gui...）
///   5. 执行入口脚本；失败时走 close()，先注销回调/钩子再关状态机
///   6. 缓存全局 load/on_save/on_gui 等生命周期函数
bool load(lua_mod_handle_t *handle, const std::string &config_path, const std::string &private_dir, std::string &err) {
    handle->private_dir = private_dir;
    handle->platform = LUALOADER_PLATFORM_NAME;
    handle->arch = LUALOADER_ARCH_NAME;
    if (handle->entry.empty())
        handle->entry = "main.lua";

    // 1) 找入口脚本：优先内核部署位置 <private_dir>/lib，再逐级回退。
    const std::string config_dir = std::filesystem::path(config_path).parent_path().string();
    std::string entry_path;
    for (const auto &candidate : entry_candidates(handle, config_dir)) {
        if (std::filesystem::exists(candidate)) {
            entry_path = candidate.string();
            break;
        }
    }
    if (entry_path.empty()) {
        err = "entry script not found: " + (std::filesystem::path(private_dir) / "lib" / handle->entry).string();
        return false;
    }
    handle->mod_dir = std::filesystem::path(entry_path).parent_path().string();

    // 2) 每个 Mod 一份独立的 lua_State，Mod 之间互不影响。
    lua_State *L = luaL_newstate();
    if (!L) {
        err = "failed to create Lua state";
        return false;
    }
    handle->L = L;
    lualoader::install_state_lock(L);

    // 3) 标准库 + package.path（不再注入 Mod 原生库目录）。
    open_all_libs(L);
    configure_package(L, handle->mod_dir);

    // 4) 注入 mod 表；必须在执行入口脚本之前完成。
    lua_api::register_api(L, handle);

    // Lua 标准库已有 load。只有入口替换了它，才把它当成 Mod 回调。
    lua_getglobal(L, "load");
    const auto standard_load = lua_tocfunction(L, -1);
    lua_pop(L, 1);

    // 5) 执行入口脚本。
    LOG_INFO("Running Lua entry: {}", entry_path);
    if (!run_entry(L, entry_path, err)) {
        LOG_ERROR("Failed to run Lua mod {}: {}", handle->mod_id, err);
        // 入口可能已经装了钩子/注册了回调；必须在 Lua 状态机还活着时统一注销。
        close(handle);
        return false;
    }

    lua_pop(L, 1);
    lua_pushglobaltable(L);
    const int globals = lua_gettop(L);
    lua_getglobal(L, "load");
    const bool uses_standard_load = standard_load && lua_tocfunction(L, -1) == standard_load;
    lua_pop(L, 1);

    const bool valid =
        (uses_standard_load || ref_lifecycle_field(L, globals, "load", handle->init_ref, err)) &&
        ref_lifecycle_field(L, globals, "on_ResetEffects", handle->reset_effects_ref, err) &&
        ref_lifecycle_field(L, globals, "on_Hurt", handle->hurt_ref, err) &&
        ref_lifecycle_field(L, globals, "on_Death", handle->death_ref, err) &&
        ref_lifecycle_field(L, globals, "on_Respawn", handle->respawn_ref, err) &&
        ref_lifecycle_field(L, globals, "on_UpdateBuffs", handle->update_buffs_ref, err) &&
        ref_lifecycle_field(L, globals, "on_UpdateEquips", handle->update_equips_ref, err) &&
        ref_lifecycle_field(L, globals, "on_ItemCheck", handle->item_check_ref, err) &&
        ref_lifecycle_field(L, globals, "on_save", handle->save_ref, err) &&
        ref_lifecycle_field(L, globals, "on_load", handle->load_ref, err) &&
        ref_lifecycle_field(L, globals, "on_world_save", handle->world_save_ref, err) &&
        ref_lifecycle_field(L, globals, "on_world_load", handle->world_load_ref, err) &&
        ref_lifecycle_field(L, globals, "on_world_exit", handle->world_exit_ref, err) &&
        ref_lifecycle_field(L, globals, "on_server_join", handle->server_join_ref, err) &&
        ref_lifecycle_field(L, globals, "on_server_leave", handle->server_leave_ref, err) &&
        ref_lifecycle_field(L, globals, "on_gui", handle->gui_ref, err);
    lua_pop(L, 1);
    if (!valid)
        close(handle);
    return valid;
}

bool call_init(lua_mod_handle_t *handle) {
    if (handle->init_ref == LUA_NOREF)
        return true;

    lua_State *L = handle->L;
    lualoader::StateLock lock(L);
    const int base = lua_gettop(L);
    lua_pushcfunction(L, traceback);
    lua_rawgeti(L, LUA_REGISTRYINDEX, handle->init_ref);
    handle->registering = true;
    const int result = lua_pcall(L, 0, 0, base + 1);
    handle->registering = false;
    if (result != LUA_OK)
        LOG_ERROR("[lua] load failed for {}: {}", handle->mod_id, lua_tostring(L, -1));
    lua_settop(L, base);
    return result == LUA_OK;
}

namespace {

constexpr char player_metatable[] = "LuaLoader.Schema3.Player";

struct PlayerView {
    patch_handle_t player;
};

struct PlayerProperty {
    const char *name;
    const char *field;
    patch_type_t type;
    patch_handle_t handle{};
};

PlayerProperty player_properties[] = {
    {"life", "statLife", PATCH_INT32},
    {"max_life", "statLifeMax2", PATCH_INT32},
    {"mana", "statMana", PATCH_INT32},
    {"max_mana", "statManaMax2", PATCH_INT32},
    {"defense", "statDefense", PATCH_INT32},
    {"immune_time", "immuneTime", PATCH_INT32},
    {"move_speed", "moveSpeed", PATCH_FLOAT},
    {"max_run_speed", "maxRunSpeed", PATCH_FLOAT},
    {"run_acceleration", "runAcceleration", PATCH_FLOAT},
    {"gravity", "gravity", PATCH_FLOAT},
};

PlayerView *check_player(lua_State *L) {
    auto *view = static_cast<PlayerView *>(luaL_checkudata(L, 1, player_metatable));
    luaL_argcheck(L, view->player != nullptr, 1, "player is only valid during the event");
    return view;
}

const PlayerProperty &check_player_property(lua_State *L) {
    const char *name = luaL_checkstring(L, 2);
    for (const auto &property : player_properties) {
        if (std::strcmp(name, property.name) == 0) {
            if (!patchlib_is_valid(property.handle))
                luaL_error(L, "Player property '%s' is unavailable", name);
            return property;
        }
    }

    luaL_error(L, "Unknown player property '%s'", name);
    std::abort();
}

int read_player_property(lua_State *L) {
    const auto *view = check_player(L);
    const auto &property = check_player_property(L);
    if (property.type == PATCH_FLOAT) {
        float value = 0;
        patchlib_field_get_value(property.handle, view->player, &value);
        lua_pushnumber(L, value);
    } else {
        int32_t value = 0;
        patchlib_field_get_value(property.handle, view->player, &value);
        lua_pushinteger(L, value);
    }
    return 1;
}

int write_player_property(lua_State *L) {
    const auto *view = check_player(L);
    const auto &property = check_player_property(L);
    if (property.type == PATCH_FLOAT) {
        const auto value = luaL_checknumber(L, 3);
        luaL_argcheck(L, std::isfinite(value) &&
                             std::abs(value) <= std::numeric_limits<float>::max(),
                      3, "expected a finite float");
        auto field_value = static_cast<float>(value);
        patchlib_field_set_value(property.handle, view->player, &field_value);
    } else {
        const auto value = luaL_checkinteger(L, 3);
        luaL_argcheck(L, value >= 0 && value <= std::numeric_limits<int32_t>::max(),
                      3, "expected a non-negative 32-bit integer");
        auto field_value = static_cast<int32_t>(value);
        patchlib_field_set_value(property.handle, view->player, &field_value);
    }
    return 0;
}

} // namespace

void bind_player_fields(patch_handle_t player_type) {
    for (auto &property : player_properties) {
        property.handle = patchlib_type_get_field(player_type, property.field);
        if (patchlib_is_valid(property.handle) &&
            patchlib_field_get_type(property.handle) != property.type) {
            patchlib_free(property.handle);
            property.handle = nullptr;
        }
    }
}

void free_player_fields() {
    for (auto &property : player_properties) {
        patchlib_free(property.handle);
        property.handle = nullptr;
    }
}

void call_player_event(lua_mod_handle_t *handle, int ref, const char *event, patch_handle_t player,
                       bool has_damage, double damage) {
    lua_State *L = handle->L;
    if (!L)
        return;

    lualoader::StateLock lock(L);
    const int base = lua_gettop(L);

    // 回调结束前保留一份强引用，使保存到 Lua 变量里的视图也能安全失效。
    auto *view = static_cast<PlayerView *>(lua_newuserdatauv(L, sizeof(PlayerView), 0));
    *view = {player};
    if (luaL_newmetatable(L, player_metatable)) {
        lua_pushcfunction(L, read_player_property);
        lua_setfield(L, -2, "__index");
        lua_pushcfunction(L, write_player_property);
        lua_setfield(L, -2, "__newindex");
        lua_pushliteral(L, "Player");
        lua_setfield(L, -2, "__metatable");
    }
    lua_setmetatable(L, -2);

    lua_pushcfunction(L, traceback);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_pushvalue(L, base + 1);
    if (has_damage) lua_pushnumber(L, damage);
    const int result = lua_pcall(L, has_damage ? 2 : 1, 0, base + 2);
    view->player = nullptr;
    if (result != LUA_OK)
        LOG_ERROR("[lua] {} failed for {}: {}", event, handle->mod_id, lua_tostring(L, -1));
    lua_settop(L, base);
}

void call_on_save(lua_mod_handle_t *handle) {
    if (!handle || !handle->L)
        return;
    protected_call(handle->L, handle->save_ref, "lifecycle.on_save");
}

void call_on_gui(lua_mod_handle_t *handle) {
    if (!handle || !handle->L)
        return;
    protected_call(handle->L, handle->gui_ref, "lifecycle.on_gui");
}

void call_on_world_exit(lua_mod_handle_t *handle) {
    if (handle && handle->L)
        protected_call(handle->L, handle->world_exit_ref, "lifecycle.on_world_exit");
}

void call_on_server_join(lua_mod_handle_t *handle, bool server_character) {
    if (handle && handle->L)
        protected_call(handle->L, handle->server_join_ref, "lifecycle.on_server_join", server_character);
}

void call_on_server_leave(lua_mod_handle_t *handle) {
    if (handle && handle->L)
        protected_call(handle->L, handle->server_leave_ref, "lifecycle.on_server_leave");
}

void uninstall_hooks(lua_mod_handle_t *handle) {
    if (!handle)
        return;
    lualoader::StateLock state_lock(handle->L);
    lua_api::uninstall_all_hooks(handle);
}

/// 关闭一个 Mod 的全部运行时资源。
///
/// 顺序不能反：
///   1. 先卸载钩子；
///   2. 再注销物品/弹幕/Buff/NPC/配方等 C++ 侧回调（此时 Lua 状态机必须还活着，
///      因为注销过程可能要读 Lua 注册表/引用）；
///   3. 最后 lua_close：触发 Lua 的 __gc，Lua 自己打开的动态库（CLIBS）也由它释放。
///
/// 如果先 lua_close 再注销，C++ 侧持有的引用/句柄就会指向已释放的状态机。
void close(lua_mod_handle_t *handle) {
    if (!handle)
        return;

    // 关闭期间独占状态机：先取锁，收尾完成后再解锁。
    // 不用 StateLock 的原因：它析构时才 unlock，而这里还要销毁锁本身。
    lua_State *L = handle->L;
    lualoader::StateLockSlot *lock_slot = L ? lualoader::state_lock_slot(L) : nullptr;
    struct CloseGuard {
        lualoader::StateLockSlot *slot;
        explicit CloseGuard(lualoader::StateLockSlot *s) : slot(s) {
            if (slot)
                slot->mutex.lock();
        }
        ~CloseGuard() {
            // 只解锁不 delete：可能还有别的线程正阻塞在这把锁上，
            // 释放掉会让它们在 unlock 时踩已释放内存（与 hook slot 的处理一致）。
            if (slot)
                slot->mutex.unlock();
        }
    } close_guard(lock_slot);

    // 1) 卸载钩子（同时释放全局 hook slot）。
    lua_api::uninstall_all_hooks(handle);
    // 2) 注销各类注册回调，避免 C++ 侧继续调用已销毁的 Lua 函数。
    lua_api::unregister_items(handle);
    lua_api::unregister_prefixes(handle);
    lua_api::unregister_buffs(handle);
    lua_api::unregister_projectiles(handle);
    lua_api::unregister_npcs(handle);
    lua_api::unregister_tiles(handle);
    lua_api::unregister_recipes(handle);
    lua_api::unregister_settings(handle);
    // 3) 关状态机；原生库句柄由 Lua 自己管理并在这里一并释放。
    if (L) {
#if defined(__ANDROID__)
        controls::unregister_owner(handle);
#else
        keybind::unregister_owner(handle);
#endif
        // 先摘掉锁指针：之后任何 StateLock 都不会再拿到这块即将释放的内存
        lualoader::state_lock_slot(L) = nullptr;
        lua_close(L);
        handle->L = nullptr;
    }
    // 4) 清掉注册表引用/网络回调，避免悬垂。
    handle->initialized = false;
    handle->reset_effects_ref = LUA_NOREF;
    handle->hurt_ref = handle->death_ref = handle->respawn_ref = LUA_NOREF;
    handle->update_buffs_ref = LUA_NOREF;
    handle->update_equips_ref = LUA_NOREF;
    handle->item_check_ref = LUA_NOREF;
    handle->init_ref = LUA_NOREF;
    handle->save_ref = LUA_NOREF;
    handle->load_ref = handle->world_save_ref = handle->world_load_ref = LUA_NOREF;
    handle->world_exit_ref = handle->server_join_ref = handle->server_leave_ref = LUA_NOREF;
    handle->gui_ref = LUA_NOREF;
    handle->net_recv_refs.clear();
}

} // namespace lualoader::lua_engine
