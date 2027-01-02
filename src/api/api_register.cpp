#if defined(__ANDROID__)
#include "controls.hpp"
#else
#include "keybind.hpp"
#endif
#include "api_internal.hpp"
#include "core.hpp"
#include "companion_save.hpp"
#include "tefkernel/terraria/wrapper/language_manager.h"

#include <climits>

namespace lualoader::lua_api {

static int l_content_mod_display_name(lua_State *L) {
    const char *mod_id = luaL_checkstring(L, 1);
    const auto it = core::lua_mod_handles.find(mod_id);
    if (it == core::lua_mod_handles.end() || it->second->info.display_name.empty()) {
        lua_pushnil(L);
        return 1;
    }
    const auto &name = it->second->info.display_name;
    lua_pushlstring(L, name.data(), name.size());
    return 1;
}

static int decode_png(lua_State *L) {
    size_t size = 0;
    const char *bytes = luaL_checklstring(L, 1, &size);
    const auto limit = luaL_optinteger(L, 2, 4194304);
    int w = 0, h = 0;
    // 先检查图片头，再分配像素缓冲区。
    if (limit < 1 || limit > 4194304 || size > 16 * 1024 * 1024 ||
        !image::png_dimensions(bytes, size, w, h) || w <= 0 || h <= 0 || w > limit / h) {
        lua_pushnil(L);
        lua_pushliteral(L, "invalid or oversized PNG");
        return 2;
    }
    std::vector<unsigned char> pixels;
    if (!image::decode_png(bytes, size, pixels, w, h)) {
        lua_pushnil(L);
        lua_pushliteral(L, "PNG decode failed");
        return 2;
    }
    lua_pushlstring(L, reinterpret_cast<const char *>(pixels.data()), pixels.size());
    lua_pushinteger(L, w);
    lua_pushinteger(L, h);
    return 3;
}

static int current_language(lua_State *L) {
    // 顺序与language_culture_t一致，语言键与物品、设置和按键共用。
    static constexpr const char *codes[] = {
        nullptr, "en", "de", "it", "fr", "es", "ru", "zh", "pt", "pl", "ja", "ko", "zh-hant"
    };
    static_assert(std::size(codes) == LANGUAGE_CHINESE_TRADITIONAL + 1);
    const int id = terraria_language_manager_get_current_culture
        ? terraria_language_manager_get_current_culture() : LANGUAGE_UNKNOWN;
    if (id <= 0 || id > LANGUAGE_CHINESE_TRADITIONAL) {
        lua_pushnil(L);
        lua_pushinteger(L, 0);
    } else {
        lua_pushstring(L, codes[id]);
        lua_pushinteger(L, id);
    }
    return 2;
}

static terraria_content_kind_t lua_content_kind(lua_State *L) {
    static const char *const names[] = {"item", "projectile", "tile", "buff", "npc", "prefix", nullptr};
    static constexpr terraria_content_kind_t kinds[] = {
        TERRARIA_CONTENT_ITEM, TERRARIA_CONTENT_PROJECTILE, TERRARIA_CONTENT_TILE,
        TERRARIA_CONTENT_BUFF, TERRARIA_CONTENT_NPC, TERRARIA_CONTENT_PREFIX,
    };
    return kinds[luaL_checkoption(L, 1, nullptr, names)];
}

static int resolve_lua_content(lua_State *L) {
    const auto kind = lua_content_kind(L);
    return resolve_content_id(kind, check_content_reference(L, 2));
}

static int l_content_is_loaded(lua_State *L) {
    lua_pushboolean(L, resolve_lua_content(L) >= 0);
    return 1;
}

static int l_content_id(lua_State *L) {
    const int id = resolve_lua_content(L);
    if (id < 0)
        lua_pushnil(L);
    else
        lua_pushinteger(L, id);
    return 1;
}

static int l_content_reference(lua_State *L) {
    const auto kind = lua_content_kind(L);
    const auto id = luaL_checkinteger(L, 2);
    terraria_content_info_t info{};
    if (id < 0 || id > INT_MAX || !terraria_content_get ||
        !terraria_content_get(kind, static_cast<int>(id), &info) ||
        !info.loader_id || !info.mod_id || !info.internal_name) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushfstring(L, "%s:%s:%s", info.loader_id, info.mod_id, info.internal_name);
    return 1;
}

/// Lua 发生“无保护错误”时会调用这里：记录当前 hook 槽位与 traceback，便于定位
static int l_panic(lua_State *L) {
    static bool in_panic = false;
    const char *msg = lua_tostring(L, -1);
    LOG_ERROR("[lua] PANIC (slot={}, phase={}): {}", g_active_hook_slot.load(), g_active_hook_phase.load(),
              msg ? msg : "<non-string error>");
    if (!in_panic && msg) {
        in_panic = true;
        luaL_traceback(L, L, msg, 1);
        if (const char *tb = lua_tostring(L, -1))
            LOG_ERROR("[lua] {}", tb);
        in_panic = false;
    }
    return 0;
}

/// 向 Lua 状态机注入全局 mod 表，并注册所有子 API。
///
/// 结构（节选）：
///   mod = {
///     id, mod_dir, private_dir, platform, arch, version,
///     log / trace / debug / info / warn / error / fatal,
///     read_file / write_file / file_exists,
///     patch = { ... },
///     item / projectile / buff / npc / net / recipe = { ... },
///     gui = { ... }（启用 GUI 时）,
///     controls = { ... }（Android 触摸按钮 / PC 原生键盘键位）
///   }
///
/// 必须在执行入口脚本之前调用。
void register_api(lua_State *L, lua_mod_handle_t *handle) {
    lua_atpanic(L, l_panic);
    // 注册表里保存 Mod 句柄，供所有 C 回调通过 get_handle() 取用。
    lua_pushlightuserdata(L, handle);
    lua_setfield(L, LUA_REGISTRYINDEX, HANDLE_KEY);

    // 托管句柄元表：__gc 由 Lua GC 自动释放内核句柄（Android 上释放为空操作）
    luaL_newmetatable(L, OWNED_HANDLE_MT);
    lua_pushcfunction(L, l_owned_handle_gc);
    lua_setfield(L, -2, "__gc");
    lua_pop(L, 1);

    // 钩子句柄元表：不再注册 __gc 自动卸载，钩子只在显式 :remove()
    // 或 Mod 卸载时移除（否则丢弃返回值会被 Lua GC 误卸载）
    luaL_newmetatable(L, HOOK_METATABLE);
    lua_pushcfunction(L, l_hook_remove);
    lua_setfield(L, -2, "remove");
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);

