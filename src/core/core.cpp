#if defined(__ANDROID__)
#include "controls.hpp"
#else
#include "keybind.hpp"
#endif
/*******************************************************************************
 * LuaLoader - core
 * Copyright (C) 2026 lzup333
 * Based on KernelLoader (https://github.com/eternalfuture-e38299/TEFKernel-KernelLoader)
 *   Copyright (C) 2026 eternalfuture-e38299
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

#include "core.hpp"
#include "tefkernel/terraria/wrapper/content_defaults.h"
#include "tefkernel/terraria/wrapper/recipe_manager.h"
#include "tefkernel/terraria/wrapper/npc_manager.h"
#include "tefkernel/terraria/wrapper/item_manager.h"
#include "tefkernel/terraria/wrapper/projectile_manager.h"
#include "tefkernel/terraria/wrapper/tile_manager.h"
#include "tefkernel/terraria/wrapper/language_manager.h"
#include "tefkernel/terraria/asset.h"
#include "companion_save.hpp"
#include "lua_api.hpp"
#include "lua_state_lock.hpp"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "json.hpp"
#include "logger.hpp"
#include "tefkernel/terraria/netmanager.h"
#include "tefkernel/patchlib/type.h"
#include "tefkernel/terraria/main.h"
#include "tefkernel/terraria/player_events.h"
#include "lua_engine.hpp"
#include "platform.hpp"
#ifdef LUALOADER_GUI
#include "gui.hpp"
#endif

#include <cstdint>
#include <set>
#include <stdexcept>
#include <vector>

#include "tefkernel/patchlib/field.h"
#include "tefkernel/patchlib/method.h"
#include "tefkernel/patchlib/property.h"
#include "tefkernel/patchlib/struct/string.h"
#include "tefkernel/patchlib/type.h"
#include "tefkernel/tefstd/vector.h"

API_EXPORT const ml_ops_t *API_CALL ml_create() {
    static ml_ops_t ml_ops{};

    ml_ops.cleanup_ml = lualoader::core::cleanup_ml;
    ml_ops.get_info = lualoader::core::get_info;
    ml_ops.get_multiplayer_info = lualoader::core::get_multiplayer_info;
    ml_ops.init_ml = lualoader::core::init_ml;
    ml_ops.init_mod = lualoader::core::init_mod;
    ml_ops.load_mod = lualoader::core::load_mod;
    ml_ops.reload_mod = nullptr; /* 热重载已移除 */
    ml_ops.unload_mod = lualoader::core::unload_mod;

    return &ml_ops;
}

