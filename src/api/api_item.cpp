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
    int equip_effect_ref = LUA_NOREF;
    int armor_effect_ref = LUA_NOREF;
    std::string texture_path;
    std::vector<unsigned char> tex_pixels;
    int tex_w, tex_h;
    bool tex_tried;
    int prefix_class; // 0=不可重铸；见 mod.item.register 的 prefixes
    std::map<int, std::pair<std::string, std::string>> lang;
    BoundSoundPtr use_wav;
    patch_handle_t use_sound; // SoundID.ItemN 的 LegacySoundStyle 对象
    std::string deferred_shoot_name; // 顶层 shoot 写成弹幕名时，SetDefaults 阶段解析
    patch_handle_t f_shoot;          // Item.shoot 字段（延迟解析用）
    std::string deferred_create_tile_name;
    patch_handle_t f_create_tile;
    std::string equip_slot;   // back / front / neck / ...
    std::string equip_texture_path;
    std::vector<unsigned char> equip_pixels;
    int equip_w, equip_h;
    int equip_slot_index;
    bool equip_tex_tried;
    bool equip_tex_done;
    patch_handle_t equip_asset;   // 持有到内核真正写入 TextureAssets.Acc*
    void *equip_asset_root;       // Android GC 根，防止挂起期间 Asset 被回收
    patch_handle_t f_equip_slot;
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
static std::map<int, std::string> g_lua_lang_cache;
static bool g_lua_item_hooks_registered = false;

/// 内核回调里拿到的 handle 实际就是 LuaItemEntry*（注册时直接转型）。
static LuaItemEntry *item_from_handle(terraria_item_handle_t *h) {
    return reinterpret_cast<LuaItemEntry *>(h);
}

/// 按字段类型写值：Android 走字段真实指针，桌面走 patchlib set_value。
void item_field_write(const patch_handle_t field, const patch_handle_t inst, const patch_type_t type,
                      const void *value) {
    const size_t size = patch_scalar_size(type);
#if defined(__ANDROID__)
    void *ptr = patchlib_field_get_pointer(field, inst);
    if (ptr)
        std::memcpy(ptr, value, size);
#else
    patchlib_field_set_value(field, inst, const_cast<void *>(value));
#endif
}

/// Item.SetDefaults 回调：把注册时记录的默认字段和可选 Lua 回调写回新实例。
static void lua_item_ensure_equip_texture(LuaItemEntry *e) {
    if (!e || e->equip_tex_done || e->equip_slot_index < 0 ||
        e->equip_texture_path.empty())
        return;
    if (!e->equip_tex_tried) {
        e->equip_tex_tried = true;
        if (!image::decode_png_file(e->equip_texture_path, e->equip_pixels,
                                    e->equip_w, e->equip_h))
            LOG_WARN("[mod.item] {}: 外观贴图解码失败 {}", e->name, e->equip_texture_path);
    }
    if (e->equip_pixels.empty() || e->equip_w <= 0 || e->equip_h <= 0)
        return;

    const bool wing = e->equip_slot == "wing";
    const int frames = wing ? e->wing_frames : 1;
    if (frames < 1 || frames > 4 || e->equip_h % frames != 0) {
        LOG_WARN("[mod.item] {}: 翅膀帧数须为 1–4，且贴图高度须能整除帧数", e->name);
        e->equip_pixels.clear();
        return;
    }
    const size_t w = static_cast<size_t>(e->equip_w);
    const size_t frame_height = static_cast<size_t>(e->equip_h / frames);
    // 原版通用翅膀绘制固定四格：循环拷贝输入帧，仍走原版着色和染料。
    const size_t h = frame_height * (wing ? 4 : 1);
    const size_t sz = w * h * 4;
    auto *buf = static_cast<unsigned char *>(malloc(sz));
    if (!buf) return;
    for (size_t y = 0; y < h; ++y) {
        const size_t src = (y / frame_height % frames) * frame_height + y % frame_height;
#if defined(__ANDROID__)
        const size_t dst = h - 1 - y;
#else
        const size_t dst = y;
#endif
        std::memcpy(buf + dst * w * 4, e->equip_pixels.data() + src * w * 4, w * 4);
    }
    premultiply_alpha(buf, sz);
    patch_handle_t tex = terraria_texture2d_create(
            e->equip_w, static_cast<int>(h), TEXTURE_FORMAT_RGBA32, buf, sz);
    free(buf);
    if (!patchlib_is_valid(tex)) return;

    patch_handle_t tex_type = terraria_texture2d_get_class();
    patch_handle_t asset = terraria_asset_create(tex_type, tex);
    if (patchlib_is_valid(tex_type)) patchlib_free(tex_type);
    if (patchlib_is_valid(tex)) patchlib_free(tex);
    if (!patchlib_is_valid(asset)) return;

    /* Android 上 patch_handle_t 只是裸对象指针；内核会先把 Asset 挂起，
     * 等 init_texture2d 后才写进数组。这段空窗期里没有任何托管引用，
     * GC 可能把 Asset（连同里面的 Texture2D）回收掉，写进数组后就是
     * 悬空指针，表现正是“贴图看不见”。这里必须先建 GC 强引用。 */
#if defined(__ANDROID__)
    void *asset_root = patchlib_object_root(asset);
    if (!asset_root) {
        patchlib_free(asset);
        return;
    }
#else
    void *asset_root = nullptr;
#endif

    if (terraria_item_manager_set_accessory_texture &&
        terraria_item_manager_set_accessory_texture(
                e->equip_slot.c_str(), e->equip_slot_index, asset)) {
        e->equip_tex_done = true;
        e->equip_asset = asset;
        e->equip_asset_root = asset_root;
    } else {
#if defined(__ANDROID__)
        patchlib_object_unroot(asset_root);
#endif
        patchlib_free(asset);
    }
}

