#if defined(__ANDROID__)

/**
 * PE（手机版）原生触摸按键桥接。
 *
 * 把 Lua 侧的 mod.controls.* 调用转成内核 button_manager 的注册/查询接口。
 * 图标 PNG 由加载器自己解码成 RGBA，再交给内核绘制；内核只负责布局与命中测试。
 */

#include "controls.hpp"
#include "api/api_internal.hpp"
#include "logger.hpp"
#include "patchlib/method.h"
#include "patchlib/type.h"
#include "tefkernel/terraria/wrapper/button_manager.h"

#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "image_decode.hpp"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace lualoader::controls {
namespace {

/// 按钮作用域的加载器标识；内核用 (loader_id, mod_id) 区分不同 Mod。
constexpr const char *loader_id = "lzup333.lualoader";

/// 内核是否导出了完整的 button_manager API（定义见下，回调派发要先用到）。
bool linked();

/// 当前 Mod 的按钮作用域。
terraria_button_scope_t scope_of(lua_mod_handle_t *h) {
    return {loader_id, h->mod_id.c_str()};
}

/// 从闭包 upvalue 取回 Mod 句柄（register_api 时绑定）。
lua_mod_handle_t *owner(lua_State *L) {
    return static_cast<lua_mod_handle_t *>(lua_touserdata(L, lua_upvalueindex(1)));
}

/// 一个已注册按钮的回调记录。
///
/// Android 内核只维护按住/按下/松开状态，不派发回调，所以 on_press/on_release
/// 由加载器在 Main.Update 之后每帧轮询内核并调用（与 PC 端语义一致）。
struct ControlCallback {
    lua_mod_handle_t *handle{nullptr};
    lua_State *L{nullptr};
    std::string mod_id;
    std::string id;
    int on_press_ref{LUA_NOREF};
    int on_release_ref{LUA_NOREF};
};

std::vector<std::unique_ptr<ControlCallback>> g_callbacks;
patch_hook_id_t g_tick_hook = PATCH_HOOK_INVALID_ID;

ControlCallback *find_callback(lua_mod_handle_t *h, const char *id) {
    if (!h || !id) return nullptr;
    for (auto &entry : g_callbacks) {
        if (entry->handle == h && entry->id == id) return entry.get();
    }
    return nullptr;
}

void release_callback(ControlCallback *cb) {
    if (!cb) return;
    if (cb->L) {
        if (cb->on_press_ref != LUA_NOREF)
            luaL_unref(cb->L, LUA_REGISTRYINDEX, cb->on_press_ref);
        if (cb->on_release_ref != LUA_NOREF)
            luaL_unref(cb->L, LUA_REGISTRYINDEX, cb->on_release_ref);
    }
    cb->on_press_ref = LUA_NOREF;
    cb->on_release_ref = LUA_NOREF;
}

void drop_callbacks_of(lua_mod_handle_t *h) {
    for (auto it = g_callbacks.begin(); it != g_callbacks.end();) {
        if ((*it)->handle == h) {
            release_callback(it->get());
            it = g_callbacks.erase(it);
        } else {
            ++it;
        }
    }
}

/// 调用注册表里的 Lua 回调；参数是按钮 id（与 PC 端一致）。
void invoke_callback(ControlCallback *cb, int ref) {
    if (!cb || !cb->L || ref == LUA_NOREF) return;
    if (!cb->handle || cb->handle->L != cb->L) return; // Mod 已卸载
    lua_State *L = cb->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_pushlstring(L, cb->id.data(), cb->id.size());
    if (lua_pcall(L, 1, 0, 0) != LUA_OK) {
        const char *err = lua_tostring(L, -1);
        LOG_ERROR("[controls] {} callback failed: {}", cb->id, err ? err : "?");
        lua_pop(L, 1);
    }
}

/// Main.Update 后置：轮询内核状态并派发 on_press / on_release。
void tick_postfix(patch_handle_t instance, void **arguments, void *result,
                  const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    if (!linked() || g_callbacks.empty()) return;
    // 回调里可能自己注销按钮，所以每次都用指针确认当前项还在
    for (size_t i = 0; i < g_callbacks.size();) {
        ControlCallback *cb = g_callbacks[i].get();
        if (cb->handle && cb->handle->L == cb->L) {
            terraria_button_scope_t scope{loader_id, cb->mod_id.c_str()};
            if (cb->on_press_ref != LUA_NOREF &&
                terraria_button_manager_pressed(&scope, cb->id.c_str())) {
                invoke_callback(cb, cb->on_press_ref);
            }
            if (cb->on_release_ref != LUA_NOREF &&
                       terraria_button_manager_released(&scope,
                                                        cb->id.c_str())) {
                invoke_callback(cb, cb->on_release_ref);
            }
        }
        if (i < g_callbacks.size() && g_callbacks[i].get() == cb) ++i;
    }
}

/// 内核是否导出了完整的 button_manager API。
bool linked() {
    return terraria_button_manager_available && terraria_button_manager_error &&
           terraria_button_manager_configure_storage && terraria_button_manager_install &&
           terraria_button_manager_register && terraria_button_manager_unregister_owner &&
           terraria_button_manager_pressed && terraria_button_manager_released;
}

/// 内核返回的错误描述；未链接时给固定文案。
const char *error() {
    return linked() ? terraria_button_manager_error() : "kernel button_manager unavailable";
}

/// 解析按键图标路径。
///
/// 新约定：图标统一放 `<mod>/Image/` 下（与物品/弹幕贴图同一套查找顺序）；
/// 老 Mod 原来放的位置仍然兼容（Mod 根目录、`Resources/Image`、`lib/Image` 等）。
/// 无论命中哪一个，都会 canonical 化并确认最终文件仍在 Mod 目录内，防止
/// 绝对路径或符号链接读到 Mod 目录之外。失败时通过 error 返回可直接展示的原因。
static bool resolve_icon_path(const lua_mod_handle_t *h, const std::string &icon,
                              std::filesystem::path &path, const char **error) {
    const std::filesystem::path relative(icon);
    if (relative.is_absolute()) {
        *error = "control icon must be relative to the mod directory";
        return false;
    }
    for (const auto &part : relative) {
        if (part == "..") {
            *error = "control icon path escapes mod directory";
            return false;
        }
    }

    // 统一走贴图解析：<Image>/ 优先，其次旧位置。
    const std::string resolved =
        lua_api::resolve_item_image(h->private_dir, h->mod_dir, icon);
    std::error_code ec;
    if (resolved.empty() || !std::filesystem::is_regular_file(resolved, ec)) {
        *error = "control icon not found (put it under Image/)";
        return false;
    }
    path = std::filesystem::canonical(resolved, ec);
    if (ec) {
        *error = "control icon file unavailable";
        return false;
    }

    const auto inside = [](const std::filesystem::path &root,
                           const std::filesystem::path &candidate) {
        if (root.empty()) return false;
        const auto child = candidate.lexically_relative(root);
        return !child.empty() && *child.begin() != "..";
    };
    std::error_code root_ec;
    if (!h->private_dir.empty()) {
        const auto root = std::filesystem::canonical(h->private_dir, root_ec);
        if (!root_ec && inside(root, path)) return true;
    }
    if (!h->mod_dir.empty()) {
        const auto root = std::filesystem::canonical(h->mod_dir, root_ec);
        if (!root_ec && inside(root, path)) return true;
    }
    *error = "control icon path escapes mod directory";
    return false;
}

/// 在 load() 中注册一个跨平台操作。
///
/// icon 是 PNG 相对路径：优先在 `<mod>/Image/` 下查找（新约定），
/// 找不到时自动回退到旧位置（Mod 根目录 / Resources/Image 等），
/// 并且始终做 canonical + 越界检查。
int add(lua_State *L) {
    lua_api::require_content_registration(L);
    if (!linked() || !terraria_button_manager_available())
        return luaL_error(L, "native touch bindings unavailable: %s", error());

    luaL_checktype(L, 1, LUA_TTABLE);

    // id：1-64 个 ASCII 字母/数字/_/-/.，作为内核侧的唯一键。
    lua_getfield(L, 1, "id");
    std::string id = luaL_checkstring(L, -1);
    lua_pop(L, 1);
    if (id.empty() || id.size() > 64 ||
        id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") != std::string::npos)
        return luaL_error(L, "control id must be 1-64 ASCII letters, digits, _, - or .");

    // name：1-128 字节（UTF-8 直接按字节限制）。
    lua_getfield(L, 1, "name");
    std::string name;
    const bool valid_name = lua_api::read_ui_label(L, -1, name, 128);
    lua_pop(L, 1);
    if (!valid_name)
        return luaL_error(L, "control name must be 1-128 UTF-8 bytes or a language table with en");

    // icon：可选，相对路径，长度 <= 512，不允许内嵌 NUL。
    lua_getfield(L, 1, "icon");
    std::string icon_path;
    if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TSTRING);
        size_t length = 0;
        const char *path = lua_tolstring(L, -1, &length);
        if (length > 512 || std::memchr(path, 0, length))
            return luaL_error(L, "control icon path must be at most 512 bytes without NUL");
        icon_path.assign(path, length);
    }
    lua_pop(L, 1);