namespace {


patch_hook_id_t g_player_save_hook = PATCH_HOOK_INVALID_ID;

void player_save_postfix(patch_handle_t instance, void **args, void *result,
                         const patch_method_signature_t *signature) {
    (void)instance;
    (void)args;
    (void)result;
    (void)signature;
    lualoader::companion_save::player_saved(args && args[0] ?
        *static_cast<patch_handle_t *>(args[0]) : nullptr);
}

void install_player_save_hook() {
    if (g_player_save_hook != PATCH_HOOK_INVALID_ID)
        return;
    patch_handle_t player = patchlib_type_get_type("Terraria", "Player");
    if (!patchlib_is_valid(player)) {
        LOG_WARN("[lifecycle] Terraria.Player not found; on_save disabled");
        return;
    }
    patch_handle_t save = patchlib_type_get_method_by_param_count(player, "InternalSavePlayerFile", 1);
    patchlib_free(player);
    if (!patchlib_is_valid(save)) {
        LOG_WARN("[lifecycle] Player.InternalSavePlayerFile(1) not found; on_save disabled");
        return;
    }
    g_player_save_hook = patchlib_install_prepost_hook(save, nullptr, player_save_postfix);
    patchlib_free(save);
    if (g_player_save_hook == PATCH_HOOK_INVALID_ID)
        LOG_ERROR("[lifecycle] failed to install Player.SavePlayer postfix");
    else
        LOG_INFO("[lifecycle] on_save hooked to Player.InternalSavePlayerFile");
}

void uninstall_player_save_hook() {
    if (g_player_save_hook == PATCH_HOOK_INVALID_ID)
        return;
    patchlib_uninstall_hook(g_player_save_hook);
    g_player_save_hook = PATCH_HOOK_INVALID_ID;
}

void reject_unknown_keys(const nlohmann::json &object, const std::set<std::string> &allowed,
                         const char *where) {
    for (const auto &[key, value] : object.items()) {
        (void)value;
        if (allowed.find(key) == allowed.end())
            throw std::invalid_argument(std::string(where) + ": unknown field '" + key + "'");
    }
}

std::string require_string(const nlohmann::json &object, const char *key, const char *where) {
    if (!object.contains(key) || !object.at(key).is_string() || object.at(key).get<std::string>().empty())
        throw std::invalid_argument(std::string(where) + ": '" + key + "' must be a non-empty string");
    return object.at(key).get<std::string>();
}

int require_positive_int(const nlohmann::json &object, const char *key, const char *where) {
    if (!object.contains(key) || !object.at(key).is_number_integer())
        throw std::invalid_argument(std::string(where) + ": '" + key + "' must be an integer");
    const int value = object.at(key).get<int>();
    if (value <= 0)
        throw std::invalid_argument(std::string(where) + ": '" + key + "' must be greater than zero");
    return value;
}

void parse_runtime_manifest(const nlohmann::json &root, lualoader::lua_mod_handle_t *handle,
                            bool &multiplayer_safe) {
    if (!root.is_object())
        throw std::invalid_argument("luamod.json: root must be an object");
    reject_unknown_keys(root, {"schema_version", "entry", "api_version", "version", "multiplayer", "display_name"},
                        "luamod.json");

    if (require_positive_int(root, "schema_version", "luamod.json") != 3 ||
        require_positive_int(root, "api_version", "luamod.json") != 3)
        throw std::invalid_argument("luamod.json: schema_version and api_version must both be 3");

    handle->entry = require_string(root, "entry", "luamod.json");
    const std::filesystem::path entry(handle->entry);
    if (entry.is_absolute() || entry.extension() != ".lua" || handle->entry.find('\\') != std::string::npos)
        throw std::invalid_argument("luamod.json: 'entry' must be a relative .lua path using '/'");
    for (const auto &part : entry) {
        if (part == "..")
            throw std::invalid_argument("luamod.json: 'entry' must not contain '..'");
    }

    if (!root.contains("version") || !root.at("version").is_object())
        throw std::invalid_argument("luamod.json: 'version' must be an object");
    const auto &version = root.at("version");
    reject_unknown_keys(version, {"name", "code"}, "luamod.json.version");
    handle->info.version = require_string(version, "name", "luamod.json.version");
    handle->info.version_code = require_positive_int(version, "code", "luamod.json.version");
    if (root.contains("display_name"))
        handle->info.display_name = require_string(root, "display_name", "luamod.json");

    if (!root.contains("multiplayer") || !root.at("multiplayer").is_object())
        throw std::invalid_argument("luamod.json: 'multiplayer' must be an object");
    const auto &multiplayer = root.at("multiplayer");
    reject_unknown_keys(multiplayer, {"safe"}, "luamod.json.multiplayer");
    if (!multiplayer.contains("safe") || !multiplayer.at("safe").is_boolean())
        throw std::invalid_argument("luamod.json.multiplayer: 'safe' must be a boolean");
    multiplayer_safe = multiplayer.at("safe").get<bool>();
}

} // namespace