static void lua_item_set_defaults(terraria_item_handle_t *current, const patch_handle_t inst) {
    LuaItemEntry *e = item_from_handle(current);
    if (!e || !inst)
        return;
    for (const auto &d : e->defaults)
        if (patchlib_is_valid(d.field))
            item_field_write(d.field, inst, d.type, &d.value);
    if (!e->deferred_shoot_name.empty()) {
        if (!patchlib_is_valid(e->f_shoot)) {
            patch_handle_t cls = patchlib_type_get_type("Terraria", "Item");
            if (patchlib_is_valid(cls)) {
                e->f_shoot = patchlib_type_get_field(cls, "shoot");
                patchlib_free(cls);
            }
        }
        if (patchlib_is_valid(e->f_shoot)) {
            const int id = resolve_content_id(TERRARIA_CONTENT_PROJECTILE, e->deferred_shoot_name);
            const int value = id >= 0 ? id : 0;
            item_field_write(e->f_shoot, inst, PATCH_INT32, &value);
        }
    }
    if (!e->deferred_create_tile_name.empty()) {
        if (!patchlib_is_valid(e->f_create_tile)) {
            patch_handle_t cls = patchlib_type_get_type("Terraria", "Item");
            if (patchlib_is_valid(cls)) {
                e->f_create_tile = patchlib_type_get_field(cls, "createTile");
                patchlib_free(cls);
            }
        }
        if (patchlib_is_valid(e->f_create_tile)) {
            const int id = resolve_content_id(TERRARIA_CONTENT_TILE, e->deferred_create_tile_name);
            const int value = id >= 0 ? id : -1;
            item_field_write(e->f_create_tile, inst, PATCH_INT32, &value);
        }
    }

    /* 贴图成功提交后即可写槽位：读档可早于贴图队列落地，旧实例不会重跑 SetDefaults。 */
    if (e->equip_slot_index >= 0) {
        lua_item_ensure_equip_texture(e);
        if (e->equip_tex_done && patchlib_is_valid(e->f_equip_slot)) {
            const int idx = e->equip_slot_index;
            const auto type = patchlib_field_get_type(e->f_equip_slot);
            item_field_write(e->f_equip_slot, inst, type, &idx);
        }
    }

    /* use_sound：每次 SetDefaults 都重新写，避免原版/其它 Mod 把它覆盖掉。
     * UseSound 是 LegacySoundStyle 引用字段，直接放 SoundID.ItemN 的对象。 */
    if (e->use_wav || patchlib_is_valid(e->use_sound)) {
        static patch_handle_t f_use_sound = PATCH_NULL;
        static patch_handle_t item_cls = PATCH_NULL;
        if (!patchlib_is_valid(f_use_sound)) {
            item_cls = patchlib_type_get_type("Terraria", "Item");
            if (patchlib_is_valid(item_cls)) {
                f_use_sound = patchlib_type_get_field(item_cls, "UseSound");
                /* 桌面端 field 依附 class，class 必须常驻（不 free） */
            }
        }
        if (patchlib_is_valid(f_use_sound))
            patchlib_field_set_value(f_use_sound, inst, &e->use_sound);
    }
}

