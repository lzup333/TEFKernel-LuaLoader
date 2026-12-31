// 自定义绘制沿用LuaLoader的命令队列。坐标为绝对UI像素，不推进窗口布局。
void require_paint_scope(lua_State *L) {
    if (!g_recording || lua_api::get_handle(L) != lua_touserdata(L, lua_upvalueindex(1)))
        luaL_error(L, "paint requires an active GUI draw callback");
}

float paint_number(lua_State *L, int index) {
    const auto value = luaL_checknumber(L, index);
    luaL_argcheck(L, std::isfinite(value) && std::abs(value) <= 1000000, index, "invalid paint coordinate");
    return static_cast<float>(value);
}

Color paint_color(lua_State *L, int index) {
    const auto value = luaL_optinteger(L, index, 0xffffffff);
    luaL_argcheck(L, value >= 0 && value <= 0xffffffff, index, "expected a 32-bit ARGB color");
    Color color;
    make_color(color, (value >> 16) & 255, (value >> 8) & 255, value & 255, value >> 24);
    return color;
}

int l_paint_rect(lua_State *L) {
    require_paint_scope(L);
    const float x = paint_number(L, 1), y = paint_number(L, 2);
    const float w = paint_number(L, 3), h = paint_number(L, 4);
    const Color color = paint_color(L, 5);
    if (w > 0 && h > 0 && g_viewport.intersects(x, y, w, h)) {
        g_cmds.push_back(DrawCmd{DrawCmd::SOLID, x, y, w, h, color, {}, 0});
        g_cmds.back().clip = g_viewport;
    }
    return 0;
}

int l_paint_text(lua_State *L) {
    require_paint_scope(L);
    const char *label = luaL_checkstring(L, 1);
    const float x = paint_number(L, 2), y = paint_number(L, 3);
    const float scale = paint_number(L, 4);
    const Color color = paint_color(L, 5);
    if (*label && scale > 0 && text_in_clip(x, y, label, scale)) {
        g_cmds.push_back(DrawCmd{DrawCmd::TEXT, x, y, 0, 0, color, label, scale});
        g_cmds.back().clip = g_viewport;
    }
    return 0;
}

// 源矩形按原图像素取样，目标矩形仍使用UI坐标。
static int paint_texture(lua_State *L, float x, float y, float w, float h, Color color,
                         int sx, int sy, int sw, int sh, float angle, int flip=0) {
    auto texture = lua_api::to_handle(L, 1);
    luaL_argcheck(L, texture && patchlib_is_valid(texture), 1, "expected a live Texture2D");
    if (!g_gfx.m_draw_texture) return luaL_error(L, "SpriteBatch texture drawing unavailable");
    // 无源矩形的重载只能画完整贴图，禁止绘制越出裁剪区的图标。
    if (!sw && !angle && !g_viewport.covers(x, y, w, h)) return 0;
    // Lua可在image返回后立即释放句柄，命令需独立持有至提交或取消。
#if defined(__ANDROID__)
    patch_handle_t type;
    std::memcpy(&type, texture, sizeof(type));
    luaL_argcheck(L, type == g_gfx.t_texture, 1, "expected an XNA Texture2D");
    if (sw || angle) {
        if (!g_gfx.texture_width || !g_gfx.texture_height) return 0;
        auto width = static_cast<int *>(patchlib_field_get_pointer(g_gfx.texture_width, texture));
        auto height = static_cast<int *>(patchlib_field_get_pointer(g_gfx.texture_height, texture));
        if (!width || !height || *width <= 0 || *height <= 0) return 0;
        if (!sw) { sw = *width; sh = *height; }
        if (sx > *width - sw || sy > *height - sh) return 0;
    }
    auto root = patchlib_object_root(texture);
    if (!root) return luaL_error(L, "could not retain Texture2D");
    std::shared_ptr<void> retained(texture, [root](void *) { patchlib_object_unroot(root); });
#else
    auto copy = lua_api::copy_handle(texture);
    if (!copy) return luaL_error(L, "could not retain Texture2D");
    std::shared_ptr<void> retained(copy, [](void *value) { patchlib_free(value); });
#endif
    DrawCmd cmd{DrawCmd::TEXTURE, x, y, w, h, color, {}, 0};
    cmd.sx = sx;
    cmd.sy = sy;
    cmd.sw = sw;
    cmd.sh = sh;
    cmd.rotation = angle;
    cmd.flip = flip;
    cmd.clip = g_viewport;
    cmd.resource = std::move(retained);
    g_cmds.push_back(std::move(cmd));
    return 0;
}