    // show_label：可选布尔，默认 true。
    lua_getfield(L, 1, "show_label");
    bool show_label = true;
    if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TBOOLEAN);
        show_label = lua_toboolean(L, -1);
    }
    lua_pop(L, 1);

    auto *h = owner(L);

    // 解码图标：`<mod>/Image/` 优先，旧位置自动回退，最终仍在 Mod 目录内。
    std::vector<unsigned char> pixels;
    terraria_button_image_t image{};
    if (!icon_path.empty()) {
        std::filesystem::path path;
        const char *icon_error = "control icon file unavailable";
        if (!resolve_icon_path(h, icon_path, path, &icon_error))
            return luaL_error(L, "%s", icon_error);

        if (!image::decode_png_file(path.string(), pixels, image.width, image.height))
            return luaL_error(L, "control icon PNG decode failed");
        if (image.width < 1 || image.height < 1 || image.width > 2048 || image.height > 2048)
            return luaL_error(L, "control icon dimensions must be 1-2048");
        LOG_INFO("[controls] {} icon -> {}", id, path.string());
        image.rgba = pixels.data();
        image.size = pixels.size();
    }

    // on_press / on_release：可选回调；Android 由加载器每帧轮询后派发。
    lua_getfield(L, 1, "on_press");
    lua_getfield(L, 1, "on_release");
    const bool has_press = lua_isfunction(L, -2);
    const bool has_release = lua_isfunction(L, -1);
    if ((!has_press && !lua_isnil(L, -2)) || (!has_release && !lua_isnil(L, -1)) ||
        (!has_press && !has_release))
        return luaL_error(L, "control requires an on_press or on_release function");

    const int on_release_ref = lua_isnil(L, -1) ? (lua_pop(L, 1), LUA_NOREF)
                                                      : luaL_ref(L, LUA_REGISTRYINDEX);
    const int on_press_ref = lua_isnil(L, -1) ? (lua_pop(L, 1), LUA_NOREF)
                                                      : luaL_ref(L, LUA_REGISTRYINDEX);

    // 注册到内核；pixels 在调用期间保持存活。
    terraria_button_desc_t desc{scope_of(h), id.c_str(), name.c_str(), icon_path.empty() ? nullptr : &image,
                                show_label};
    if (!terraria_button_manager_register(&desc)) {
        if (on_press_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, on_press_ref);
        if (on_release_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, on_release_ref);
        return luaL_error(L, "control registration failed: %s", error());
    }

    ControlCallback *callback = find_callback(h, id.c_str());
    if (callback) {
        release_callback(callback);
    } else {
        g_callbacks.push_back(std::make_unique<ControlCallback>());
        callback = g_callbacks.back().get();
    }
    callback->handle = h;
    callback->L = L;
    callback->mod_id = h ? h->mod_id : "";
    callback->id = id;
    callback->on_press_ref = on_press_ref;
    callback->on_release_ref = on_release_ref;

    lua_pushboolean(L, true);
    return 1;
}

} // namespace

