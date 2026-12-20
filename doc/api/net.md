# 联机

普通游戏流程和原版内容的同步由 Terraria 处理。只有 Mod 自己发起的状态变化才需要使用这里的消息 API。

客户端向服务端发送字符串：

```lua
function load()
    mod.net.on("change_mode", handle_mode)
end

function request_mode(mode)
    mod.net.send("change_mode", mode)
end

function handle_mode(payload, player)
    mod.info("服务端收到：", payload)
end
```

`mod.net.on(channel, callback)` 在服务端收到对应频道消息时调用，参数是消息文本和发送者玩家。
同一频道再次注册会替换旧回调；传入 `nil` 可移除回调。`mod.net.send(channel, payload)` 由客机发送到服务端。

`mod.net.mode()` 返回原版网络模式：`0` 单机、`1` 客户端、`2` 服务端。

修改图格后可请求原版同步：

```lua
mod.net.tile_kill(x, y)
mod.net.tile_square(x, y, width, height)
```

服务端负责权威修改世界。收到客机请求后，应先验证发送者和参数，再执行修改。