/// 加载一个 Lua Mod（由内核在安装/启用时调用）。
///
/// 流程：
///   1. 校验 manifest/path，重复加载直接忽略
///   2. 严格读取 schema 3 的 luamod.json；未知字段和旧格式直接拒绝
///   3. lua_engine::load 创建独立状态机并执行入口脚本
///   4. 成功后才放进 lua_mod_handles / 联机信息表
///
/// 任何一步失败都会走 lua_engine::close，确保状态机/回调/原生库不残留。
ml_result_t lualoader::core::load_mod(mod_manifest_t *mod_manifest) {
    if (!mod_manifest || !mod_manifest->path) {
        LOG_ERROR("load_mod: null manifest or path");
        return ML_ERROR_INVALID_PARAM;
    }

    // 重复加载同一个 Mod 会被忽略（热重载已移除；更换版本请重启游戏）。
    const std::string mod_id = mod_manifest->mod_id ? mod_manifest->mod_id : "";
    if (lua_mod_handles.find(mod_id) != lua_mod_handles.end()) {
        LOG_WARN("Lua mod already loaded: {}", mod_id);
        return ML_SUCCESS;
    }

    LOG_INFO("Starting to load Lua mod: mod_id={}, path={}, private_dir={}",
             mod_manifest->mod_id ? mod_manifest->mod_id : "(null)", mod_manifest->path,
             mod_manifest->private_dir ? mod_manifest->private_dir : "(null)");

    std::filesystem::path config_path(mod_manifest->path);
    if (!std::filesystem::exists(config_path)) {
        LOG_ERROR("Mod config not found: {}", config_path.string());
        return ML_ERROR_NOT_FOUND;
    }

    auto *handle = new lua_mod_handle_t;
    auto *multiplayer_info = new multiplayer_mod_info_t;

    try {
        std::ifstream mod_file(config_path);
        auto json_data = nlohmann::json::parse(mod_file);

        handle->mod_id = mod_manifest->mod_id ? mod_manifest->mod_id : "";
        if (handle->mod_id.empty())
            throw std::invalid_argument("TEFKernel did not provide a mod id");
        handle->config_path = config_path.string();
        handle->logs_dir = mod_manifest->logs_dir ? mod_manifest->logs_dir : "";
        bool multiplayer_safe = false;
        parse_runtime_manifest(json_data, handle, multiplayer_safe);



        std::string err;
        const std::string private_dir =
            mod_manifest->private_dir ? mod_manifest->private_dir : config_path.parent_path().string();
        if (!lua_engine::load(handle, config_path.string(), private_dir, err)) {
            LOG_ERROR("Failed to load Lua mod {}: {}", handle->mod_id, err);
            // load 失败时可能已预加载原生库，必须 close 以释放（否则句柄泄漏/残留）
            lua_engine::close(handle);
            delete handle;
            delete multiplayer_info;
            return ML_ERROR;
        }

        multiplayer_info->mod_id = strdup(handle->mod_id.c_str());
        multiplayer_info->is_multiplayer_safe = multiplayer_safe ? 1 : 0;
        multiplayer_info->version = strdup(handle->info.version.c_str());
        multiplayer_info->version_code = handle->info.version_code;

        lua_mod_handles.emplace(handle->mod_id, handle);
        lua_mod_multiplayer_infos.emplace(handle->mod_id, multiplayer_info);

        LOG_INFO("Lua mod loaded: {} v{}, entry={}", handle->mod_id, handle->info.version, handle->entry);
        return ML_SUCCESS;
    } catch (const nlohmann::json::parse_error &e) {
        LOG_ERROR("JSON parse error while loading mod {}: {}", mod_manifest->mod_id, e.what());
    } catch (const std::filesystem::filesystem_error &e) {
        LOG_ERROR("Filesystem error while loading mod {}: {}", mod_manifest->mod_id, e.what());
    } catch (const std::exception &e) {
        LOG_ERROR("Exception while loading mod {}: {}", mod_manifest->mod_id, e.what());
    }

    lua_engine::close(handle);
    delete handle;
    delete multiplayer_info;
    return ML_ERROR;
}

/// 卸载一个 Lua Mod（由内核在禁用/退出时调用）。
/// 加载器直接统一注销资源并关闭状态机；Mod 不参与退出清理。
ml_result_t lualoader::core::unload_mod(mod_manifest_t *mod_manifest) {
    if (!mod_manifest || !mod_manifest->mod_id) {
        LOG_ERROR("unload_mod: null manifest or mod_id");
        return ML_ERROR_INVALID_PARAM;
    }
    LOG_INFO("Unloading Lua mod: {}", mod_manifest->mod_id);

    const auto it = lua_mod_handles.find(mod_manifest->mod_id);
    if (it == lua_mod_handles.end()) {
        LOG_WARN("Mod not found: {}", mod_manifest->mod_id);
        return ML_ERROR_NOT_FOUND;
    }

    auto *handle = it->second;

    gui::on_mod_unloaded(mod_manifest->mod_id);
    lua_engine::close(handle);
    delete handle;

    const auto info_it = lua_mod_multiplayer_infos.find(mod_manifest->mod_id);
    if (info_it != lua_mod_multiplayer_infos.end()) {
        free(const_cast<char *>(info_it->second->mod_id));
        free(const_cast<char *>(info_it->second->version));
        delete info_it->second;
        lua_mod_multiplayer_infos.erase(info_it);
    }

    lua_mod_handles.erase(it);
    LOG_INFO("Lua mod unloaded: {}", mod_manifest->mod_id);
    return ML_SUCCESS;
}

