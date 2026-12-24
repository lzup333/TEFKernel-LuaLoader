#include "api_internal.hpp"
#include <algorithm>
#include <cmath>

namespace lualoader::lua_api {

// ========================================================================
// mod.npc：Lua 侧注册自定义 NPC
//
//   mod.npc.register{
//     name     = "my_slime",
//     texture  = "slime.png",
//     frames   = 1,
//     width=32, height=32, lifeMax=100, damage=10,
//     language = { en = { name = "My Slime", bestiary = "..." }, zh = { ... } },
//     ai       = function(npc) end,
//   } -> true | nil
//
//   mod.npc.spawn("my_slime", x, y)
// ========================================================================

struct LuaNpcLoot {
    int item_id = 0;
    std::string item_name;
    int min_stack = 1;
    int max_stack = 1;
    int chance_num = 1;
    int chance_den = 1;
};

struct LuaNpcEntry {
    terraria_npc_handle_t npc; // 必须是首成员
    lua_mod_handle_t *owner;
    lua_State *L;
    std::string name;
    std::vector<LuaItemFieldValue> defaults;
    int ai_ref;
    int on_death_ref;
    int can_spawn_ref;
    int can_move_in_ref = LUA_NOREF;
    int on_interact_ref = LUA_NOREF;
    bool town = false;
    terraria_npc_extra_config_t extra{};
    std::string catch_item_ref, shimmer_npc_ref, shimmer_item_ref;
    std::string banner_item_ref, rescue_npc_ref;
    std::vector<std::string> bestiary_tags;
    std::vector<const char *> bestiary_tag_ptrs;
    std::vector<terraria_npc_drop_info_t> bestiary_drops;
    std::vector<std::string> dialogue;
    std::vector<const char *> dialogue_lines;
    std::vector<terraria_npc_shop_offer_t> shop;
    bool has_attack = false;
    terraria_npc_town_attack_t attack{};
    std::vector<LuaNpcLoot> loot;
    std::map<int, std::string> housing_lines, rescue_lines;
    std::string outline_path;
    std::vector<unsigned char> outline_pixels;
    int outline_width = 0, outline_height = 0;
    bool outline_tried = false;
    std::map<int, std::pair<std::string, std::string>> lang; // culture -> {name, bestiary}
    patch_handle_t f_pos;
    patch_handle_t f_width;
    patch_handle_t f_height;
    std::string texture_path;
    std::vector<unsigned char> tex_pixels;
    int tex_w, tex_h;
    bool tex_tried;
    struct NamePool {
        std::vector<std::string> names;
        std::vector<const char *> pointers;
    };
    std::map<int, NamePool> town_names;
    std::vector<terraria_npc_name_pool_t> town_name_pools;
    std::string shimmer_texture_path;
    std::vector<unsigned char> shimmer_pixels;
    int shimmer_width = 0, shimmer_height = 0;
    bool shimmer_tried = false;
    std::string town_head_path;
    std::vector<unsigned char> town_head_pixels;
    int town_head_w = 0, town_head_h = 0;
    bool town_head_tried = false;
    std::string boss_head_path;
    std::vector<unsigned char> boss_head_pixels;
    int boss_head_w, boss_head_h;
    bool boss_head_tried;
    BoundSoundPtr hit_wav;
    BoundSoundPtr death_wav;
    patch_handle_t hit_sound;
    patch_handle_t death_sound;
    bool registered;
};

static std::vector<LuaNpcEntry *> g_lua_npcs;
static std::map<int, std::string> g_lua_npc_lang;
static bool g_npc_lang_hooked = false;
static patch_hook_id_t npc_interact_hook = PATCH_HOOK_INVALID_ID;
static patch_handle_t npc_main_npcs_field = PATCH_NULL;
static patch_handle_t npc_type_field_interact = PATCH_NULL;
static patch_handle_t npc_player_set_talk_method = PATCH_NULL;
static thread_local bool closing_custom_chat = false;

/// 内核回调里的 handle 实际就是 LuaNpcEntry*。
static LuaNpcEntry *npc_from_handle(terraria_npc_handle_t *h) {
    return reinterpret_cast<LuaNpcEntry *>(h);
}

static patch_hook_id_t npc_strike_hook = PATCH_HOOK_INVALID_ID;
static patch_hook_id_t npc_death_hook = PATCH_HOOK_INVALID_ID;
static patch_handle_t npc_sound_type_field = PATCH_NULL;
static patch_handle_t npc_sound_life_field = PATCH_NULL;
static patch_handle_t npc_sound_active_field = PATCH_NULL;
static patch_handle_t npc_sound_class = PATCH_NULL;
static std::unordered_map<int, LuaNpcEntry *> npc_sound_entries;

// 按当前游戏类型查询，只处理本加载器登记了 WAV 的 NPC。
static LuaNpcEntry *npc_sound_entry(patch_handle_t instance) {
    if (!instance)
        return nullptr;
    int type = -1;
    patchlib_field_get_value(npc_sound_type_field, instance, &type);
    const auto found = npc_sound_entries.find(type);
    return found == npc_sound_entries.end() ? nullptr : found->second;
}

static void npc_strike_sound(patch_handle_t instance, void **, void *result,
                             const patch_method_signature_t *) {
    if (!result || *static_cast<const int *>(result) <= 0)
        return;
    auto *entry = npc_sound_entry(instance);
    if (entry)
        play_entity_sound(entry->hit_wav, instance, entry->f_pos);
}

static bool npc_death_sound(patch_handle_t instance, void **, const patch_method_signature_t *, void *) {
    auto *entry = npc_sound_entry(instance);
    if (entry && entry->death_wav) {
        bool active = false;
        int life = 0;
        patchlib_field_get_value(npc_sound_active_field, instance, &active);
        patchlib_field_get_value(npc_sound_life_field, instance, &life);
        if (active && life <= 0)
            play_entity_sound(entry->death_wav, instance, entry->f_pos);
    }
    return false;
}

static bool ensure_npc_sound_hooks(bool hit, bool death) {
    if (!patchlib_is_valid(npc_sound_class)) {
        npc_sound_class = patchlib_type_get_type("Terraria", "NPC");
        if (!patchlib_is_valid(npc_sound_class))
            return false;
        npc_sound_type_field = patchlib_type_get_field(npc_sound_class, "type");
        npc_sound_life_field = patchlib_type_get_field(npc_sound_class, "life");
        npc_sound_active_field = patchlib_type_get_field(npc_sound_class, "active");
    }
    if (!patchlib_is_valid(npc_sound_type_field))
        return false;

    if (hit && npc_strike_hook == PATCH_HOOK_INVALID_ID) {
        const auto method = patchlib_type_get_method_by_param_count(npc_sound_class, "StrikeNPC_Inner", 6);
        if (patchlib_is_valid(method))
            npc_strike_hook = patchlib_install_prepost_hook(method, nullptr, npc_strike_sound);
        patchlib_free(method);
    }
    if (death && npc_death_hook == PATCH_HOOK_INVALID_ID &&
        patchlib_is_valid(npc_sound_life_field) && patchlib_is_valid(npc_sound_active_field)) {
        const auto method = patchlib_type_get_method_by_param_count(npc_sound_class, "checkDead", 0);
        if (patchlib_is_valid(method))
            npc_death_hook = patchlib_install_prepost_hook(method, npc_death_sound, nullptr);
        patchlib_free(method);
    }
    return (!hit || npc_strike_hook != PATCH_HOOK_INVALID_ID) &&
           (!death || npc_death_hook != PATCH_HOOK_INVALID_ID);
}

static void bind_npc_sounds(terraria_npc_handle_t *npc) {
    npc_sound_entries[npc->runtime_id] = npc_from_handle(npc);
}

static bool has_npc_flavor_text(const LuaNpcEntry *e) {
    if (!e)
        return false;
    for (const auto &kv : e->lang)
        if (!kv.second.second.empty())
            return true;
    return false;
}

static int resolve_item_ref(const std::string &ref, int numeric_id) {
    if (!ref.empty())
        return resolve_content_id(TERRARIA_CONTENT_ITEM, ref);
    return numeric_id;
}

// 在 Populate 前缀（内容表扩容前）解析所有内容引用并写入内核扩展配置。
static void lua_npc_init_static(terraria_npc_handle_t *current) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e)
        return;
    if (e->hit_wav || e->death_wav)
        bind_npc_sounds(current);

    auto resolve_npc = [&](const std::string &ref, int numeric_id) -> int {
        if (!ref.empty())
            return resolve_content_id(TERRARIA_CONTENT_NPC, ref);
        return numeric_id;
    };

    if (!e->catch_item_ref.empty()) {
        const int id = resolve_item_ref(e->catch_item_ref, 0);
        if (id > 0)
            e->extra.catch_item = id;
        else {
            LOG_WARN("[mod.npc] {}: catch_item 引用未找到 {}", e->name, e->catch_item_ref);
            e->extra.catch_item = 0;
        }
    }
    if (!e->shimmer_npc_ref.empty()) {
        const int id = resolve_npc(e->shimmer_npc_ref, -1);
        e->extra.shimmer_to_npc = id >= 0 ? id : -1;
        if (e->extra.shimmer_to_npc < 0)
            LOG_WARN("[mod.npc] {}: shimmer.npc 引用未找到 {}", e->name, e->shimmer_npc_ref);
    }
    if (!e->shimmer_item_ref.empty()) {
        const int id = resolve_item_ref(e->shimmer_item_ref, 0);
        e->extra.shimmer_to_item = id > 0 ? id : -1;
        if (e->extra.shimmer_to_item <= 0)
            LOG_WARN("[mod.npc] {}: shimmer.item 引用未找到 {}", e->name, e->shimmer_item_ref);
    }
    if (!e->banner_item_ref.empty()) {
        const int id = resolve_item_ref(e->banner_item_ref, 0);
        e->extra.banner_item = id > 0 ? id : 0;
        if (!e->extra.banner_item)
            LOG_WARN("[mod.npc] {}: banner.item 引用未找到 {}", e->name, e->banner_item_ref);
    }
    if (!e->rescue_npc_ref.empty()) {
        const int id = resolve_npc(e->rescue_npc_ref, 0);
        e->extra.rescue_to_npc = id > 0 ? id : 0;
        if (!e->extra.rescue_to_npc)
            LOG_WARN("[mod.npc] {}: rescue.npc 引用未找到 {}", e->name, e->rescue_npc_ref);
    }

    e->bestiary_drops.clear();
    for (const auto &l : e->loot) {
        const int item_id = resolve_item_ref(l.item_name, l.item_id);
        if (item_id <= 0)
            continue;
        e->bestiary_drops.push_back({item_id, l.chance_num, l.chance_den,
                                     l.min_stack, l.max_stack});
    }
    e->bestiary_tag_ptrs.clear();
    e->bestiary_tag_ptrs.reserve(e->bestiary_tags.size());
    for (const auto &tag : e->bestiary_tags)
        e->bestiary_tag_ptrs.push_back(tag.c_str());

    e->extra.bestiary_tags = e->bestiary_tag_ptrs.empty() ? nullptr : e->bestiary_tag_ptrs.data();
    e->extra.bestiary_tag_count = e->bestiary_tag_ptrs.size();
    e->extra.bestiary_drops = e->bestiary_drops.empty() ? nullptr : e->bestiary_drops.data();
    e->extra.bestiary_drop_count = e->bestiary_drops.size();
    e->extra.bestiary_flavor_text = has_npc_flavor_text(e);

    if (terraria_npc_manager_configure_extra)
        terraria_npc_manager_configure_extra(&e->npc, &e->extra);
    else
        LOG_ERROR("[mod.npc] 当前内核不支持扩展 NPC 配置 (npc_extra)");
}
// 非城镇自定义交互 NPC 的 SetTalkNPC 回调：触发 Lua on_interact，然后收起空白对话窗。
static void player_set_talk_postfix(patch_handle_t player, void **args, void *result,
                                    const patch_method_signature_t *sig) {
    (void) result; (void) sig;
    if (!player || !args || !args[0] || closing_custom_chat)
        return;
    const int npc_index = *static_cast<int *>(args[0]);
    if (npc_index < 0 || !patchlib_is_valid(npc_main_npcs_field) ||
        !patchlib_is_valid(npc_type_field_interact))
        return;
    patch_handle_t npcs = PATCH_NULL;
    patchlib_field_get_value(npc_main_npcs_field, PATCH_NULL, &npcs);
    if (!patchlib_is_valid(npcs) ||
        static_cast<size_t>(npc_index) >= patchlib_array_length(npcs)) {
        patchlib_free(npcs);
        return;
    }
    patch_handle_t npc = PATCH_NULL;
    patchlib_array_at(npcs, static_cast<size_t>(npc_index), &npc);
    patchlib_free(npcs);
    if (!patchlib_is_valid(npc)) {
        patchlib_free(npc);
        return;
    }
    int type = -1;
    patchlib_field_get_value(npc_type_field_interact, npc, &type);
    for (LuaNpcEntry *e : g_lua_npcs) {
        if (!e || e->npc.runtime_id != type || e->on_interact_ref == LUA_NOREF ||
            !call_ctx_alive(e->L, e->owner))
            continue;
        lua_State *L = e->L;
        {
            lualoader::StateLock state_lock(L);
            lua_rawgeti(L, LUA_REGISTRYINDEX, e->on_interact_ref);
            push_handle(L, npc);
            push_handle(L, player);
            pcall_log(L, 2, 0, "mod.npc.on_interact");
        }
        if (!e->town && patchlib_is_valid(npc_player_set_talk_method)) {
            int none = -1;
            void *close_args[] = {&none};
            closing_custom_chat = true;
            patchlib_method_invoke_args(npc_player_set_talk_method, player, nullptr, close_args);
            closing_custom_chat = false;
        }
        break;
    }
    patchlib_free(npc);
}