    // 全局 mod 表
    lua_newtable(L);

    lua_pushstring(L, handle->mod_id.c_str());
    lua_setfield(L, -2, "id");
    lua_pushstring(L, handle->mod_dir.c_str());
    lua_setfield(L, -2, "mod_dir");
    lua_pushstring(L, handle->private_dir.c_str());
    lua_setfield(L, -2, "private_dir");
    lua_pushstring(L, handle->platform.c_str());
    lua_setfield(L, -2, "platform");
    lua_pushstring(L, handle->arch.c_str());
    lua_setfield(L, -2, "arch");
    lua_pushstring(L, handle->info.version.c_str());
    lua_setfield(L, -2, "version");

    lua_pushcfunction(L, l_mod_log);
    lua_setfield(L, -2, "log");
    lua_pushcfunction(L, l_mod_trace);
    lua_setfield(L, -2, "trace");
    lua_pushcfunction(L, l_mod_debug);
    lua_setfield(L, -2, "debug");
    lua_pushcfunction(L, l_mod_info);
    lua_setfield(L, -2, "info");
    lua_pushcfunction(L, l_mod_warn);
    lua_setfield(L, -2, "warn");
    lua_pushcfunction(L, l_mod_error);
    lua_setfield(L, -2, "error");
    lua_pushcfunction(L, l_mod_fatal);
    lua_setfield(L, -2, "fatal");