void configure_storage(const std::string &directory) {
    if (linked())
        terraria_button_manager_configure_storage(directory.c_str());
}

void install() {
    if (!linked()) {
        LOG_ERROR("[button-interface] kernel button_manager exports missing; install the modified PE kernel");
        return;
    }
    terraria_button_manager_install();
    if (!terraria_button_manager_available()) {
        LOG_ERROR("[button-interface] kernel initialization failed: {}", error());
        return;
    }
    LOG_INFO("[button-interface] ready: native PE buttons and caller-decoded RGBA icons");

    // 每帧在 Main.Update 之后轮询按钮状态，把 on_press / on_release 派发给 Lua。
    const patch_handle_t main_type = patchlib_type_get_type("Terraria", "Main");
    patch_handle_t update = main_type
                                ? patchlib_type_get_method_by_param_count(main_type, "Update", 1)
                                : nullptr;
    if (update)
        g_tick_hook = patchlib_install_prepost_hook(update, nullptr, tick_postfix);
    if (g_tick_hook == PATCH_HOOK_INVALID_ID)
        LOG_WARN("[button-interface] Main.Update hook unavailable; on_press/on_release disabled");
}

void shutdown() {
    // 内核自己管理 hook；这里只拆掉加载器为派发回调装的 Main.Update 钩子。
    if (g_tick_hook != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(g_tick_hook);
        g_tick_hook = PATCH_HOOK_INVALID_ID;
    }
    for (auto &entry : g_callbacks) release_callback(entry.get());
    g_callbacks.clear();
}

void append_image_owners(std::vector<std::string> &) {
    // 图标已在注册时解码并复制给内核，这里没有额外需要跟踪的 owner。
}

void unregister_owner(lua_mod_handle_t *h) {
    if (h && linked()) {
        auto scope = scope_of(h);
        terraria_button_manager_unregister_owner(&scope);
    }
    drop_callbacks_of(h);
}

void register_api(lua_State *L, lua_mod_handle_t *h) {
    // 每个函数都用同一个 lightuserdata 作为 upvalue，回调里即可取回 Mod 句柄。
    lua_newtable(L);
    lua_pushlightuserdata(L, h);
    lua_pushcclosure(L, add, 1);
    lua_setfield(L, -2, "register");
    lua_setfield(L, -2, "controls");
}

} // namespace lualoader::controls

#endif