/// Item.UseItem 回调：调用 Lua 的 mod.item.use(player, item)。
static void lua_item_use(terraria_item_handle_t *current, patch_handle_t player, patch_handle_t item) {
    LuaItemEntry *e = item_from_handle(current);
    if (!e)
        return;
    if (e->use_wav) {
        static const auto player_type = patchlib_type_get_type("Terraria", "Player");
        static const auto position = resolve_bound_sound_field(player_type);
        play_entity_sound(e->use_wav, player, position);
    }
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

/// PNG 是直通 alpha（straight alpha），而 Terraria 的混合状态按
/// **预乘 alpha**（premultiplied，BlendState.AlphaBlend: SrcBlend=One）
/// 处理。不预乘的话，半透明像素（光效/描边/阴影）会被画成不透明的
/// 亮色。上传前把 RGB 乘以 alpha，与原版内容管线一致。
void premultiply_alpha(unsigned char *buf, const size_t sz) {
    for (size_t i = 0; i + 3 < sz; i += 4) {
        const unsigned a = buf[i + 3];
        if (a < 255) {
            buf[i] = static_cast<unsigned char>((buf[i] * a + 127) / 255);
            buf[i + 1] = static_cast<unsigned char>((buf[i + 1] * a + 127) / 255);
            buf[i + 2] = static_cast<unsigned char>((buf[i + 2] * a + 127) / 255);
        }
    }
}

/// 懒加载并创建 Item 的 Texture2D。只有第一次调用会解码 PNG。
/// 返回的句柄由内核对纹理/Asset 管理，创建完即可释放本地临时句柄。
static patch_handle_t lua_item_get_texture(terraria_item_handle_t *current) {
    LuaItemEntry *e = item_from_handle(current);
    if (!e)
        return PATCH_NULL;
    lua_item_ensure_equip_texture(e);
    if (!e->tex_tried) {
        e->tex_tried = true;
        if (!e->texture_path.empty() && !image::decode_png_file(e->texture_path, e->tex_pixels, e->tex_w, e->tex_h))
            LOG_WARN("[mod.item] 贴图解码失败: {}", e->texture_path);
    }
    if (e->tex_pixels.empty() || e->tex_w <= 0 || e->tex_h <= 0)
        return PATCH_NULL;

    const size_t w = static_cast<size_t>(e->tex_w), h = static_cast<size_t>(e->tex_h);
    const size_t sz = w * h * 4;
    auto *buf = static_cast<unsigned char *>(malloc(sz));
    if (!buf)
        return PATCH_NULL;
#if defined(__ANDROID__)
    // Android 纹理坐标系需 Y 轴翻转
    for (size_t y = 0; y < h; ++y)
        std::memcpy(buf + y * w * 4, e->tex_pixels.data() + (h - 1 - y) * w * 4, w * 4);
#else
    std::memcpy(buf, e->tex_pixels.data(), sz);
#endif
    premultiply_alpha(buf, sz);
    const patch_handle_t tex = terraria_texture2d_create(e->tex_w, e->tex_h, TEXTURE_FORMAT_RGBA32, buf, sz);
    free(buf);
    if (!patchlib_is_valid(tex))
        return PATCH_NULL;

    const patch_handle_t tex_type = terraria_texture2d_get_class();
    const patch_handle_t asset = terraria_asset_create(tex_type, tex);
    if (patchlib_is_valid(tex_type))
        patchlib_free(tex_type);
    if (patchlib_is_valid(tex))
        patchlib_free(tex);
    return asset;
}

static std::string json_escape(const std::string &s) {
    std::string o;
    o.reserve(s.size() + 2);
    for (const unsigned char c : s) {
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
            } else
                o += static_cast<char>(c);
        }
    }
    return o;
}

