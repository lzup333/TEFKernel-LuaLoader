# 音效

原版音效可直接按名称播放：

```lua
mod.audio.play_vanilla("Item1", x, y)
```

Mod 音效放入 `Resources/Audio/`，然后加载音频文件：

```lua
local sound

function load()
    sound = mod.audio.load("open.wav")
end

function play_open()
    if sound then
        sound:play()
    end
end
```

内核使用 miniaudio 解码，支持 WAV、MP3 和 FLAC。`mod.audio.load(path, options)` 返回音效对象；加载失败返回 `nil, error`。
选项可设置 `looping` 和初始 `volume`。

```lua
sound:play(volume, pitch)
sound:play_at(x, y, volume, pitch)
sound:stop_all()
sound:unload()
```

播放返回实例编号，可用 `mod.audio.pause`、`resume`、`stop`、`set_volume` 和 `is_playing` 控制。
## 自动播放

把音频文件放在 `Resources/Audio/`，然后在内容注册表里填写文件名。例如：

```lua
function load()
    mod.item.register {
        name = "chime",
        texture = "chime.png",
        useStyle = 1,
        useTime = 20,
        useAnimation = 20,
        use_sound = "chime.wav",
    }
end
```

| 内容 | 字段 | 播放时机 |
|---|---|---|
| 物品 | `use_sound` | 物品实际使用时 |
| NPC | `hit_sound` | NPC 受到有效攻击时 |
| NPC | `death_sound` | NPC 死亡时 |
| 弹幕 | `kill_sound` | 弹幕销毁时 |
| 图格 | `interact_sound` | `on_interact` 返回 `true` 后 |

物品和 NPC 的字段也接受 `Item1`、`NPCHit1` 等原版音效名。自带音效会按事件位置衰减，不用在回调里手动播放。手动播放和自动绑定都需要带音频解码 API 的 TEFKernel。
