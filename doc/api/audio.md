# 音效

原版音效可直接按名称播放：

```lua
mod.audio.play_vanilla("Item1", x, y)
```

Mod 音效放入 `Resources/Audio/`，然后加载 WAV 文件：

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

目前支持 PCM 或 float WAV。`mod.audio.load(path, options)` 返回音效对象；加载失败返回 `nil, error`。
选项可设置 `looping` 和初始 `volume`。

```lua
sound:play(volume, pitch)
sound:play_at(x, y, volume, pitch)
sound:stop_all()
sound:unload()
```

播放返回实例编号，可用 `mod.audio.pause`、`resume`、`stop`、`set_volume` 和 `is_playing` 控制。
原版的物品 `use_sound`、NPC `hit_sound` 和 `death_sound` 会由游戏自动播放。