/// 依次调用所有 Mod 的全局 on_gui(mod)（由 GUI 每帧渲染时调用）。
void lualoader::core::call_all_on_gui() {
    for (auto &kv : lua_mod_handles) {
        lua_engine::call_on_gui(kv.second);
    }
}

void lualoader::core::call_all_on_save() {
    for (auto &kv : lua_mod_handles)
        lua_engine::call_on_save(kv.second);
}

namespace {

struct PlayerEvent {
    const char *method;
    int parameter_count;
    const char *callback;
    int lualoader::lua_mod_handle_t::*ref;
    patch_hook_id_t hook{PATCH_HOOK_INVALID_ID};
};

PlayerEvent player_events[] = {
    {"ResetEffects", 0, "on_ResetEffects", &lualoader::lua_mod_handle_t::reset_effects_ref},
    {"UpdateBuffs", 1, "on_UpdateBuffs", &lualoader::lua_mod_handle_t::update_buffs_ref},
    {"UpdateEquips", 1, "on_UpdateEquips", &lualoader::lua_mod_handle_t::update_equips_ref},
    {"ItemCheck", 0, "on_ItemCheck", &lualoader::lua_mod_handle_t::item_check_ref},
};

bool player_fields_bound = false;
bool kernel_player_events[3]{};

void kernel_player_event(terraria_player_event_t event, patch_handle_t player, double damage) {
    const char *names[] = {"on_Hurt", "on_Death", "on_Respawn"};
    for (const auto &entry : lualoader::core::lua_mod_handles) {
        auto *handle = entry.second;
        const int refs[] = {handle->hurt_ref, handle->death_ref, handle->respawn_ref};
        if (handle->initialized && refs[event] != LUA_NOREF)
            lualoader::lua_engine::call_player_event(handle, refs[event], names[event], player,
                                                     event != TERRARIA_PLAYER_RESPAWN, damage);
    }
}

template <size_t Index>
void player_event_postfix(patch_handle_t player, void **, void *, const patch_method_signature_t *) {
    if (!player)
        return;

    const auto &event = player_events[Index];
    for (const auto &entry : lualoader::core::lua_mod_handles) {
        auto *handle = entry.second;
        const int ref = handle->*(event.ref);
        if (handle->initialized && ref != LUA_NOREF)
            lualoader::lua_engine::call_player_event(handle, ref, event.callback, player);
    }
}

bool install_player_events(const lualoader::lua_mod_handle_t *handle) {
    const int refs[] = {handle->hurt_ref, handle->death_ref, handle->respawn_ref};
    for (int i = 0; i < 3; ++i) {
        if (refs[i] == LUA_NOREF || kernel_player_events[i]) continue;
        if (!terraria_player_event_register || !terraria_player_event_unregister ||
            !terraria_player_event_register(static_cast<terraria_player_event_t>(i), kernel_player_event)) {
            LOG_ERROR("Cannot install player event {} for Lua mod {}", i, handle->mod_id);
            return false;
        }
        kernel_player_events[i] = true;
        if (!player_fields_bound) {
            const auto player = patchlib_type_get_type("Terraria", "Player");
            if (patchlib_is_valid(player)) {
                lualoader::lua_engine::bind_player_fields(player);
                player_fields_bound = true;
                patchlib_free(player);
            }
        }
    }
    const postfix_callback_t callbacks[] = {
        player_event_postfix<0>, player_event_postfix<1>,
        player_event_postfix<2>, player_event_postfix<3>,
    };
    static_assert(sizeof(callbacks) / sizeof(callbacks[0]) ==
                  sizeof(player_events) / sizeof(player_events[0]));

    for (size_t i = 0; i < sizeof(player_events) / sizeof(player_events[0]); ++i) {
        auto &event = player_events[i];
        if (handle->*(event.ref) == LUA_NOREF || event.hook != PATCH_HOOK_INVALID_ID)
            continue;

        const auto player = patchlib_type_get_type("Terraria", "Player");
        if (patchlib_is_valid(player)) {
            const auto method = patchlib_type_get_method_by_param_count(
                player, event.method, event.parameter_count);
            if (patchlib_is_valid(method))
                event.hook = patchlib_install_prepost_hook(method, nullptr, callbacks[i]);
            if (event.hook != PATCH_HOOK_INVALID_ID && !player_fields_bound) {
                lualoader::lua_engine::bind_player_fields(player);
                player_fields_bound = true;
            }
            patchlib_free(method);
            patchlib_free(player);
        }

        if (event.hook == PATCH_HOOK_INVALID_ID) {
            LOG_ERROR("Cannot install Player.{} for Lua mod {}", event.method, handle->mod_id);
            return false;
        }
    }
    return true;
}

} // namespace