/// 重建每种语言的 JSON 缓存：{ "item_name_<loader>_<mod>": { "<name>": "..." }, ... }
/// 预生成后在回调里只读，避免在非 Lua 线程上调用 Lua。
/// 语言表/配方表变化时重建 Lua 物品的本地化 JSON 缓存。
static void rebuild_language_cache() {
    g_lua_lang_cache.clear();
    typedef std::vector<std::pair<std::string, std::string>> EntryList;
    for (int c = 1; c <= 12; ++c) {
        std::map<std::string, EntryList> names, tips;
        for (LuaItemEntry *e : g_lua_items) {
            const auto it = e->lang.find(c);
            if (it == e->lang.end())
                continue;
            const std::string mod = e->owner ? e->owner->mod_id : std::string("?");
            if (!it->second.first.empty())
                names[mod].emplace_back(e->name, it->second.first);
            if (!it->second.second.empty())
                tips[mod].emplace_back(e->name, it->second.second);
        }
        std::string json = "{";
        bool first = true;
        const auto emit = [&](const char *prefix, const std::map<std::string, EntryList> &m) {
            for (const auto &kv : m) {
                if (!first)
                    json += ",";
                first = false;
                json += "\"";
                json += prefix;
                json += "_";
                json += LUALOADER_PKG_ID;
                json += "_";
                json += json_escape(kv.first);
                json += "\":{";
                bool f2 = true;
                for (const auto &p : kv.second) {
                    if (!f2)
                        json += ",";
                    f2 = false;
                    json += "\"";
                    json += json_escape(p.first);
                    json += "\":\"";
                    json += json_escape(p.second);
                    json += "\"";
                }
                json += "}";
            }
        };
        emit("item_name", names);
        emit("item_tooltip", tips);
        json += "}";
        g_lua_lang_cache[c] = std::move(json);
    }
}

/// 内核语言回调：返回当前 culture 对应的本地化 JSON（不存在返回 "{}"）。
static const char *lua_item_language(const language_culture_t culture) {
    const auto it = g_lua_lang_cache.find(static_cast<int>(culture));
    return it == g_lua_lang_cache.end() ? "{}" : it->second.c_str();
}

/// 懒注册内核语言回调（全局只注册一次）。
static void ensure_item_hooks() {
    if (g_lua_item_hooks_registered)
        return;
    g_lua_item_hooks_registered = true;
    terraria_language_manager_register_callback(lua_item_language);
}