static void ensure_npc_interact_hook() {
    if (npc_interact_hook != PATCH_HOOK_INVALID_ID)
        return;
    patch_handle_t main_cls = patchlib_type_get_type("Terraria", "Main");
    patch_handle_t player_cls = patchlib_type_get_type("Terraria", "Player");
    if (patchlib_is_valid(main_cls))
        npc_main_npcs_field = patchlib_type_get_field(main_cls, "npc");
    if (patchlib_is_valid(player_cls)) {
        npc_player_set_talk_method = patchlib_type_get_method_by_param_count(
                player_cls, "SetTalkNPC", 1);
        if (patchlib_is_valid(npc_player_set_talk_method))
            npc_interact_hook = patchlib_install_prepost_hook(
                    npc_player_set_talk_method, nullptr, player_set_talk_postfix);
    }
    patchlib_free(main_cls);
    patchlib_free(player_cls);
    patch_handle_t npc_cls = patchlib_type_get_type("Terraria", "NPC");
    if (patchlib_is_valid(npc_cls)) {
        npc_type_field_interact = patchlib_type_get_field(npc_cls, "type");
        patchlib_free(npc_cls);
    }
}

/// NPC.SetDefaults 回调：写入默认字段，并调用可选的 Lua defaults(npc)。
static void lua_npc_set_defaults(terraria_npc_handle_t *current, patch_handle_t inst) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e || !inst)
        return;
    for (const auto &d : e->defaults)
        if (patchlib_is_valid(d.field))
            item_field_write(d.field, inst, d.type, &d.value);
    if (e->hit_wav || e->death_wav || patchlib_is_valid(e->hit_sound) || patchlib_is_valid(e->death_sound)) {
        static patch_handle_t f_hit = PATCH_NULL;
        static patch_handle_t f_death = PATCH_NULL;
        static bool resolved = false;
        if (!resolved) {
            static const auto cls = patchlib_type_get_type("Terraria", "NPC");
            if (patchlib_is_valid(cls)) {
                f_hit = patchlib_type_get_field(cls, "HitSound");
                f_death = patchlib_type_get_field(cls, "DeathSound");
            }
            resolved = true;
        }
        if ((e->hit_wav || patchlib_is_valid(e->hit_sound)) && patchlib_is_valid(f_hit))
            patchlib_field_set_value(f_hit, inst, &e->hit_sound);
        if ((e->death_wav || patchlib_is_valid(e->death_sound)) && patchlib_is_valid(f_death))
            patchlib_field_set_value(f_death, inst, &e->death_sound);
    }
}

