/*******************************************************************************
 * LuaLoader - mod.audio
 *
 * 两层能力：
 *   1. 原版音效：mod.audio.play_vanilla("Item1", x, y)
 *   2. 自定义音频：mod.audio.load("sound.wav") -> handle
 *        handle:play([volume[, pitch]])
 *        handle:play_at(x, y [, volume[, pitch]])
 *        handle:stop_all() / unload()
 *        mod.audio.pause/resume/stop(id) / set_volume(id, v) / is_playing(id)
 *        mod.audio.set_master_volume(v)
 *
 * 音频解码、混音和音源内存由内核管理。
 *******************************************************************************/

#include "api_internal.hpp"

#include <iterator>
#include <new>
#include <filesystem>
#include <fstream>
#include <vector>

namespace lualoader::lua_api {

namespace {

constexpr const char *AUDIO_METATABLE = "LuaLoader.Audio";

using LuaAudio = BoundSoundPtr;

LuaAudio *check_audio(lua_State *L, int idx) {
    return static_cast<LuaAudio *>(luaL_checkudata(L, idx, AUDIO_METATABLE));
}

int audio_gc(lua_State *L) {
    check_audio(L, 1)->~LuaAudio();
    return 0;
}

std::string resolve_audio_path(const lua_mod_handle_t *handle, const std::string &rel) {
    namespace fs = std::filesystem;
    if (!handle || rel.empty()) return {};
    const fs::path r(rel);
    std::error_code ec;
    if (r.is_absolute())
        return fs::is_regular_file(r, ec) ? r.string() : std::string();
    for (const auto &part : r)
        if (part == "..") return {};

    std::vector<fs::path> bases;
    if (!handle->mod_dir.empty()) {
        bases.emplace_back(fs::path(handle->mod_dir) / "Audio");
        bases.emplace_back(fs::path(handle->mod_dir) / "Sound");
        bases.emplace_back(fs::path(handle->mod_dir));
    }
    if (!handle->private_dir.empty()) {
        bases.emplace_back(fs::path(handle->private_dir) / "Audio");
        bases.emplace_back(fs::path(handle->private_dir) / "Resources" / "Audio");
        bases.emplace_back(fs::path(handle->private_dir));
    }
    for (const auto &b : bases) {
        const fs::path full = b / r;
        if (fs::is_regular_file(full, ec)) return full.string();
    }
    return {};
}

} // namespace

patch_handle_t resolve_vanilla_sound(const char *name) {
    if (!name || !*name) return PATCH_NULL;
    patch_handle_t sound_cls = patchlib_type_get_type("Terraria.ID", "SoundID");
    if (!patchlib_is_valid(sound_cls)) return PATCH_NULL;
    patch_handle_t field = patchlib_type_get_field(sound_cls, name);
    patch_handle_t style = PATCH_NULL;
    if (patchlib_is_valid(field))
        patchlib_field_get_value(field, PATCH_NULL, &style);
    patchlib_free(field);
    patchlib_free(sound_cls);
    return style;
}

// 内核拥有已解码的素材。手动播放对象和内容绑定共用这个释放入口。
struct BoundSound {
    terraria_audio_t *audio;

    explicit BoundSound(terraria_audio_t *source) : audio(source) {}
    ~BoundSound() { terraria_audio_manager_free_decoded(audio); }
};

bool is_sound_file(const std::string &name) {
    const std::filesystem::path path(name);
    return path.has_extension() || path.has_parent_path();
}

static BoundSoundPtr load_sound(lua_State *L, const char *name, bool looping, float volume,
                                const char **error) {
    if (!terraria_audio_manager_decode || !terraria_audio_manager_free_decoded) {
        *error = "当前 TEFKernel 不支持音频文件解码";
        return {};
    }

    const auto path = resolve_audio_path(get_handle(L), name);
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        *error = "无法打开音频文件";
        return {};
    }

