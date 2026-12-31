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

`mod.net.on(channel, callback)` 收到频道消息时调用，参数为二进制安全负载和发送者。PE 客机收到服务端回复时，发送者为 `-1`。
同一频道再次注册会替换旧回调；传入 `nil` 可移除回调。`mod.net.send(channel, payload)` 由客机发送到服务端。

`mod.net.mode()` 返回消息收发角色，`0`为单机、`1`为客机、`2`为服务端。自LuaLoader 4.0.20.0和TEFKernel 1.5.7起，Android本机房主（原版`Main.netMode == 3`）也返回`2`，可以接收请求并调用`mod.net.reply`。判断本机是否有可操控的角色时仍需检查原版玩家编号和角色状态。

修改图格后可请求原版同步：

```lua
mod.net.tile_kill(x, y)
mod.net.tile_square(x, y, width, height)
```

服务端负责权威修改世界。收到客机请求后，应先验证发送者和参数，再执行修改。

PE 使用新版内核时，服务端可调用 `mod.net.reply(player, channel, payload)` 向一个已连接客户端回复。发送成功返回 `true`。自TEFKernel 1.5.1与LuaLoader 4.0.6.0起，单条逻辑消息最多2 MiB，超过8192字节由内核自动分片，收齐后才触发一次回调。请两端同步升级。`player` 使用回调提供的玩家索引。