/// NPC.AI 回调：每帧调用 Lua 的 mod.npc.ai(npc)。
static void lua_npc_ai(terraria_npc_handle_t *current, patch_handle_t inst) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e || !inst || e->ai_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->ai_ref);
    push_handle(L, inst);
    pcall_log(L, 1, 0, "mod.npc.ai");
}

static bool lua_npc_can_spawn(terraria_npc_handle_t *current, patch_handle_t player) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e || e->can_spawn_ref == LUA_NOREF || !call_ctx_alive(e->L, e->owner))
        return true;
    lua_State *L = e->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, e->can_spawn_ref);
    push_handle(L, player);
    if (!pcall_log(L, 1, 1, "mod.npc.spawn.can_spawn"))
        return false;
    const bool allowed = lua_isnil(L, -1) || lua_toboolean(L, -1);
    lua_pop(L, 1);
    return allowed;
}

/// NPC 死亡回调：先调用 Lua 的 on_death，再按注册的 loot 在尸体中心掉落物品。
static void lua_npc_on_death(terraria_npc_handle_t *current, patch_handle_t inst) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e || !inst)
        return;

    if (e->on_death_ref != LUA_NOREF && call_ctx_alive(e->L, e->owner)) {
        lua_State *L = e->L;
        lualoader::StateLock state_lock(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, e->on_death_ref);
        push_handle(L, inst);
        pcall_log(L, 1, 0, "mod.npc.on_death");
    }

    if (e->loot.empty())
        return;
    float pos[2] = {0.0f, 0.0f};
    int w = 0, h = 0;
    patchlib_field_get_value(e->f_pos, inst, pos);
    patchlib_field_get_value(e->f_width, inst, &w);
    patchlib_field_get_value(e->f_height, inst, &h);
    const float cx = pos[0] + (float)w / 2.0f;
    const float cy = pos[1] + (float)h / 2.0f;
    LOG_DEBUG("[mod.npc] on_death: dropping {} loot entries at ({:.0f},{:.0f})", e->loot.size(), cx, cy);
    for (const auto &l : e->loot) {
        if (l.chance_num <= 0)
            continue;
        if (l.chance_num < l.chance_den && (std::rand() % l.chance_den) >= l.chance_num)
            continue;
        const int item_id = (l.item_id > 0) ? l.item_id : resolve_content_id(TERRARIA_CONTENT_ITEM, l.item_name);
        if (item_id <= 0)
            continue;
        int stack = l.min_stack;
        if (l.max_stack > l.min_stack)
            stack = l.min_stack + (std::rand() % (l.max_stack - l.min_stack + 1));
        if (stack > 0)
            terraria_npc_manager_drop_item(item_id, cx, cy, stack);
    }
}

static patch_handle_t lua_npc_get_texture(terraria_npc_handle_t *current) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e)
        return PATCH_NULL;
    return create_texture_asset_from_png(e->texture_path, e->tex_pixels, e->tex_w, e->tex_h,
                                         e->tex_tried, "[mod.npc]");
}

static patch_handle_t lua_npc_get_boss_head(terraria_npc_handle_t *current) {
    LuaNpcEntry *e = npc_from_handle(current);
    if (!e || e->boss_head_path.empty())
        return PATCH_NULL;
    return create_texture_asset_from_png(e->boss_head_path, e->boss_head_pixels,
                                         e->boss_head_w, e->boss_head_h,
                                         e->boss_head_tried, "[mod.npc] Boss 头像");
}

static patch_handle_t lua_npc_get_shimmer_texture(terraria_npc_handle_t *current) {
    auto *entry = npc_from_handle(current);
    return create_texture_asset_from_png(entry->shimmer_texture_path, entry->shimmer_pixels,
                                         entry->shimmer_width, entry->shimmer_height,
                                         entry->shimmer_tried, "[mod.npc] 微光贴图");
}

static patch_handle_t lua_npc_get_town_head(terraria_npc_handle_t *current) {
    auto *entry = npc_from_handle(current);
    return create_texture_asset_from_png(entry->town_head_path, entry->town_head_pixels,
                                         entry->town_head_w, entry->town_head_h,
                                         entry->town_head_tried, "[mod.npc] 城镇头像");
}

static patch_handle_t lua_npc_get_outline_texture(terraria_npc_handle_t *npc, int frame) {
    auto *e = npc_from_handle(npc);
    if (!e->outline_tried) {
        e->outline_tried = true;
        if (!image::decode_png_file(e->outline_path, e->outline_pixels,
                                    e->outline_width, e->outline_height))
            return PATCH_NULL;
    }
    const int frames = std::max(npc->frames, 1);
    if (e->outline_pixels.empty() || e->outline_height % frames != 0 ||
        frame < 0 || frame >= frames)
        return PATCH_NULL;

    int width = e->outline_width;
    int height = e->outline_height / frames;
    const size_t bytes = static_cast<size_t>(width) * height * 4;
    const auto start = e->outline_pixels.begin() + bytes * frame;
    std::vector<unsigned char> pixels(start, start + bytes);
    bool decoded = true;
    return create_texture_asset_from_png(e->outline_path, pixels, width, height,
                                         decoded, "[mod.npc] 描边贴图");
}

static void rebuild_npc_language_cache() {
    g_lua_npc_lang.clear();
    using EntryList = std::vector<std::pair<std::string, std::string>>;
    for (int c = 1; c <= 12; ++c) {
        std::map<std::string, EntryList> names, bestiaries, housing, rescue;
        for (LuaNpcEntry *e : g_lua_npcs) {
            const auto thanks = e->rescue_lines.find(c);
            if (thanks != e->rescue_lines.end())
                rescue[e->owner->mod_id].emplace_back(e->name, thanks->second);
            const auto line = e->housing_lines.find(c);
            if (line != e->housing_lines.end())
                housing[e->owner->mod_id].emplace_back(e->name, line->second);
            const auto it = e->lang.find(c);
            if (it == e->lang.end())
                continue;
            const std::string mod = e->owner ? e->owner->mod_id : std::string("?");
            if (!it->second.first.empty())
                names[mod].emplace_back(e->name, it->second.first);
            if (!it->second.second.empty())
                bestiaries[mod].emplace_back(e->name, it->second.second);
        }
        if (names.empty() && bestiaries.empty() && housing.empty() && rescue.empty())
            continue;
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
                json += json_escape_str(kv.first);
                json += "\":{";
                bool f2 = true;
                for (const auto &p : kv.second) {
                    if (!f2)
                        json += ",";
                    f2 = false;
                    json += "\"";
                    json += json_escape_str(p.first);
                    json += "\":\"";
                    json += json_escape_str(p.second);
                    json += "\"";
                }
                json += "}";
            }
        };
        emit("npc_name", names);
        emit("npc_bestiary", bestiaries);
        emit("npc_no_home", housing);
        emit("npc_rescue_thanks", rescue);
        json += "}";
        g_lua_npc_lang[c] = std::move(json);
    }
}

