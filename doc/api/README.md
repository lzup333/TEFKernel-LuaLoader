# LuaLoader API

每个 Mod 有独立的 Lua 环境。全局变量 `mod` 提供加载器功能。
入口和生命周期函数直接写在 `main.lua` 顶层。

当前 LuaLoader 使用 Lua 5.5。

## 开始

- [创建并打包 Mod](getting-started.md)
- [入口、生命周期和内容注册规则](schema-3.md)
- [日志、文件和存档](mod.md)
- [查询当前语言](mod.md#查询当前语言)
- [常见问题](pitfalls.md)

## 开发功能

| 功能 | 文档 |
|---|---|
| 物品 | [item.md](item.md) |
| 词缀 | [prefix.md](prefix.md) |
| 装备、饰品与翅膀 | [equipment.md](equipment.md) |
| 弹幕 | [projectile.md](projectile.md) |
| Buff | [buff.md](buff.md) |
| NPC | [npc.md](npc.md) |
| 图格 | [tile.md](tile.md) |
| 配方 | [recipe.md](recipe.md) |
| 按键和触摸按钮 | [controls.md](controls.md) |
| 联机消息 | [net.md](net.md) |
| 自定义音效 | [audio.md](audio.md) |
| 游戏内设置 | [settings.md](settings.md) |
| 游戏内界面 | [../gui.md](../gui.md) |
| PatchLib 反射与 Hook | [patch.md](patch.md) |

内容在 `load()` 中注册。引用原版内容用数字 ID，自定义内容用 [完整名称](recipe.md#内容引用)。
