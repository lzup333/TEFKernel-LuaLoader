# 自定义词缀

在 `load()` 中注册词缀。名称在 Mod 内保持唯一。

```lua
function load()
    mod.prefix.register {
        name = "bright",
        category = "magic",
        damage = 1.10,
        mana = 0.90,
        crit = 3,
        language = { zh = "明亮", en = "Bright" },
    }
end
```

`category` 取 `melee`、`spear`、`ranged`、`magic`、`summon`、`thrown`、`accessory` 或 `any`。物品需要设置对应的 `prefixes` 才能参与该词缀池。

`damage`、`knockback`、`use_time`、`scale`、`shoot_speed`、`mana` 和 `value` 是倍率，默认 1。`crit`、`tag_damage` 和 `armor_penetration` 是整数加值，默认 0。语言未配置时使用英文，英文也未配置时显示内部名。

`weight` 默认 1，按相对权重抽取；小于等于 0 时不参与。也可设置为 `function(item)` 返回权重。设置 `can_roll(item)` 返回 `false` 可排除此词缀。

物品实例的随机词缀由游戏生成和同步。不同设备使用同一套 Mod。自定义词缀总数受原版字节型词缀 ID 上限约束。