static const char *lua_npc_language(const language_culture_t culture) {
    const auto it = g_lua_npc_lang.find(static_cast<int>(culture));
    return it == g_lua_npc_lang.end() ? "{}" : it->second.c_str();
}

static void ensure_npc_language_hook() {
    if (g_npc_lang_hooked)
        return;
    g_npc_lang_hooked = true;
    terraria_language_manager_register_callback(lua_npc_language);
}

void shutdown_npc_hooks() {
    if (npc_interact_hook != PATCH_HOOK_INVALID_ID) {
        patchlib_uninstall_hook(npc_interact_hook);
        npc_interact_hook = PATCH_HOOK_INVALID_ID;
    }
    for (auto *h : {&npc_main_npcs_field, &npc_type_field_interact,
                    &npc_player_set_talk_method}) {
        patchlib_free(*h);
        *h = PATCH_NULL;
    }
    for (auto *hook : {&npc_strike_hook, &npc_death_hook}) {
        if (*hook != PATCH_HOOK_INVALID_ID) {
            patchlib_uninstall_hook(*hook);
            *hook = PATCH_HOOK_INVALID_ID;
        }
    }
    npc_sound_entries.clear();
    for (auto *field : {&npc_sound_type_field, &npc_sound_life_field, &npc_sound_active_field, &npc_sound_class}) {
        patchlib_free(*field);
        *field = PATCH_NULL;
    }

    if (!g_npc_lang_hooked)
        return;
    if (terraria_language_manager_unregister_callback)
        terraria_language_manager_unregister_callback(lua_npc_language);
    g_npc_lang_hooked = false;
}

static void read_npc_item_ref(lua_State *L, int idx, int *out_id, std::string *out_name) {
    if (lua_type(L, idx) == LUA_TNUMBER) {
        const int v = static_cast<int>(lua_tointeger(L, idx));
        if (v > 0 && out_id)
            *out_id = v;
    } else if (lua_type(L, idx) == LUA_TSTRING) {
        const char *name = check_content_reference(L, idx);
        if (out_name)
            *out_name = name;
    }
}

struct SpawnMaskName { const char *name; uint32_t bit; };

static uint32_t read_spawn_mask_value(lua_State *L, int index,
                                      const SpawnMaskName *names, size_t count,
                                      const char *field) {
    uint32_t mask = 0;
    const int abs = lua_absindex(L, index);
    if (lua_type(L, abs) == LUA_TSTRING) {
        const char *value = lua_tostring(L, abs);
        for (size_t i = 0; i < count; ++i)
            if (std::strcmp(value, names[i].name) == 0) return names[i].bit;
        LOG_WARN("[mod.npc] spawn.{} 包含未知值 {}", field, value);
    } else if (lua_istable(L, abs)) {
        const int n = static_cast<int>(lua_rawlen(L, abs));
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(L, abs, i);
            mask |= read_spawn_mask_value(L, -1, names, count, field);
            lua_pop(L, 1);
        }
    }
    return mask;
}

/// mod.npc.register{ ... } -> true | nil
/// 保存默认字段/回调/贴图/战利品，交给内核分配 NPC 运行时 ID。
static bool lua_npc_can_move_in(terraria_npc_handle_t *current) {
    auto *entry = npc_from_handle(current);
    if (!call_ctx_alive(entry->L, entry->owner))
        return false;
    lua_State *L = entry->L;
    lualoader::StateLock state_lock(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->can_move_in_ref);
    if (pcall_log(L, 0, 1, "mod.npc.town.can_move_in") != LUA_OK)
        return false;
    const bool allowed = lua_isboolean(L, -1) && lua_toboolean(L, -1);
    lua_pop(L, 1);
    return allowed;
}

static bool read_name_pool(lua_State *L, int table, std::vector<std::string> &names) {
    if (!lua_istable(L, table))
        return false;
    table = lua_absindex(L, table);
    const size_t count = lua_rawlen(L, table);
    if (count > 256)
        return false;

    size_t seen = 0;
    lua_pushnil(L);
    while (lua_next(L, table)) {
        const auto index = lua_isinteger(L, -2) ? lua_tointeger(L, -2) : 0;
        const bool valid = index > 0 && static_cast<size_t>(index) <= count;
        lua_pop(L, 1);
        if (!valid) {
            lua_pop(L, 1);
            return false;
        }
        ++seen;
    }
    if (seen != count)
        return false;

    for (size_t i = 1; i <= count; ++i) {
        lua_rawgeti(L, table, static_cast<lua_Integer>(i));
        size_t length = 0;
        const char *name = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &length) : nullptr;
        const bool valid = name && length > 0 && std::strlen(name) == length;
        if (valid)
            names.emplace_back(name, length);
        lua_pop(L, 1);
        if (!valid)
            return false;
    }
    return true;
}

static bool read_town_names(lua_State *L, LuaNpcEntry *entry) {
    if (lua_isnil(L, -1))
        return true;
    if (!lua_istable(L, -1))
        return false;

    const int table = lua_absindex(L, -1);
    if (lua_rawlen(L, table) > 0) {
        if (!read_name_pool(L, table, entry->town_names[0].names))
            return false;
    } else {
        lua_pushnil(L);
        while (lua_next(L, table)) {
            const int culture = lua_type(L, -2) == LUA_TSTRING
                    ? culture_from_lang_key(lua_tostring(L, -2)) : 0;
            if (culture <= 0 || entry->town_names.count(culture) ||
                !read_name_pool(L, -1, entry->town_names[culture].names)) {
                lua_pop(L, 2);
                return false;
            }
            lua_pop(L, 1);
        }
    }

    for (auto &[culture, pool] : entry->town_names) {
        for (const auto &name : pool.names)
            pool.pointers.push_back(name.c_str());
        entry->town_name_pools.push_back({culture, pool.pointers.data(), pool.pointers.size()});
    }
    entry->extra.town_name_pools = entry->town_name_pools.data();
    entry->extra.town_name_pool_count = entry->town_name_pools.size();
    return true;
}

