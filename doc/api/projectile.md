# 弹幕

```lua
function load()
    mod.projectile.register {
        name = "green_orb",
        texture = "green_orb.png",
        width = 16,
        height = 16,
        damage = 18,
        friendly = true,
        timeLeft = 300,
        on_hit_npc = hit_npc,
    }
end

function hit_npc(projectile, npc, damage, direction, critical)
    mod.info("命中，实际伤害：", damage)
end
```

回调参数是原版弹幕、NPC 和玩家对象句柄；读写字段时使用 [PatchLib](patch.md)。
弹幕默认不运行原版 AI；设置 `vanilla_ai = true` 可先运行原版 AI，再调用自定义 `ai`。
设置 `no_ai = true` 时只运行原版 AI。自定义 AI 需要自行更新位置和速度。

可选回调：

| 字段 | 参数 |
|---|---|
| `ai(projectile)` | 每帧 AI |
| `on_hit_npc(projectile, npc, damage, direction, critical)` | 命中 NPC |
| `on_hit_player(projectile, player, damage, direction, pvp, critical)` | 命中玩家 |
| `on_tile_collide(projectile, old_vx, old_vy)` | 撞到图格 |
| `on_kill(projectile)` | 弹幕销毁 |

属性直接写入原版 `Terraria.Projectile` 字段。`texture` 使用 PNG；`frames` 设置竖排动画帧数。
物品的 `shoot` 可引用弹幕名。

`kill_sound` 可填 [音频文件名](audio.md#自动播放)，弹幕销毁时播放。
