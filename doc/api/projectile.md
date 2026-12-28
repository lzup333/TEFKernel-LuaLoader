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
| `on_spawn(projectile)` | 生成参数初始化后调用；PC 接收网络生成的弹幕时也会触发 |
| `pre_ai(projectile)` | AI 前调用，返回 `false` 跳过本次原版和自定义 AI |
| `ai(projectile)` | 每帧 AI |
| `post_ai(projectile)` | AI 后调用，即使前置跳过 AI 也会执行 |
| `pre_draw(projectile)` | 绘制前调用，返回 `false` 跳过原版绘制 |
| `post_draw(projectile)` | 绘制后调用，即使前置跳过绘制也会执行 |
| `colliding(projectile, x, y, width, height, target_x, target_y, target_width, target_height)` | 自定义矩形碰撞，返回 `true` / `false` 覆盖判定，返回 `nil` 使用原版判定 |
| `on_hit_npc(projectile, npc, damage, direction, critical)` | 命中 NPC |
| `on_hit_player(projectile, player, damage, direction, pvp, critical)` | 命中玩家 |
| `on_tile_collide(projectile, old_vx, old_vy)` | 撞到图格 |
| `on_kill(projectile)` | 弹幕销毁 |

属性直接写入原版 `Terraria.Projectile` 字段。`texture` 使用 PNG；`frames` 设置竖排动画帧数。
前后置回调在单机和联机各端随弹幕 AI 执行。它们需要支持该接口的 TEFKernel。
`on_spawn` 在本地原版发送生成同步前调用，但早于原版的生成修改器。回调没有生成来源参数。PE 网络接收时的触发情况尚需实机验证。只在弹幕所属端修改需要同步的 AI 状态。
`pre_draw` 与 `post_draw` 包围原版 `DrawProjDirect`，返回 `false` 会跳过该方法里的所有原版附加绘制。绘制回调只在客户端触发。
物品的 `shoot` 可引用弹幕名。

`kill_sound` 可填 [音频文件名](audio.md#自动播放)，弹幕销毁时播放。

## 生成弹幕

```lua
function fire(npc, x, y)
    mod.projectile.spawn(npc, "lzup333.lualoader:example.mod:green_orb",
        x, y, 6, 0, 18, 1)
end
```

`mod.projectile.spawn(source, type, x, y, vx, vy, damage, knockback, owner, ai0, ai1, ai2)`

- `source`：玩家、NPC 或弹幕的对象句柄，直接使用内容回调传入的对象。
- `type`：原版弹幕数字 ID 或自定义弹幕完整名称。
- `x, y`：生成位置（世界像素坐标）。`vx, vy` 是初始速度。
- `damage`：伤害，`knockback`：击退（默认 0）。
- `owner`：玩家编号。省略或传 `-1` 时，只在单机或服务端生成，适合 NPC 发射弹幕。玩家发射或玩家弹幕生成子弹幕时，传对应玩家编号或父弹幕的 owner，只有所属玩家所在端会生成。
- `ai0, ai1, ai2`：可选的初始 AI 参数，默认 0。

成功返回弹幕在游戏中的索引（从 0 开始），失败或当前联机端无需生成时返回 `nil`。原版生成方法自动同步弹幕，调用方无需再发送生成消息。在游戏运行期间调用。