static bool read_town_config(lua_State *L, LuaNpcEntry *entry, const lua_mod_handle_t *owner) {
    lua_getfield(L, 1, "town");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        return true;
    }
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return false;
    }
    entry->town = true;
    const int town = lua_absindex(L, -1);
    lua_getfield(L, town, "head");
    bool valid = lua_isnil(L, -1) || lua_type(L, -1) == LUA_TSTRING;
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *path = lua_tostring(L, -1);
        entry->town_head_path = resolve_item_image(owner->private_dir, owner->mod_dir, path);
        if (entry->town_head_path.empty())
            LOG_WARN("[mod.npc] {}: 未找到城镇头像贴图 {}", entry->name, path);
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "names");
    if (!read_town_names(L, entry)) {
        LOG_WARN("[mod.npc] {}: invalid town.names", entry->name);
        valid = false;
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "shimmer_texture");
    valid = valid && (lua_isnil(L, -1) || lua_type(L, -1) == LUA_TSTRING);
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *path = lua_tostring(L, -1);
        entry->shimmer_texture_path = resolve_item_image(owner->private_dir, owner->mod_dir, path);
        if (entry->shimmer_texture_path.empty()) {
            LOG_WARN("[mod.npc] {}: 未找到微光贴图 {}", entry->name, path);
            valid = false;
        } else {
            entry->extra.get_shimmer_texture = lua_npc_get_shimmer_texture;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "dialogue");
    valid = valid && (lua_isnil(L, -1) || lua_istable(L, -1));
    if (lua_istable(L, -1)) {
        const size_t count = lua_rawlen(L, -1);
        for (size_t i = 1; i <= count && valid; ++i) {
            lua_rawgeti(L, -1, i);
            const char *text = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
            valid = text && *text;
            if (valid)
                entry->dialogue.emplace_back(text);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "shop");
    valid = valid && (lua_isnil(L, -1) || lua_istable(L, -1));
    if (valid && lua_istable(L, -1)) {
        const size_t count = lua_rawlen(L, -1);
        valid = count <= 40;
        for (size_t i = 1; i <= count && valid; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_istable(L, -1)) {
                lua_getfield(L, -1, "item");
                const lua_Integer item = lua_tointeger(L, -1);
                valid = lua_isinteger(L, -1) && item > 0 && item <= 32767;
                lua_pop(L, 1);
                lua_getfield(L, -1, "copper");
                const lua_Integer copper = lua_tointeger(L, -1);
                valid = valid && lua_isinteger(L, -1) && copper > 0 && copper <= 100000000;
                lua_pop(L, 1);
                if (valid)
                    entry->shop.push_back({static_cast<int>(item), static_cast<int>(copper)});
            } else {
                valid = false;
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, town, "can_move_in");
    valid = valid && (lua_isnil(L, -1) || lua_isfunction(L, -1));
    if (valid && lua_isfunction(L, -1))
        entry->can_move_in_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    /* town.attack：敌怪靠近时主动近战（可选）。
     * damage/knockback/chance/time/frames 均可省略走默认值。 */
    lua_getfield(L, town, "attack");
    valid = valid && (lua_isnil(L, -1) || lua_istable(L, -1));
    if (valid && lua_istable(L, -1)) {
        const int attack = lua_absindex(L, -1);
        auto read_int = [&](const char *key, lua_Integer def) {
            lua_getfield(L, attack, key);
            const lua_Integer value =
                    lua_isinteger(L, -1) ? lua_tointeger(L, -1) : def;
            lua_pop(L, 1);
            return value;
        };
        auto read_num = [&](const char *key, lua_Number def) {
            lua_getfield(L, attack, key);
            const lua_Number value =
                    lua_type(L, -1) == LUA_TNUMBER ? lua_tonumber(L, -1) : def;
            lua_pop(L, 1);
            return value;
        };
        entry->attack.damage = static_cast<int>(read_int("damage", 15));
        entry->attack.knockback = static_cast<float>(read_num("knockback", 3.0));
        entry->attack.average_chance =
                static_cast<int>(read_int("chance", 300));
        entry->attack.attack_time = static_cast<int>(read_int("time", 30));
        entry->attack.frame_count = static_cast<int>(read_int("frames", 4));
        entry->attack.danger_range = static_cast<int>(read_int("danger_range", 200));
        valid = entry->attack.damage > 0 && entry->attack.knockback >= 0 &&
                entry->attack.average_chance > 0 &&
                entry->attack.attack_time > 0 && entry->attack.frame_count >= 0 &&
                entry->attack.danger_range >= 0;
        if (valid)
            entry->has_attack = true;
    }
    lua_pop(L, 2); // attack and town
    return valid;
}

static bool configure_town(LuaNpcEntry *entry) {
    if (!entry->town)
        return true;
    if (!terraria_npc_manager_configure_town)
        return false;
    for (const auto &line : entry->dialogue)
        entry->dialogue_lines.push_back(line.c_str());
    const terraria_npc_town_config_t config{
        entry->dialogue_lines.data(), entry->dialogue_lines.size(),
        entry->shop.data(), entry->shop.size(),
        entry->can_move_in_ref != LUA_NOREF ? lua_npc_can_move_in : nullptr,
        entry->has_attack, entry->attack,
    };
    if (!terraria_npc_manager_configure_town(&entry->npc, &config))
        return false;
    if (entry->town_head_path.empty())
        return true;
    return terraria_npc_manager_configure_town_head &&
           terraria_npc_manager_configure_town_head(&entry->npc, lua_npc_get_town_head);
}

static bool valid_full_ref(const std::string &s) {
    const size_t p1 = s.find(':');
    if (p1 == std::string::npos || p1 == 0)
        return false;
    const size_t p2 = s.find(':', p1 + 1);
    return p2 != std::string::npos && p2 > p1 + 1 && p2 + 1 < s.size() &&
           s.find(':', p2 + 1) == std::string::npos;
}

static bool read_id_or_ref(lua_State *L, int idx, int *out_id, std::string *out_ref) {
    if (lua_isinteger(L, idx)) {
        *out_id = static_cast<int>(lua_tointeger(L, idx));
        out_ref->clear();
        return true;
    }
    if (lua_type(L, idx) == LUA_TSTRING) {
        const char *s = lua_tostring(L, idx);
        if (!s || !valid_full_ref(s))
            return false;
        *out_id = 0;
        *out_ref = s;
        return true;
    }
    return false;
}

static int parse_bestiary_kind(lua_State *L, int idx) {
    if (lua_isinteger(L, idx)) {
        const int v = static_cast<int>(lua_tointeger(L, idx));
        return v >= 0 && v <= 3 ? v : -1;
    }
    if (lua_type(L, idx) == LUA_TSTRING) {
        std::string s = lua_tostring(L, idx);
        for (char &c : s)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (s == "auto") return 0;
        if (s == "enemy") return 1;
        if (s == "critter" || s == "passive") return 2;
        if (s == "town" || s == "town_npc" || s == "townnpc") return 3;
    }
    return -1;
}

static bool read_extra_npc_options(lua_State *L, LuaNpcEntry *e) {
    e->extra.shimmer_to_npc = -1;
    e->extra.shimmer_to_item = -1;
    e->extra.outline_r = 120;
    e->extra.outline_g = 220;
    e->extra.outline_b = 255;
    e->extra.outline_a = 230;

    lua_getfield(L, 1, "catch_item");
    bool valid = lua_isnil(L, -1) ||
                 read_id_or_ref(L, -1, &e->extra.catch_item, &e->catch_item_ref);
    if (!lua_isnil(L, -1) && e->catch_item_ref.empty() &&
        (e->extra.catch_item <= 0 || e->extra.catch_item > 32767))
        valid = false;
    lua_pop(L, 1);

    lua_getfield(L, 1, "shimmer");
    if (!lua_isnil(L, -1)) {
        valid = valid && lua_istable(L, -1);
        if (lua_istable(L, -1)) {
            const int t = lua_absindex(L, -1);
            lua_getfield(L, t, "npc");
            if (!lua_isnil(L, -1)) {
                valid = valid && read_id_or_ref(L, -1, &e->extra.shimmer_to_npc,
                                                &e->shimmer_npc_ref);
                if (e->shimmer_npc_ref.empty() && e->extra.shimmer_to_npc < 0)
                    valid = false;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "item");
            if (!lua_isnil(L, -1)) {
                valid = valid && read_id_or_ref(L, -1, &e->extra.shimmer_to_item,
                                                &e->shimmer_item_ref);
                if (e->shimmer_item_ref.empty() && e->extra.shimmer_to_item <= 0)
                    valid = false;
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "rescue");
    if (!lua_isnil(L, -1)) {
        if (lua_istable(L, -1)) {
            const int t = lua_absindex(L, -1);
            lua_getfield(L, t, "once");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isboolean(L, -1);
                e->extra.rescue_once = lua_toboolean(L, -1) != 0;
            } else {
                e->extra.rescue_once = true;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "npc");
            valid = valid && !lua_isnil(L, -1) &&
                    read_id_or_ref(L, -1, &e->extra.rescue_to_npc, &e->rescue_npc_ref);
            lua_pop(L, 1);
        } else {
            e->extra.rescue_once = true;
            valid = valid && read_id_or_ref(L, -1, &e->extra.rescue_to_npc,
                                            &e->rescue_npc_ref);
        }
        if (e->rescue_npc_ref.empty() && e->extra.rescue_to_npc <= 0)
            valid = false;
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "banner");
    if (!lua_isnil(L, -1)) {
        valid = valid && lua_istable(L, -1);
        if (lua_istable(L, -1)) {
            const int t = lua_absindex(L, -1);
            lua_getfield(L, t, "item");
            valid = valid && !lua_isnil(L, -1) &&
                    read_id_or_ref(L, -1, &e->extra.banner_item, &e->banner_item_ref);
            lua_pop(L, 1);
            lua_getfield(L, t, "kills");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isinteger(L, -1) && lua_tointeger(L, -1) > 0 &&
                        lua_tointeger(L, -1) <= 100000000;
                e->extra.kills_to_banner = static_cast<int>(lua_tointeger(L, -1));
            } else {
                e->extra.kills_to_banner = 50;
            }
            lua_pop(L, 1);
            if (e->banner_item_ref.empty() && e->extra.banner_item <= 0)
                valid = false;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "bestiary");
    if (!lua_isnil(L, -1)) {
        if (lua_isboolean(L, -1)) {
            e->extra.bestiary_exclude = lua_toboolean(L, -1) == 0;
        } else if (lua_istable(L, -1)) {
            const int t = lua_absindex(L, -1);
            lua_getfield(L, t, "exclude");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isboolean(L, -1);
                e->extra.bestiary_exclude = lua_toboolean(L, -1) != 0;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "kind");
            if (!lua_isnil(L, -1)) {
                const int kind = parse_bestiary_kind(L, -1);
                if (kind < 0) valid = false;
                else e->extra.bestiary_kind = kind;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "stars");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isinteger(L, -1) && lua_tointeger(L, -1) >= 0 &&
                        lua_tointeger(L, -1) <= 5;
                e->extra.bestiary_stars = static_cast<int>(lua_tointeger(L, -1));
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "quick_unlock");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isboolean(L, -1);
                e->extra.bestiary_quick_unlock = lua_toboolean(L, -1) != 0;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "tags");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_istable(L, -1);
                if (lua_istable(L, -1)) {
                    const size_t n = lua_rawlen(L, -1);
                    for (size_t i = 1; i <= n && valid; ++i) {
                        lua_rawgeti(L, -1, static_cast<lua_Integer>(i));
                        const char *tag = lua_type(L, -1) == LUA_TSTRING
                                ? lua_tostring(L, -1) : nullptr;
                        valid = tag && *tag;
                        if (valid)
                            e->bestiary_tags.emplace_back(tag);
                        lua_pop(L, 1);
                    }
                }
            }
            lua_pop(L, 1);
        } else {
            valid = false;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "interactable");
    if (!lua_isnil(L, -1)) {
        valid = valid && lua_isboolean(L, -1);
        e->extra.interactable = lua_toboolean(L, -1) != 0;
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "outline");
    if (!lua_isnil(L, -1)) {
        if (lua_isboolean(L, -1)) {
            e->extra.outline = lua_toboolean(L, -1) != 0;
        } else if (lua_istable(L, -1)) {
            const int t = lua_absindex(L, -1);
            e->extra.outline = true;
            lua_getfield(L, t, "always");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_isboolean(L, -1);
                e->extra.outline_always = lua_toboolean(L, -1) != 0;
            }
            lua_pop(L, 1);
            lua_getfield(L, t, "color");
            if (!lua_isnil(L, -1)) {
                valid = valid && lua_istable(L, -1) && lua_rawlen(L, -1) >= 3 &&
                        lua_rawlen(L, -1) <= 4;
                if (lua_istable(L, -1)) {
                    uint8_t vals[4] = {e->extra.outline_r, e->extra.outline_g,
                                       e->extra.outline_b, e->extra.outline_a};
                    for (int i = 1; i <= 4; ++i) {
                        lua_rawgeti(L, t, i);
                        if (!lua_isnil(L, -1)) {
                            valid = valid && lua_isinteger(L, -1) &&
                                    lua_tointeger(L, -1) >= 0 && lua_tointeger(L, -1) <= 255;
                            if (valid) vals[i - 1] = static_cast<uint8_t>(lua_tointeger(L, -1));
                        }
                        lua_pop(L, 1);
                    }
                    e->extra.outline_r = vals[0];
                    e->extra.outline_g = vals[1];
                    e->extra.outline_b = vals[2];
                    e->extra.outline_a = vals[3];
                }
            }
            lua_pop(L, 1);
        } else {
            valid = false;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "on_interact");
    if (!lua_isnil(L, -1)) {
        if (lua_isfunction(L, -1)) {
            e->on_interact_ref = luaL_ref(L, LUA_REGISTRYINDEX);
            e->extra.interactable = true;
        } else {
            valid = false;
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }

    return valid;
}