/// 调用入口脚本的全局 load()。
/// 由内核在 load_mod 成功后调用。
ml_result_t lualoader::core::init_mod(mod_manifest_t *mod_manifest) {
    if (!mod_manifest || !mod_manifest->mod_id)
        return ML_ERROR_INVALID_PARAM;
    LOG_INFO("Initializing Lua mod: {}", mod_manifest->mod_id);

    const auto it = lua_mod_handles.find(mod_manifest->mod_id);
    if (it == lua_mod_handles.end()) {
        LOG_ERROR("Cannot initialize mod - not found: {}", mod_manifest->mod_id);
        return ML_ERROR_NOT_FOUND;
    }

    auto *handle = it->second;
    if (!install_player_events(handle)) {
        unload_mod(mod_manifest);
        return ML_ERROR;
    }

    if (handle->initialized)
        return ML_SUCCESS;
    if (!lua_engine::call_init(handle)) {
        unload_mod(mod_manifest);
        return ML_ERROR;
    }
    handle->initialized = true;
    LOG_INFO("Lua mod initialized: {}", mod_manifest->mod_id);
    return ML_SUCCESS;
}

const multiplayer_mod_info_t *lualoader::core::get_multiplayer_info(mod_manifest_t *mod_manifest) {
    if (!mod_manifest || !mod_manifest->mod_id)
        return nullptr;
    const auto it = lua_mod_multiplayer_infos.find(mod_manifest->mod_id);
    if (it == lua_mod_multiplayer_infos.end()) {
        LOG_WARN("Multiplayer info not found for mod: {}", mod_manifest->mod_id);
        return nullptr;
    }
    return it->second;
}

namespace {
bool g_ml_inited = false; // init_ml 幂等（内核可能调用两次）
} // namespace

/// 内核收到的 Mod 消息 → 对应 Mod 的 mod.net.on(channel)(payload, player)
static void on_mod_message(const char *mod_id, const char *channel, const uint8_t *data, int len, int player) {
    if (!mod_id)
        return;
    const auto it = lualoader::core::lua_mod_handles.find(mod_id);
    if (it == lualoader::core::lua_mod_handles.end() || !it->second)
        return;
    lualoader::lua_mod_handle_t *h = it->second;
    if (!h->L)
        return;

    const auto cb = h->net_recv_refs.find(channel ? channel : "");
    if (cb == h->net_recv_refs.end())
        return; // 该频道没注册回调，忽略

    lua_State *L = h->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, cb->second);
    lua_pushlstring(L, reinterpret_cast<const char *>(data), (size_t)len);
    lua_pushinteger(L, player);
    if (lua_pcall(L, 2, 0, 0) != LUA_OK) {
        const char *err = lua_tostring(L, -1);
        LOG_ERROR("[net] {}: on({}) failed: {}", mod_id, channel, err ? err : "?");
        lua_pop(L, 1);
    }
}