/// 注销内核语言回调（加载器关闭时调用）。
void shutdown_item_hooks() {
    if (!g_lua_item_hooks_registered)
        return;
    if (terraria_language_manager_unregister_callback)
        terraria_language_manager_unregister_callback(lua_item_language);
    g_lua_item_hooks_registered = false;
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
    e->f_shoot = PATCH_NULL;
    e->f_create_tile = PATCH_NULL;
    e->can_use_ref = LUA_NOREF;
    e->use_ref = LUA_NOREF;
    e->use_sound = PATCH_NULL;
    e->tex_w = e->tex_h = 0;
    e->tex_tried = false;
    e->equip_w = e->equip_h = 0;
    e->equip_slot_index = -1;
    e->equip_tex_tried = false;
    e->equip_tex_done = false;
    e->equip_asset = PATCH_NULL;
    e->equip_asset_root = nullptr;
    e->f_equip_slot = PATCH_NULL;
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
            e->use_sound = resolve_vanilla_sound(name.c_str());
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
        "create_tile",
    };
    static const char *const metadata_without_shoot[] = {
        "name", "texture", "tooltip", "sacrifice", "prefixes", "can_use",
        "language", "equip", "animation", "use_sound", "use", "on_use",
        "create_tile",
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
    e->item.item_ops.set_defaults = lua_item_set_defaults;
    e->item.item_ops.can_use = (e->can_use_ref != LUA_NOREF) ? lua_item_can_use : nullptr;
    e->item.item_ops.use = (e->use_wav || e->use_ref != LUA_NOREF) ? lua_item_use : nullptr;
    e->item.item_ops.get_texture = lua_item_get_texture;

    if (e->equip_slot_index >= 0) {
        static patch_handle_t s_item_cls = PATCH_NULL;
        if (!patchlib_is_valid(s_item_cls))
            s_item_cls = patchlib_type_get_type("Terraria", "Item");
        if (patchlib_is_valid(s_item_cls)) {
            std::string field_name = e->equip_slot + "Slot";
            e->f_equip_slot = patchlib_type_get_field(s_item_cls, field_name.c_str());
        }
        if (!patchlib_is_valid(e->f_equip_slot))
            LOG_WARN("[mod.item] {}: 找不到 Item.{}Slot", item_name, e->equip_slot);
    }

    if (!terraria_item_manager_register_item(&e->item)) {
        LOG_ERROR("[mod.item] {}: 注册失败", item_name);
        if (e->can_use_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->can_use_ref);
        if (e->use_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->use_ref);
        unref_default_values(L, e->defaults);
        if (patchlib_is_valid(e->f_shoot)) patchlib_free(e->f_shoot);
        if (patchlib_is_valid(e->f_create_tile)) patchlib_free(e->f_create_tile);
        if (patchlib_is_valid(e->f_equip_slot)) patchlib_free(e->f_equip_slot);
        if (patchlib_is_valid(e->use_sound))
            patchlib_free(e->use_sound);
        delete e;
        lua_pushnil(L);
        return 1;
    }

    // 声明可重铸类别（不声明 = 不可重铸）
    if (e->prefix_class > 0)
        terraria_item_manager_set_prefix_class(&e->item, e->prefix_class);

    e->registered = true;
    g_lua_items.push_back(e);
    ensure_item_hooks();
    rebuild_language_cache();
    LOG_INFO("[mod.item] 已注册 {} (use={}, can_use={})", item_name,
             e->use_ref != LUA_NOREF, e->can_use_ref != LUA_NOREF);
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

static const luaL_Reg mod_item_functions[] = {
    {"register", l_item_register},
    {"equip_effect", l_item_equip_effect},
    {"armor_effect", l_item_armor_effect},
    {nullptr, nullptr},
};

/// 注销某个 Mod 注册的所有物品：内核注销 → 释放 Lua 引用/托管句柄 → 删条目。
/// 倒序遍历，erase 不影响后续下标。
void unregister_items(lua_mod_handle_t *handle) {
    if (!handle)
        return;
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
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->equip_effect_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->armor_effect_ref);
            unref_default_values(handle->L, e->defaults);
            if (patchlib_is_valid(e->f_shoot)) patchlib_free(e->f_shoot);
            if (patchlib_is_valid(e->f_create_tile)) patchlib_free(e->f_create_tile);
        }
        if (patchlib_is_valid(e->equip_asset)) {
            if (terraria_item_manager_cancel_accessory_texture)
                terraria_item_manager_cancel_accessory_texture(e->equip_asset);
#if defined(__ANDROID__)
            if (e->equip_asset_root)
                patchlib_object_unroot(e->equip_asset_root);
#endif
            patchlib_free(e->equip_asset);
        }
        if (patchlib_is_valid(e->f_equip_slot)) patchlib_free(e->f_equip_slot);
        if (patchlib_is_valid(e->use_sound))
            patchlib_free(e->use_sound);
        delete e;
        g_lua_items.erase(g_lua_items.begin() + static_cast<long>(i));
    }
    rebuild_language_cache();
}

/// 把 mod.item 相关函数注册到当前 table。
void add_item(lua_State *L) {
    luaL_setfuncs(L, mod_item_functions, 0);
}

} // namespace lualoader::lua_api