static int l_npc_register(lua_State *L) {
    require_content_registration(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_mod_handle_t *handle = get_handle(L);
    if (!handle)
        return luaL_error(L, "mod handle missing");

    lua_getfield(L, 1, "name");
    const char *name = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
    if (!name || !*name) {
        lua_pop(L, 1);
        return luaL_error(L, "mod.npc.register: 缺少 name");
    }
    const std::string npc_name = name;
    lua_pop(L, 1);

    auto *e = new LuaNpcEntry();
    std::memset(&e->npc, 0, sizeof(e->npc));
    e->extra.shimmer_to_npc = -1;
    e->extra.shimmer_to_item = -1;
    e->on_interact_ref = LUA_NOREF;
    e->owner = handle;
    e->L = L;
    e->name = npc_name;
    e->ai_ref = LUA_NOREF;
    e->on_death_ref = LUA_NOREF;
    e->can_spawn_ref = LUA_NOREF;
    e->f_pos = PATCH_NULL;
    e->f_width = PATCH_NULL;
    e->f_height = PATCH_NULL;
    e->tex_w = e->tex_h = 0;
    e->tex_tried = false;
    e->hit_sound = PATCH_NULL;
    e->death_sound = PATCH_NULL;
    e->boss_head_w = e->boss_head_h = 0;
    e->boss_head_tried = false;
    e->registered = false;

    // vanilla_ai：true = 原版 AI 先执行，再调用 ai
    lua_getfield(L, 1, "vanilla_ai");
    const bool vanilla_ai = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    // auto_facing：true = 内核自动把 spriteDirection 同步为 direction
    // （aiStyle == 7 的城镇 NPC 无需声明，内核恒自动处理）
    lua_getfield(L, 1, "auto_facing");
    e->npc.auto_facing = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    lua_getfield(L, 1, "spawn");
    if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "weight");
        e->npc.spawn_weight = static_cast<float>(luaL_optnumber(L, -1, 1.0));
        lua_pop(L, 1);
        if (e->npc.spawn_weight < 0.0f) e->npc.spawn_weight = 0.0f;

        static const SpawnMaskName times[] = {
            {"day", TEF_NPC_SPAWN_DAY}, {"night", TEF_NPC_SPAWN_NIGHT},
        };
        static const SpawnMaskName depths[] = {
            {"surface", TEF_NPC_SPAWN_SURFACE},
            {"underground", TEF_NPC_SPAWN_UNDERGROUND},
            {"cavern", TEF_NPC_SPAWN_CAVERN},
            {"underworld", TEF_NPC_SPAWN_UNDERWORLD},
        };
        static const SpawnMaskName biomes[] = {
            {"forest", TEF_NPC_SPAWN_FOREST}, {"desert", TEF_NPC_SPAWN_DESERT},
            {"snow", TEF_NPC_SPAWN_SNOW}, {"jungle", TEF_NPC_SPAWN_JUNGLE},
            {"ocean", TEF_NPC_SPAWN_OCEAN}, {"mushroom", TEF_NPC_SPAWN_MUSHROOM},
            {"hallow", TEF_NPC_SPAWN_HALLOW}, {"corruption", TEF_NPC_SPAWN_CORRUPTION},
            {"crimson", TEF_NPC_SPAWN_CRIMSON}, {"meteor", TEF_NPC_SPAWN_METEOR},
            {"dungeon", TEF_NPC_SPAWN_DUNGEON},
        };
        lua_getfield(L, -1, "time");
        e->npc.spawn_time = read_spawn_mask_value(L, -1, times, 2, "time");
        lua_pop(L, 1);
        lua_getfield(L, -1, "depth");
        e->npc.spawn_depth = read_spawn_mask_value(L, -1, depths, 4, "depth");
        lua_pop(L, 1);
        lua_getfield(L, -1, "biomes");
        e->npc.spawn_biomes = read_spawn_mask_value(L, -1, biomes, 11, "biomes");
        lua_pop(L, 1);
        lua_getfield(L, -1, "can_spawn");
        if (lua_isfunction(L, -1))
            e->can_spawn_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        else
            lua_pop(L, 1);
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "frames");
    e->npc.frames = static_cast<int>(luaL_optinteger(L, -1, 0));
    lua_pop(L, 1);
    if (e->npc.frames < 0)
        e->npc.frames = 0;

    static const char *const metadata[] = {
        "name", "texture", "boss_head", "frames", "hit_sound", "death_sound",
        "ai", "vanilla_ai", "auto_facing", "language", "loot", "on_death",
        "on_kill", "spawn", "town",
        "catch_item", "shimmer", "rescue", "banner", "bestiary",
        "interactable", "outline", "outline_texture", "on_interact",
    };
    read_flat_content_fields(L, 1, "NPC", "mod.npc.register",
                             npc_name.c_str(), metadata,
                             sizeof(metadata) / sizeof(metadata[0]), e->defaults);

    lua_getfield(L, 1, "ai");
    if (lua_isfunction(L, -1))
        e->ai_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "on_death");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, 1, "on_kill");
    }
    if (lua_isfunction(L, -1))
        e->on_death_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    lua_getfield(L, 1, "loot");
    if (lua_istable(L, -1)) {
        const int n = (int)lua_rawlen(L, -1);
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_istable(L, -1)) {
                LuaNpcLoot l;
                lua_getfield(L, -1, "id");
                read_npc_item_ref(L, -1, &l.item_id, &l.item_name);
                lua_pop(L, 1);
                if (l.item_id <= 0 && l.item_name.empty()) {
                    lua_getfield(L, -1, "item");
                    read_npc_item_ref(L, -1, &l.item_id, &l.item_name);
                    lua_pop(L, 1);
                }
                if (l.item_id <= 0 && l.item_name.empty()) {
                    lua_getfield(L, -1, "name");
                    read_npc_item_ref(L, -1, &l.item_id, &l.item_name);
                    lua_pop(L, 1);
                }

                lua_getfield(L, -1, "count");
                if (lua_isnil(L, -1)) {
                    lua_pop(L, 1);
                    lua_getfield(L, -1, "stack");
                }
                if (lua_isnumber(L, -1)) {
                    const int c = static_cast<int>(lua_tointeger(L, -1));
                    if (c > 0)
                        l.min_stack = l.max_stack = c;
                }
                lua_pop(L, 1);

                lua_getfield(L, -1, "min_stack");
                if (lua_isnil(L, -1)) {
                    lua_pop(L, 1);
                    lua_getfield(L, -1, "min");
                }
                if (lua_isnumber(L, -1)) {
                    const int v = static_cast<int>(lua_tointeger(L, -1));
                    if (v > 0)
                        l.min_stack = v;
                }
                lua_pop(L, 1);

                lua_getfield(L, -1, "max_stack");
                if (lua_isnil(L, -1)) {
                    lua_pop(L, 1);
                    lua_getfield(L, -1, "max");
                }
                if (lua_isnumber(L, -1)) {
                    const int v = static_cast<int>(lua_tointeger(L, -1));
                    if (v > 0)
                        l.max_stack = v;
                }
                lua_pop(L, 1);
                if (l.max_stack < l.min_stack)
                    l.max_stack = l.min_stack;

                lua_getfield(L, -1, "chance_numerator");
                lua_getfield(L, -2, "chance_denominator");
                if (lua_isnumber(L, -2) || lua_isnumber(L, -1)) {
                    l.chance_num = static_cast<int>(luaL_optinteger(L, -2, 1));
                    l.chance_den = static_cast<int>(luaL_optinteger(L, -1, 1));
                    if (l.chance_den <= 0)
                        l.chance_den = 1;
                    lua_pop(L, 2);
                } else {
                    lua_pop(L, 2);
                    lua_getfield(L, -1, "chance");
                    if (lua_isnumber(L, -1)) {
                        double p = lua_tonumber(L, -1);
                        if (p < 0.0) p = 0.0;
                        if (p > 1.0) p = 1.0;
                        l.chance_den = 10000;
                        l.chance_num = static_cast<int>(std::lround(p * 10000.0));
                    }
                    lua_pop(L, 1);
                }

                if (l.item_id > 0 || !l.item_name.empty())
                    e->loot.push_back(l);
                else
                    LOG_WARN("[mod.npc] {}: loot 需要物品 id 或物品名", npc_name);
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "language");
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            if (lua_type(L, -2) == LUA_TSTRING) {
                const int culture = culture_from_lang_key(lua_tostring(L, -2));
                if (culture > 0) {
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        e->lang[culture].first = lua_tostring(L, -1);
                    } else if (lua_istable(L, -1)) {
                        lua_getfield(L, -1, "rescue_thanks");
                        if (lua_type(L, -1) == LUA_TSTRING)
                            e->rescue_lines[culture] = lua_tostring(L, -1);
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "no_home");
                        if (lua_type(L, -1) == LUA_TSTRING)
                            e->housing_lines[culture] = lua_tostring(L, -1);
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "name");
                        if (lua_type(L, -1) == LUA_TSTRING)
                            e->lang[culture].first = lua_tostring(L, -1);
                        lua_pop(L, 1);
                        lua_getfield(L, -1, "bestiary");
                        if (lua_type(L, -1) != LUA_TSTRING) {
                            lua_pop(L, 1);
                            lua_getfield(L, -1, "flavor");
                        }
                        if (lua_type(L, -1) != LUA_TSTRING) {
                            lua_pop(L, 1);
                            lua_getfield(L, -1, "description");
                        }
                        if (lua_type(L, -1) == LUA_TSTRING)
                            e->lang[culture].second = lua_tostring(L, -1);
                        lua_pop(L, 1);
                    }
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "texture");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *rel = lua_tostring(L, -1);
        e->texture_path = resolve_item_image(handle->private_dir, handle->mod_dir, rel);
        if (e->texture_path.empty())
            LOG_WARN("[mod.npc] {}: 未找到贴图 {}", npc_name, rel);
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "boss_head");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const char *rel = lua_tostring(L, -1);
        e->boss_head_path = resolve_item_image(handle->private_dir, handle->mod_dir, rel);
        if (e->boss_head_path.empty())
            LOG_WARN("[mod.npc] {}: 未找到 Boss 头像贴图 {}", npc_name, rel);
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "hit_sound");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const std::string name = lua_tostring(L, -1);
        if (is_sound_file(name))
            e->hit_wav = load_bound_sound(L, name.c_str());
        else
            e->hit_sound = resolve_vanilla_sound(name.c_str());
    }
    lua_pop(L, 1);

    lua_getfield(L, 1, "death_sound");
    if (lua_type(L, -1) == LUA_TSTRING) {
        const std::string name = lua_tostring(L, -1);
        if (is_sound_file(name))
            e->death_wav = load_bound_sound(L, name.c_str());
        else
            e->death_sound = resolve_vanilla_sound(name.c_str());
    }
    lua_pop(L, 1);

    e->npc.parent_modloader_id = LUALOADER_PKG_ID;
    e->npc.parent_id = handle->mod_id.c_str();
    e->npc.internal_name = e->name.c_str();
    e->npc.runtime_id = -1;
    e->npc.ai_after_vanilla = vanilla_ai;
    e->npc.npc_ops.early_init = nullptr;
    if ((e->hit_wav || e->death_wav) &&
        !ensure_npc_sound_hooks(static_cast<bool>(e->hit_wav), static_cast<bool>(e->death_wav))) {
        LOG_WARN("[mod.npc] Cannot install custom sound hooks for {}", npc_name);
        e->hit_wav.reset();
        e->death_wav.reset();
    }
    e->npc.npc_ops.init_static = lua_npc_init_static;
    e->npc.npc_ops.set_defaults = lua_npc_set_defaults;
    e->npc.npc_ops.ai = (e->ai_ref != LUA_NOREF) ? lua_npc_ai : nullptr;
    e->npc.npc_ops.get_texture = lua_npc_get_texture;
    e->npc.npc_ops.get_boss_head = lua_npc_get_boss_head;
    e->npc.npc_ops.on_death = (e->on_death_ref != LUA_NOREF) ? lua_npc_on_death : nullptr;
    e->npc.npc_ops.can_spawn = (e->can_spawn_ref != LUA_NOREF) ? lua_npc_can_spawn : nullptr;
    if (!e->loot.empty())
        e->npc.npc_ops.on_death = lua_npc_on_death;

    static patch_handle_t npc_cls = PATCH_NULL;
    if (!patchlib_is_valid(npc_cls))
        npc_cls = patchlib_type_get_type("Terraria", "NPC");
    e->f_pos = patchlib_type_get_field(npc_cls, "position");
    e->f_width = patchlib_type_get_field(npc_cls, "width");
    e->f_height = patchlib_type_get_field(npc_cls, "height");
    /* class 常驻：桌面端 field 句柄依附它 */

    bool valid_extra = read_extra_npc_options(L, e);
    lua_getfield(L, 1, "outline_texture");
    if (!lua_isnil(L, -1)) {
        if (lua_type(L, -1) == LUA_TSTRING)
            e->outline_path = resolve_item_image(handle->private_dir, handle->mod_dir,
                                                 lua_tostring(L, -1));
        if (e->outline_path.empty()) {
            LOG_ERROR("[mod.npc] {}: outline_texture requires a readable PNG", npc_name);
            valid_extra = false;
        } else {
            e->extra.outline = true;
            e->extra.get_outline_texture = lua_npc_get_outline_texture;
        }
    }
    lua_pop(L, 1);
    const bool valid_town = valid_extra && read_town_config(L, e, handle);
    if (!valid_extra)
        LOG_ERROR("[mod.npc] {}: 扩展配置字段类型或值无效", npc_name);
    const bool registered = valid_town && terraria_npc_manager_register_npc(&e->npc);
    if (!registered || !configure_town(e)) {
        if (registered)
            terraria_npc_manager_unregister_npc(&e->npc);
        luaL_unref(L, LUA_REGISTRYINDEX, e->can_move_in_ref);
        LOG_ERROR("[mod.npc] {}: 注册失败", npc_name);
        patchlib_free(e->hit_sound);
        patchlib_free(e->death_sound);
        if (e->ai_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->ai_ref);
        if (e->on_death_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->on_death_ref);
        if (e->can_spawn_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->can_spawn_ref);
        if (e->on_interact_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, e->on_interact_ref);
        unref_default_values(L, e->defaults);
        patchlib_free(e->f_pos);
        patchlib_free(e->f_width);
        patchlib_free(e->f_height);
        delete e;
        lua_pushnil(L);
        return 1;
    }

    e->registered = true;
    g_lua_npcs.push_back(e);
    if (e->on_interact_ref != LUA_NOREF)
        ensure_npc_interact_hook();
    if (!e->lang.empty()) {
        ensure_npc_language_hook();
        rebuild_npc_language_cache();
    }
    LOG_INFO("[mod.npc] 已注册 {}", npc_name);
    lua_pushboolean(L, true);
    return 1;
}