    lua_pushcfunction(L, l_mod_read_file);
    lua_setfield(L, -2, "read_file");
    lua_pushcfunction(L, decode_png);
    lua_setfield(L, -2, "decode_png");
    lua_pushcfunction(L, l_mod_write_file);
    lua_setfield(L, -2, "write_file");
    lua_pushcfunction(L, l_mod_file_exists);
    lua_setfield(L, -2, "file_exists");

    // 每个子 API 都是独立 table；失败时对应 add_* 会尽量保持栈平衡。
    lua_newtable(L);
    add_patch_core(L);
    add_patch_array(L);
    add_patch_inspect(L);
    add_patch_container(L);
    add_patch_struct(L);
    add_patch_hook(L);
    lua_setfield(L, -2, "patch");

    lua_newtable(L);
    add_item(L);
    lua_setfield(L, -2, "item");

    lua_newtable(L);
    add_prefix(L);
    lua_setfield(L, -2, "prefix");

    lua_newtable(L);
    lua_pushcfunction(L, l_content_is_loaded);
    lua_setfield(L, -2, "is_loaded");
    lua_pushcfunction(L, l_content_id);
    lua_setfield(L, -2, "id");
    lua_pushcfunction(L, l_content_reference);
    lua_setfield(L, -2, "reference");
    lua_pushcfunction(L, l_content_mod_display_name);
    lua_setfield(L, -2, "mod_display_name");
    lua_setfield(L, -2, "content");

    lua_newtable(L);
    add_audio(L);
    lua_setfield(L, -2, "audio");

    lua_newtable(L);
    add_projectile(L);
    lua_setfield(L, -2, "projectile");

    lua_newtable(L);
    add_buff(L);
    lua_setfield(L, -2, "buff");

    lua_newtable(L);
    add_npc(L);
    lua_setfield(L, -2, "npc");

    lua_newtable(L);
    add_tile(L);
    lua_setfield(L, -2, "tile");

    lua_newtable(L);
    add_net(L);
    lua_setfield(L, -2, "net");

    lua_newtable(L);
    lua_pushcfunction(L, current_language);
    lua_setfield(L, -2, "current");
    lua_setfield(L, -2, "language");

    lua_newtable(L);
    add_recipe(L);
    lua_setfield(L, -2, "recipe");
    lua_newtable(L);
    add_settings(L);
    lua_setfield(L, -2, "settings");
    lualoader::companion_save::register_api(L);

#ifdef LUALOADER_GUI
    lualoader::gui::register_api(L, handle);
#endif

#if defined(__ANDROID__)
    controls::register_api(L, handle);
#else
    keybind::register_api(L, handle);
#endif
    // 最后把完整 mod 表设为全局，并弹掉栈顶副本。
    lua_pushvalue(L, -1);
    lua_setglobal(L, "mod");
    lua_pop(L, 1);
}

/// 卸载某个 Mod 安装的所有钩子。
/// 先复制槽位列表：release_slot() 会从 handle->hook_slots 里 erase 当前项。
void uninstall_all_hooks(lua_mod_handle_t *handle) {
    if (!handle)
        return;
    const std::vector<int> slots = handle->hook_slots;
    for (const int slot : slots) {
        release_slot(slot);
    }
}

/// 加载器关闭时注销所有全局（跨 Mod）注册回调。
void shutdown_global_hooks() {
    shutdown_item_hooks();
    shutdown_prefix_hooks();
    shutdown_buff_hooks();
    shutdown_npc_hooks();
    shutdown_tile_hooks();
    shutdown_recipe_hooks();
}

} // namespace lualoader::lua_api