    const std::vector<char> bytes((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());
    auto *audio = terraria_audio_manager_decode(bytes.data(), bytes.size(), looping, volume);
    if (!audio) {
        *error = "无法解码音频文件（支持 WAV、MP3 和 FLAC）";
        return {};
    }

    // 先接管内核句柄，即使分配 C++ 对象失败也能释放音源。
    std::unique_ptr<terraria_audio_t, decltype(terraria_audio_manager_free_decoded)>
        owned(audio, terraria_audio_manager_free_decoded);
    auto sound = std::make_shared<BoundSound>(owned.get());
    owned.release();
    return sound;
}

BoundSoundPtr load_bound_sound(lua_State *L, const char *name) {
    const char *error = nullptr;
    auto sound = load_sound(L, name, false, 1.0f, &error);
    if (!sound)
        LOG_WARN("[mod.audio] Cannot load {}: {}", name, error);
    return sound;
}

patch_handle_t resolve_bound_sound_field(patch_handle_t entity_type) {
    return patchlib_is_valid(entity_type)
               ? patchlib_type_get_field(entity_type, "position") : PATCH_NULL;
}

void play_bound_sound(const BoundSoundPtr &sound, float x, float y) {
    if (!sound || !terraria_audio_manager_play_at)
        return;

    static const auto main_type = patchlib_type_get_type("Terraria", "Main");
    static const auto dedicated = patchlib_is_valid(main_type)
                                      ? patchlib_type_get_field(main_type, "dedServ") : PATCH_NULL;
    bool server = false;
    if (patchlib_is_valid(dedicated))
        patchlib_field_get_value(dedicated, PATCH_NULL, &server);
    if (!server)
        terraria_audio_manager_play_at(sound->audio, 1.0f, 1.0f, x, y);
}

void play_entity_sound(const BoundSoundPtr &sound, patch_handle_t entity, patch_handle_t position) {
    if (!sound || !patchlib_is_valid(entity) || !patchlib_is_valid(position))
        return;

    float xy[2]{};
    patchlib_field_get_value(position, entity, xy);
    play_bound_sound(sound, xy[0], xy[1]);
}

int l_audio_load(lua_State *L) {
    const char *rel = luaL_checkstring(L, 1);
    bool looping = false;
    float volume = 1.0f;
    if (lua_istable(L, 2)) {
        lua_getfield(L, 2, "looping");
        looping = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, 2, "volume");
        if (lua_isnumber(L, -1))
            volume = (float) lua_tonumber(L, -1);
        lua_pop(L, 1);
    }

    auto *ud = static_cast<LuaAudio *>(lua_newuserdatauv(L, sizeof(LuaAudio), 0));
    new (ud) LuaAudio();
    luaL_setmetatable(L, AUDIO_METATABLE);

    const char *error = nullptr;
    *ud = load_sound(L, rel, looping, volume, &error);
    if (!*ud) {
        lua_pop(L, 1);
        lua_pushnil(L);
        lua_pushfstring(L, "%s: %s", error, rel);
        return 2;
    }

    return 1;
}

int l_audio_play(lua_State *L) {
    LuaAudio *a = check_audio(L, 1);
    if (!*a) return 0;
    const float volume = lua_isnumber(L, 2) ? (float) lua_tonumber(L, 2) : -1.0f;
    const float pitch = lua_isnumber(L, 3) ? (float) lua_tonumber(L, 3) : 1.0f;
    const int id = terraria_audio_manager_play((*a)->audio, volume, pitch);
    if (id < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, id);
    return 1;
}

int l_audio_play_at(lua_State *L) {
    LuaAudio *a = check_audio(L, 1);
    if (!*a) return 0;
    const float x = (float) luaL_checknumber(L, 2);
    const float y = (float) luaL_checknumber(L, 3);
    const float volume = lua_isnumber(L, 4) ? (float) lua_tonumber(L, 4) : -1.0f;
    const float pitch = lua_isnumber(L, 5) ? (float) lua_tonumber(L, 5) : 1.0f;
    const int id = terraria_audio_manager_play_at((*a)->audio, volume, pitch, x, y);
    if (id < 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, id);
    return 1;
}