/// mod.npc.spawn(name, x, y) -> index | nil
/// 在指定世界坐标生成完整名称对应的 NPC。
static int l_npc_spawn(lua_State *L) {
    const char *name = check_content_reference(L, 1);
    const float x = static_cast<float>(luaL_checknumber(L, 2));
    const float y = static_cast<float>(luaL_checknumber(L, 3));
    const int id = resolve_content_id(TERRARIA_CONTENT_NPC, name);
    const int index = id >= 0 ? terraria_npc_manager_spawn(id, x, y) : -1;
    if (index >= 0)
        lua_pushinteger(L, index);
    else
        lua_pushnil(L);
    return 1;
}

/// mod.npc.is_rescued(name) -> bool
static int l_npc_is_rescued(lua_State *L) {
    const char *name = check_content_reference(L, 1);
    const int id = resolve_content_id(TERRARIA_CONTENT_NPC, name);
    const bool rescued = id >= 0 && terraria_npc_manager_is_npc_rescued &&
                         terraria_npc_manager_is_npc_rescued(id);
    lua_pushboolean(L, rescued ? 1 : 0);
    return 1;
}

/// mod.npc.drop_item(id, x, y[, stack]) -> 在指定位置生成掉落物
static int l_npc_drop_item(lua_State *L) {
    const int id = lua_type(L, 1) == LUA_TSTRING
                       ? resolve_content_id(TERRARIA_CONTENT_ITEM, check_content_reference(L, 1))
                       : static_cast<int>(luaL_checkinteger(L, 1));
    if (id <= 0) {
        lua_pushnil(L);
        return 1;
    }
    const float x = (float)luaL_checknumber(L, 2);
    const float y = (float)luaL_checknumber(L, 3);
    const int count = (int)luaL_optinteger(L, 4, 1);
    const int index = terraria_npc_manager_drop_item(id, x, y, count);
    if (index >= 0)
        lua_pushinteger(L, index);
    else
        lua_pushnil(L);
    return 1;
}