int l_paint_image_region(lua_State *L) {
    require_paint_scope(L);
    int source[4];
    for (int i = 0; i < 4; ++i) {
        const auto value = luaL_checkinteger(L, i + 2);
        luaL_argcheck(L, value >= (i < 2 ? 0 : 1) && value <= 65535, i + 2, "invalid source rectangle");
        source[i] = static_cast<int>(value);
    }
    const float x = paint_number(L, 6), y = paint_number(L, 7);
    const float w = paint_number(L, 8), h = paint_number(L, 9);
    const float angle = lua_isnoneornil(L, 11) ? 0 : paint_number(L, 11);
    const auto flip = luaL_optinteger(L, 12, 0);
    luaL_argcheck(L, flip >= 0 && flip <= 3, 12, "invalid sprite flip");
    if (w <= 0 || h <= 0) return 0;
#if defined(__ANDROID__)
    if (lua_type(L, 1) != LUA_TSTRING)
        return paint_texture(L, x, y, w, h, paint_color(L, 10), source[0], source[1], source[2], source[3], angle, static_cast<int>(flip));
#endif
    const char *id = luaL_checkstring(L, 1);
    luaL_argcheck(L, image_owned(L, id), 1, "expected an image owned by this mod");
    draw_image(id, x, y, w, h, paint_color(L, 10), source[0], source[1], source[2], source[3], 0, 0, angle, static_cast<int>(flip));
    return 0;
}

int l_paint_image(lua_State *L) {
    require_paint_scope(L);
    const float x = paint_number(L, 2), y = paint_number(L, 3);
    const float w = paint_number(L, 4), h = paint_number(L, 5);
    const Color color = paint_color(L, 6);
    if (w <= 0 || h <= 0) return 0;
    if (lua_type(L, 1) == LUA_TSTRING) {
        const char *id = lua_tostring(L, 1);
        luaL_argcheck(L, image_owned(L, id), 1, "expected an image owned by this mod");
        float rotation = 0;
#if defined(__ANDROID__)
        if (!lua_isnoneornil(L, 7)) rotation = paint_number(L, 7);
#endif
        draw_image(id, x, y, w, h, color, 0, 0, 0, 0, 0, 0, rotation);
        return 0;
    }
    float angle = 0;
#if defined(__ANDROID__)
    if (!lua_isnoneornil(L, 7)) angle = paint_number(L, 7);
#endif
    return paint_texture(L, x, y, w, h, color, 0, 0, 0, 0, angle);
}

#if defined(__ANDROID__)
int l_paint_item_icon(lua_State *L) {
    require_paint_scope(L);
    auto item = lua_api::to_handle(L, 1);
    luaL_argcheck(L, item && patchlib_is_valid(item), 1, "expected a live Item");
    patch_handle_t type;
    std::memcpy(&type, item, sizeof(type));
    luaL_argcheck(L, type == g_gfx.t_item, 1, "expected Terraria.Item");
    const float x = paint_number(L, 2), y = paint_number(L, 3);
    const float size = paint_number(L, 4);
    const float scale = lua_isnoneornil(L, 5) ? 1.f : paint_number(L, 5);
    luaL_argcheck(L, scale > 0 && std::isfinite(size / scale), 5, "invalid icon scale");
    if (size <= 0 || !g_viewport.covers(x, y, size, size)) return 0;
    if (!g_gfx.m_draw_item_icon) return luaL_error(L, "ItemSlot.DrawItemIcon unavailable");
    auto root = patchlib_object_root(item);
    if (!root) return luaL_error(L, "could not retain Item");
    DrawCmd cmd{DrawCmd::ITEM_ICON, x, y, size, size, {}, {}, scale};
    cmd.clip = g_viewport;
    cmd.resource = std::shared_ptr<void>(item, [root](void *) { patchlib_object_unroot(root); });
    g_cmds.push_back(std::move(cmd));
    return 0;
}
#endif

int l_paint_layer(lua_State *L) {
    require_paint_scope(L);
    g_cmds.push_back(DrawCmd{DrawCmd::LAYER, 0, 0, 0, 0, {}, {}, 0});
    return 0;
}

void register_paint(lua_State *L, lua_mod_handle_t *handle) {
    const luaL_Reg functions[] = {
#if defined(__ANDROID__)
        {"item_icon", l_paint_item_icon},
        {"image_region", l_paint_image_region},
#endif
        {"input_region", l_gui_input_region}, {"item_drag", l_gui_item_drag},
        {"layer", l_paint_layer}, {"rect", l_paint_rect}, {"text", l_paint_text}, {"image", l_paint_image}, {nullptr, nullptr},
    };
    lua_newtable(L);
    lua_pushlightuserdata(L, handle);
    luaL_setfuncs(L, functions, 1);
#if defined(__ANDROID__)
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "supports_flip");
#endif
    lua_setfield(L, -2, "paint");
}