int l_audio_stop_all(lua_State *L) {
    const auto *sound = check_audio(L, 1);
    if (*sound)
        terraria_audio_manager_stop_all((*sound)->audio);
    return 0;
}

int l_audio_unload(lua_State *L) {
    check_audio(L, 1)->reset();
    return 0;
}

int l_audio_pause(lua_State *L) { terraria_audio_manager_pause((int) luaL_checkinteger(L, 1)); return 0; }
int l_audio_resume(lua_State *L) { terraria_audio_manager_resume((int) luaL_checkinteger(L, 1)); return 0; }
int l_audio_stop(lua_State *L) { terraria_audio_manager_stop((int) luaL_checkinteger(L, 1)); return 0; }

int l_audio_set_volume(lua_State *L) {
    terraria_audio_manager_set_volume((int) luaL_checkinteger(L, 1),
                                      (float) luaL_checknumber(L, 2));
    return 0;
}

int l_audio_is_playing(lua_State *L) {
    lua_pushboolean(L, terraria_audio_manager_is_playing(
            (int) luaL_checkinteger(L, 1)) ? 1 : 0);
    return 1;
}

int l_audio_set_master_volume(lua_State *L) {
    terraria_audio_manager_set_master_volume((float) luaL_checknumber(L, 1));
    return 0;
}

namespace {

int l_audio_play_vanilla(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    const int x = lua_isnumber(L, 2) ? (int) lua_tointeger(L, 2) : -1;
    const int y = lua_isnumber(L, 3) ? (int) lua_tointeger(L, 3) : -1;
    const float pitch = lua_isnumber(L, 4) ? (float) lua_tonumber(L, 4) : 0.0f;
    const float volume = lua_isnumber(L, 5) ? (float) lua_tonumber(L, 5) : 1.0f;

    patch_handle_t style = resolve_vanilla_sound(name);
    if (!patchlib_is_valid(style)) {
        lua_pushnil(L);
        lua_pushfstring(L, "找不到 SoundID.%s", name);
        return 2;
    }
    patch_handle_t engine = patchlib_type_get_type("Terraria.Audio", "SoundEngine");
    patch_handle_t method = patchlib_is_valid(engine)
            ? patchlib_type_get_method_by_param_count(engine, "PlaySound", 5)
            : PATCH_NULL;
    bool ok = false;
    if (patchlib_is_valid(method)) {
        void *args[5] = {&style, (void *) &x, (void *) &y,
                         (void *) &pitch, (void *) &volume};
        ok = patchlib_method_invoke_args(method, PATCH_NULL, PATCH_NULL, args);
    }
    patchlib_free(method);
    patchlib_free(engine);
    patchlib_free(style);
    if (!ok) {
        lua_pushnil(L);
        lua_pushstring(L, "SoundEngine.PlaySound 调用失败");
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

const luaL_Reg audio_methods[] = {
        {"play", l_audio_play},
        {"play_at", l_audio_play_at},
        {"stop_all", l_audio_stop_all},
        {"unload", l_audio_unload},
        {nullptr, nullptr},
};

const luaL_Reg audio_functions[] = {
        {"load", l_audio_load},
        {"play_vanilla", l_audio_play_vanilla},
        {"pause", l_audio_pause},
        {"resume", l_audio_resume},
        {"stop", l_audio_stop},
        {"set_volume", l_audio_set_volume},
        {"is_playing", l_audio_is_playing},
        {"set_master_volume", l_audio_set_master_volume},
        {nullptr, nullptr},
};

} // namespace

void add_audio(lua_State *L) {
    luaL_newmetatable(L, AUDIO_METATABLE);
    lua_pushcfunction(L, audio_gc);
    lua_setfield(L, -2, "__gc");
    lua_newtable(L);
    luaL_setfuncs(L, audio_methods, 0);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);

    luaL_setfuncs(L, audio_functions, 0);
}

} // namespace lualoader::lua_api