static const luaL_Reg mod_npc_functions[] = {
    {"register", l_npc_register},    {"spawn", l_npc_spawn},       {"drop_item", l_npc_drop_item},
    {"is_rescued", l_npc_is_rescued},
    {nullptr, nullptr},
};

/// 注销某个 Mod 的所有 NPC：内核注销 → 释放 Lua 引用/托管句柄 → 删条目。
void unregister_npcs(lua_mod_handle_t *handle) {
    if (!handle)
        return;
    bool lang_changed = false;
    for (size_t i = g_lua_npcs.size(); i-- > 0;) {
        LuaNpcEntry *e = g_lua_npcs[i];
        if (e->owner != handle)
            continue;
        if (!e->lang.empty())
            lang_changed = true;
        if (e->hit_wav || e->death_wav)
            npc_sound_entries.erase(e->npc.runtime_id);
        if (e->registered)
            terraria_npc_manager_unregister_npc(&e->npc);
        if (patchlib_is_valid(e->hit_sound)) patchlib_free(e->hit_sound);
        if (patchlib_is_valid(e->death_sound)) patchlib_free(e->death_sound);
        if (handle->L) {
            if (e->ai_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->ai_ref);
            if (e->on_death_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->on_death_ref);
            if (e->can_spawn_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->can_spawn_ref);
            if (e->on_interact_ref != LUA_NOREF)
                luaL_unref(handle->L, LUA_REGISTRYINDEX, e->on_interact_ref);
            luaL_unref(handle->L, LUA_REGISTRYINDEX, e->can_move_in_ref);
            unref_default_values(handle->L, e->defaults);
        }
        patchlib_free(e->f_pos);
        patchlib_free(e->f_width);
        patchlib_free(e->f_height);
        e->f_pos = e->f_width = e->f_height = PATCH_NULL;
        delete e;
        g_lua_npcs.erase(g_lua_npcs.begin() + static_cast<long>(i));
    }
    if (lang_changed)
        rebuild_npc_language_cache();
}

/// 把 mod.npc 相关函数注册到当前 table。
void add_npc(lua_State *L) {
    luaL_setfuncs(L, mod_npc_functions, 0);
}

} // namespace lualoader::lua_api
