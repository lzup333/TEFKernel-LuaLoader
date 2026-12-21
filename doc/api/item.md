# 物品
**注意: 1.4.6移除了宽度与高度的字段**
在 `load()` 中注册。原版 `Terraria.Item` 属性直接写在注册表里。

```lua
function load()
    mod.item.register {
        name = "copper_charm",
        texture = "copper_charm.png",
        damage = 12,
        useTime = 20,
        useAnimation = 20,
        useStyle = 1,
        autoReuse = true,
        maxStack = 1,
        rare = 1,
        tooltip = true,
        use_sound = "Item1",
        language = {
            en = { name = "Copper Charm", tooltip = "A simple charm." },
            zh = { name = "铜护符", tooltip = "一枚普通的护符。" },
        },
    }
end
```

常用选项：

| 字段 | 作用 |
|---|---|
| `name` | Mod 内唯一名称，必填 |
| `texture` | 物品贴图 PNG |
| `language` | 名称和提示文字 |
| `tooltip` | 是否显示提示文字 |
| `sacrifice` | 研究所需数量 |
| `use_sound` | 原版音效名（如 `Item1`）或 [音频文件名](audio.md#自动播放) |
| `shoot` | 原版弹幕 ID 或自定义弹幕完整名称 |
| `create_tile` | 原版图格 ID 或自定义图格完整名称 |
| `prefixes` | 词缀池：`melee`、`spear`、`ranged`、`magic`、`summon`、`thrown`、`accessory` |

图片放在 `Resources/Image/`。

## 回调

```lua
local function use_item(player, item)
    mod.info("使用了铜护符")
end

function load()
    mod.item.register {
        name = "copper_charm",
        useStyle = 1,
        useTime = 20,
        useAnimation = 20,
        use = use_item,
    }
end
```

回调收到原版玩家和物品对象句柄；读写其它原版字段时使用 [PatchLib](patch.md)。
`can_use(player, item, ignore_cursed)` 返回 `false` 时禁止使用。`use` 在原版使用流程中调用。
只设置回调不会让物品可用；还要设置合适的 `useStyle`、`useTime` 和 `useAnimation`。

注册成功返回 `true`。物品名可用于配方材料和产物。

## 装备与套装效果

外观槽位、翅膀参数、功能饰品和三件套回调见 [装备、饰品与翅膀](equipment.md)。