/// 加载器初始化（内核启动时调用；幂等，重复调用直接忽略）。
///
/// 负责：日志、联机消息回调、原生按键（Android 触摸 / PC 键盘）、GUI 渲染钩子。
/// 注意：服务端没有 GraphicsDevice/spriteBatch，必须跳过 GUI 安装。
ml_result_t lualoader::core::init_ml(ml_entry_t *ml_entry) {
    if (!terraria_content_write_default || !terraria_content_difficulty_tier ||
        !terraria_content_set_default || !terraria_content_set_reference ||
        !terraria_content_set_npc_difficulty_default || !terraria_content_bind_sound ||
        !terraria_content_resolve || !terraria_recipe_add_config ||
        !terraria_recipe_register_named_group || !terraria_recipe_unregister_named_group ||
        !terraria_recipe_apply_named_groups || !terraria_npc_manager_set_named_shop ||
        !terraria_npc_manager_set_loot || !terraria_asset_load_png || !terraria_texture2d_load_png ||
        !terraria_npc_manager_configure_named_extra || !terraria_tile_manager_set_references ||
        !terraria_item_manager_set_equipment || !terraria_projectile_manager_spawn ||
        !terraria_item_manager_set_shimmer_target ||
        !terraria_audio_manager_load_file || !terraria_audio_manager_play_vanilla ||
        !terraria_content_bind_vanilla_sound ||
        !terraria_content_set_object_default ||
        !terraria_language_manager_set_text || !terraria_language_manager_remove_texts ||
        !terraria_language_manager_npc_moods) {
        LOG_ERROR("LuaLoader requires TEFKernel content defaults API");
        return ML_ERROR;
    }
    LOG_INFO("Initializing LuaLoader...");
    LOG_DEBUG("Platform: {}, Architecture: {}", LUALOADER_PLATFORM_NAME, LUALOADER_ARCH_NAME);

    if (g_ml_inited) {
        LOG_DEBUG("[init] init_ml called again, ignored");
        return ML_SUCCESS;
    }
    g_ml_inited = true;

    logger::init();
    logger::init_mod();

    install_player_save_hook();
    companion_save::install();

    // 联机：注册内核 Mod 消息回调（客户端发包 → 服务端这里分发）
    terraria_net_set_mod_message_handler(on_mod_message);

#if defined(__ANDROID__)
    if (ml_entry && ml_entry->private_dir)
        controls::configure_storage(ml_entry->private_dir);
    controls::install();
#else
    keybind::install();
#endif
    // 读取加载器隐藏配置（<private_dir>/config.json），按需开启调试工具
    if (ml_entry && ml_entry->private_dir) {
#ifdef LUALOADER_GUI
        gui::configure_storage(ml_entry->private_dir);
#endif
    }

#ifdef LUALOADER_GUI
    // 原生 GUI 对 Mod 开放：定义全局 on_gui 的 Mod 都会被绘制。
    // 绘制走游戏自身的 XNA/Unity SpriteBatch。
    // 服务端（TerrariaServer）没有 GraphicsDevice / spriteBatch，
    // 安装 GUI 钩子会空指针崩溃，必须跳过。
    if (terraria_main_is_server())
        LOG_INFO("[gui] server mode: native GUI disabled");
    else
        gui::install();
#endif

    LOG_INFO("LuaLoader initialized successfully");
    return ML_SUCCESS;
}

/// 加载器关闭（内核退出/重载时调用）。
/// 逆序拆掉 init_ml 建立的东西：联机回调 → GUI → 所有 Mod → 全局回调 → 日志。
ml_result_t lualoader::core::cleanup_ml(ml_entry_t *ml_entry) {
    LOG_INFO("Cleaning up LuaLoader...");

    terraria_net_set_mod_message_handler(nullptr);
    uninstall_player_save_hook();
    for (int i = 0; i < 3; ++i) {
        if (kernel_player_events[i])
            terraria_player_event_unregister(static_cast<terraria_player_event_t>(i), kernel_player_event);
        kernel_player_events[i] = false;
    }
    for (auto &event : player_events) {
        if (event.hook != PATCH_HOOK_INVALID_ID) {
            patchlib_uninstall_hook(event.hook);
            event.hook = PATCH_HOOK_INVALID_ID;
        }
    }
    lua_engine::free_player_fields();
    player_fields_bound = false;
    companion_save::shutdown();

#ifdef LUALOADER_GUI
    gui::shutdown();
#endif

#if !defined(__ANDROID__)
    /* 必须在关闭 Mod 之前调用：内核 shutdown 会把当前键位写盘，
     * 先 unregister 会让注册项为空，保存出空配置。 */
    keybind::shutdown();
#endif

    for (auto &entry : lua_mod_handles) {
        lua_engine::close(entry.second);
        delete entry.second;
    }
    lua_mod_handles.clear();

    lua_api::shutdown_global_hooks();

    for (auto &entry : lua_mod_multiplayer_infos) {
        free(const_cast<char *>(entry.second->mod_id));
        free(const_cast<char *>(entry.second->version));
        delete entry.second;
    }
    lua_mod_multiplayer_infos.clear();

    LOG_INFO("LuaLoader cleaned up successfully");

    logger::shutdown_mod();
    logger::shutdown();

    g_ml_inited = false;
    return ML_SUCCESS;
}

/// 返回从发行清单生成的加载器版本信息。
const ml_info_t *lualoader::core::get_info() {
    static ml_info_t info = {
        "lzup333.lualoader", LUALOADER_VERSION_CODE, LUALOADER_VERSION, 1, 0, nullptr,
    };
    return &info;
}
