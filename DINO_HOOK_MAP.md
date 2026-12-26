# 《恐龙快打》（`dino` / `cps2recomp`）C++ Hook 与内存注入接口图谱

> **基准版本**：
> - 上游仓库：`tmcleroy/cps2recomp` @ commit `2fa8b8ea3b95`
> - ROM 集合：`dino`（World 930201，CPS-1 + QSound，`code_end = 0x180000`，16/16 条目 CRC32 全匹配）
> - 所有地址、符号、行号均经本机重编译产物 `work/dino/program.lst`、源码及第 1 关实机内存转储实证核验。

---

## 1. 主循环与函数级 Hook 机制

### 1.1 每帧执行链路（60 Hz / `59.6374 Hz`）

```text
port/frontend_sdl.cpp (RunWindowed 主循环)
  ├─ SDL_PollEvent() + SDL_GetKeyboardState() -> port.pad[0..3]
  ├─ port.Tick()                           [port/main.cpp:2513]
  │    └─ port.RunFrame() -> port.Step()   [port/main.cpp:4697]
  │         1. memcpy(machine->players, players)
  │         2. ApplyBoardOptions(*machine) + ApplyCheats()
  │         3. TheGame().beforeFrame(*machine)      <-- ★ 推荐: on_dino_frame_begin()
  │         4. machine->RunFrame()                  [machine/machine.cpp:212]
  │              └─ 262 条扫描线 RunLine()          [machine/machine.cpp:262]
  │                   • line 240 (kBlankingLine): 触发 VBlank 中断 + LatchObjectsCps1()
  │                   • 每行推进 68000 (768 cyc/line @12MHz) + Z80/QSound (512 cyc/line @8MHz)
  │                   • line 16..239: video.RenderLine(row, out) -> m_picture (384x224 RGBA)
  │         5. TheGame().frame(*machine)            <-- ★ 推荐: on_dino_frame_end()
  └─ Port::Windowed() -> Port::Shown() -> DrawHud() -> Presenter::Show() (SDL3 GPU Vulkan 呈像)
```

### 1.2 68000 PC 函数级 Hook 与 Rewrite 机制

核心声明位于 `runtime/lift.h`，实现位于 `runtime/recomp.cpp`：

| API | 签名与行为 | 静态重编译注意事项 |
| --- | --- | --- |
| `AddHook` | `AddHook(At(0x01405A), "Name", bool (*fn)(M68K &c))` | 当 68k PC 到达该地址时触发；返回 `false` 继续执行原 68k 代码，返回 `true` 接管执行（用 `Return(c)` 模拟 `rts`，或修改 `c.pc` 跳转）。**新增从未注册过的 PC 时必须重新运行 `make GAME=dino gen`（`tools/recomp.py` 会扫描 `games/dino/src/*.cpp` 里的 `AddHook`/`HookAt` 并切分基本块），否则启动时 `CheckHooks()` (`runtime/recomp.cpp:99`) 会报错退出！** |
| `AddWatch` | `AddWatch(addr, "Name", HookFn)` | 仅观察不切分基本块，不改变中断采样点；地址通过 `game.cfg` 的 `watches` 传入。 |
| `Call` / `CallKeeping` | `Call(c, 0x00FFC8)` / `CallKeeping(c, addr, setup)` | 在 Hook 内部安全调用任意已重编译的 68k 原版子程序（`games/dino/src/hook_calls.h` 提供寄存器保存/恢复封装）。 |
| `Ram8/16/32` & `SetRam8/16/32` | `runtime/game.h:392-416` | 大端读写 68k Work RAM (`0xFF0000-0xFFFFFF`) 及 Video RAM (`0x900000-0x92FFFF`)。 |

### 1.3 `on_dino_frame_begin()` / `on_dino_frame_end()` 最佳实践与时序/存档安全

- **注册位置**：`games/dino/src/game.cpp:114-136`（`RegisterGame()`）：
  - `game.beforeFrame`：在 `machine->players` 已写入、本帧 68k 尚未运行前触发。适合采样输入、维护自定义角色状态机、向 RAM 写入 P1 移动/状态同步、设置 `Video` 渲染拦截标记。
  - `game.frame`：在本帧 68k 与视频扫描线结束后触发。适合读取最终帧状态、更新 `SetHud` / `SetBoxes` 与调试日志。
- **不破坏 60 Hz 时序、Run-ahead、Rewind 与即时存档的 3 条铁律**：
  1. **状态持久化**：在 `game.state` (`games/dino/src/game.cpp:134`, `Archive &ar`) 中序列化自定义角色的所有状态变量（位置、动作、帧计数、气槽、飞行道具、搓招环形缓冲），这样 F5/F9 存档、Rewind 倒带与 Run-ahead 回滚后状态 100% 一致。
  2. **一次性副作用隔离**：日志打印、外部音效触发、统计计数器必须包裹在 `if (!RunningAhead())`（`runtime/game.h:290`）内，避免 Run-ahead 推测帧重复触发。
  3. **Hook 内周期计数**：若 `AddHook` 返回 `true` 跳过原版例程，建议按原例程量级补充 `c.cycles += ...`（参考 `games/dino/src/four.cpp`），保持 68k 帧周期分布稳定。

---

## 2. 输入读取与扩展按键（SDL3 + 原版街机输入）

### 2.1 读取原版 P1 街机输入

两层均可直接读取，推荐在 `beforeFrame` 读 `machine.players[0]`（已过 SOCD 清洗与菜单屏蔽）：

- **Toolkit 层**（`machine/machine.h:42-59`，`uint16_t machine.players[0]`，1 表示按下）：
  - `kRight = 1<<0 (0x001)`，`kLeft = 1<<1 (0x002)`，`kDown = 1<<2 (0x004)`，`kUp = 1<<3 (0x008)`
  - `kPunch1 = 1<<4 (0x010)`（`dino` 的 **Attack**），`kPunch2 = 1<<5 (0x020)`（`dino` 的 **Jump**）
  - `kPunch3 = 1<<6 (0x040)`，`kKick1..3 = 1<<7..9`，`kStart = 1<<10 (0x400)`，`kCoin = 1<<11 (0x800)`，`kTag = 1<<12 (0x1000)`
- **68k RAM 层**（`0x000738` 采样硬件 `0x800000`/`0x800018`，`0x018968-0x01898E` 写入 P1 结构体）：
  - `0xFF8016` (`A5+0x16`)：P1 当前帧方向+按键字节（bit 0=右, 1=左, 2=下, 3=上, 4=Attack, 5=Jump）
  - `0xFF801B` (`A5+0x1B`)：P1 上一帧字节；`0xFF801A` (`A5+0x1A`)：Start 字节（bit 0=P1, 1=P2, 2=P3, 3=P4）
  - `0xFFF7A4` (`A5+0x77A4`)：实际游戏消费副本（演示模式下由录屏覆盖）
  - `Player(0)+0xA0`（`0xFFB314`）：本帧按下；`+0xA1`：上帧按下；`+0xA8`：本帧新按下沿（`held & ~prev`）

### 2.2 在 SDL3 层扩展《双截龙》额外按键（重脚 / 超必杀快捷 / 角色切换热键）

- **默认键位冲突预警**（`port/bindings.h:89-93`）：
  `dino` 的 `game.cfg` 定义 `buttons = Attack | Jump`，默认 P1 键盘映射为：
  - 方向键 = 上下左右，**`A` = Attack (`kPunch1`)**，**`S` = Jump (`kPunch2`)**，`1`/`Enter` = Start，`5` = Coin。
  - **注意：`S` 键默认已被 `dino` 绑定为 `Jump`！** 若后续把《双截龙》超必杀快捷绑定到 `S`，必须同步在 `settings.ini` 改绑 Jump（如改成 `K` / `Space`），或改用未占用的键位（例如 `I`=重脚、`U`/`O`/`L`=超必杀快捷、`F8`=角色切换热键）。
- **最干净的 SDL3 采样切入点**：`port/frontend_sdl.cpp:1255-1275`
  ```cpp
  int keyCount = 0;
  const bool *keys = SDL_GetKeyboardState(&keyCount);
  ...
  const bool captured = port.typing || keysAfterChat;
  const bool shortcutAlt = keyboard.ShortcutAlt(SDL_GetModState());
  // 此处 !captured && !shortcutAlt && !port.menu.IsOpen() 下可直接读取任意扩展 SDL_Scancode：
  // 例如 SDL_SCANCODE_I (重脚), SDL_SCANCODE_U/O/S (超必杀), SDL_SCANCODE_F8 (切换 Jimmy/原版角色)
  // 可直接打包进 machine.players[0] 未被 CPS-1 使用的高位 bit (bit 13..15)，或写入自定义全局原子/状态供 beforeFrame 消费。
  ```
  - 说明：`ReadCps1()` (`machine/machine.cpp:1005-1025`) 仅读取 `players[0]` 的低 7 位（`p & 0x7F`）及 `kStart`/`kCoin`，**`bit 6..9`（`kPunch3`/`kKick1..3`）与 `bit 13..15` 均不送入 `dino` 68k 逻辑**，可零副作用复用为《双截龙》扩展按钮并自动兼容录像/回滚结构！

---

## 3. P1 玩家实体 68k RAM 结构体布局

`dino` 的全局基址寄存器固定为 `A5 = 0xFF8000`（`games/dino/src/dino.h:14`）。

### 3.1 槽位基址与步长

- 玩家数组基址：`kPlayer = 0xFFB274`（`A5 + 0x3274`），单槽位步长：`kPlayerSize = 0x180`（384 字节）。
  - **P1**：`0xFFB274`
  - **P2**：`0xFFB3F4`
  - **P3**：`0xFFB574`
  - **P4**（仅 `cps2recomp` 四人模式扩展，`games/dino/src/four.h:15`）：`0xFFF800`
- 镜头结构体基址：`kCamera = 0xFF873C`（`A5 + 0x073C`，`games/dino/src/viewer.cpp:25`）：
  - `camX`（镜头左边缘世界 X）：`0xFF8744` (`int16_t`，`kCamera + 0x08`)
  - `camY`（镜头基准世界 Y/纵深）：`0xFF8748` (`int16_t`，`kCamera + 0x0C`)
  - 关卡分幕编号 `part`：`0xFF8786` (`uint8_t`，`kCamera + 0x4A`)

### 3.2 P1 关键字段偏移表（全部经源码 + `program.lst` + Stage 1 实机转储验证）

| 偏移 | P1 绝对地址 | 类型（大端） | 字段含义与实测说明 | 源码 / 反汇编依据 |
| --- | --- | --- | --- | --- |
| `+0x00` | `0xFFB274` | `uint8_t` | `inPlay`：`0`=未参战，`1`=正常游玩，`2`=受击/被抓/出场无敌态 | `dino.h:54`, `018A1A`, `011682` |
| `+0x02` | `0xFFB276` | `uint8_t` | `playerSlot`：玩家槽号（`0`=P1, `1`=P2, `2`=P3, `3`=P4） | `four.cpp:35`, `018970` |
| `+0x03` | `0xFFB277` | `uint8_t` | `character`：`0`=Jack, `1`=Mustapha, `2`=Hannah, `3`=Mess | `dino.h:55`, `viewer.cpp:192` |
| `+0x04` | `0xFFB278` | `uint32_t` | `state32`（4 字节分层状态机：`+04` 主状态, `+05` 子状态, `+06` 动作/反应, `+07` 步骤）：`0x02000000` 站立、`0x02000002` 行走、`0x0202xxxx` 受击、`0x0204xxxx` 抓取、`0x0206xxxx` 被抓 | `viewer.cpp:331`, `018A30`, `011688` |
| `+0x08` | `0xFFB27C` | `int16_t` (+`0x0A` 小数) | **世界横坐标 `X`**（实机第 1 关屋顶实测 `1015 ~ 1300`） | `dino.h:57`, `014258` |
| `+0x0C` | `0xFFB280` | `int16_t` (+`0x0E` 小数) | **高度 / 跳跃海拔 `H`（Y 高度）**：地面为 `0`，起跳为正（实机跳踢实测 `H=47..62`） | `01425C`, `014F08`, `hello_hook` 实测 |
| `+0x10` | `0xFFB284` | `int16_t` (+`0x12` 小数) | **地面纵深 `Z`**（`dino.h` 称 `kY`；值越大越靠画面上方，第 1 关屋顶实测 `296`） | `dino.h:58`, `014260`, `0049DA` |
| `+0x24` | `0xFFB298` | `uint8_t` | **朝向 `facing`**：`0`=面朝左，`1`=面朝右（与 `010AC4-010AEA` 及实机画面一致） | `010AEA`, `012954`, 实机转储 |
| `+0x25` | `0xFFB299` | `uint8_t` | 绘制标志位：bit 0=隐藏主精灵/跳过图片更新，bit 3=不入排序表，bit 4=隐藏脚底影子 | `014226`, `014ED6`, `018A60` |
| `+0x28` | `0xFFB29C` | `uint32_t` | 当前动画帧表 ROM 指针（每帧 12 字节）；`+0x2C` 帧时间长字（`+0x2F` 剩余帧数）；`+0x4C` 图片指针 | `viewer.cpp:200-238`, `014230` |
| `+0x2E` | `0xFFB2A2` | `uint8_t` | 交互分组：`0x0C`=抓人中，`0x0E`=被抓取/拘束中 | `0108C8`, `0108DE`, `four.cpp:240` |
| `+0x44` | `0xFFB2B8` | `uint32_t` | 碰撞箱表 ROM 基址（每箱 12 字节）；`+0x48` 受击箱索引，`+0x49` 攻击箱索引（写 `0` 可屏蔽原版攻击判定），`+0x4A` 多箱标志 | `0128F8-01292E`, `010988` |
| `+0x4E` | `0xFFB2C2` | `uint8_t` | 影子尺寸类型（高位 bit 7=1 跳过影子绘制） | `014F28` |
| `+0x51` | `0xFFB2C5` | `uint8_t` | 滞空/跳跃标志（`!=0` 表示在空中） | `four_script.cpp:95`, `010864` |
| `+0x54` / `+0x56` | `0xFFB2C8` | `int16_t` × 2 | 地面海拔基值 `+0x54` 与坡度偏移 `+0x56`（用于影子落点与镜头高度） | `014EE0`, `four_play.cpp:21` |
| `+0x58` / `+0x59` / `+0x5E` | `0xFFB2CC` | `uint8_t` | `+0x58` 当前招式攻击表索引，`+0x59` 命中顿帧计时，`+0x5E` 攻击命中批次 ID（防同一招每帧重复判伤） | `010A44`, `010A86`, `0109CA` |
| `+0x6C` (`+0x6D`) | `0xFFB2E0` (`E1`) | `uint16_t` (`uint8_t`) | **血量 `HP`**（满血 `0x0064 = 100`，`+0x6E` 为受击前旧血量） | `dino.h:61`, `0116C2-0116DA` |
| `+0xA0`/`+0xA1`/`+0xA8` | `0xFFB314` | `uint8_t` | 当前帧输入 / 上帧输入 / 上升沿触发字节 | `018968-01898E` |
| `+0xA2` | `0xFFB316` | `uint8_t` | 参战流程状态：`0`=未参战, `4`=选人中, `6`=游玩中, `8`=续关倒计时, `0xA/0xC`=结束 | `four.h:39` |
| `+0xA3` | `0xFFB317` | `uint8_t` | 剩余命数（当前命以外） | `dino.h:63` |
| `+0xB4` / `+0xB6` | `0xFFB328` | `uint16_t` × 2 | **持械/特殊状态**：`+0xB4 != 0` 持有武器；`+0xB6` 武器/载具子状态（如 `0x020A` 驾驶/特殊态） | `four_tag.cpp:173`, `four_play.cpp:253` |
| `+0xEC` / `+0xF0` / `+0xF6` | `0xFFB360` | `uint16_t`/`uint8_t` | 无敌/起身保护计时：`+0xEC` 倒计时归零后恢复 `+0x00=1` (`018A0A-018A1A`)；`+0xF0` 抓投保护 (`01083A`)；`+0xF6` 受击后保底计时 (`0116DE`) | `018A0A`, `01083A`, `0116DE` |
| `+0x100` | `0xFFB374` | `uint32_t` | 4 字节 BCD 分数（副本在 `+0x110`） | `dino.h:64`, `four_play.cpp:122` |
| `+0x11A` | `0xFFB38E` | `uint8_t` | **开车/乘车隐藏标志**：`1`=处于凯迪拉克车内（屏蔽玩家输入 `0189EE`，第 2/3 关开车段） | `0189EE`, `four_script.cpp:225` |

### 3.3 全局关卡与过场状态字段

| 地址 | 类型 | 含义 |
| --- | --- | --- |
| `0xFF84D0` (`A5+0x4D0`) | `uint8_t` | `kStep`：`0`=演示/标题, `4`=开局选人, `8`=关卡地图过场, `0x0C`=正式关卡游玩, `0x10/14/18`=Game Over, `0x1C`=过关结算 |
| `0xFF84D8` (`A5+0x4D8`) | `uint8_t` | 过场剧情标志（bit 0 = 1 时处于关卡剧情动画，参考 `09E38C`） |
| `0xFF84D9` (`A5+0x4D9`) | `uint8_t` | `kStage`：当前关卡号 `0..7`（对应 Episode 1 ~ 8） |
| `0xFF84DD` (`A5+0x4DD`) | `uint8_t` | 剧情强制自动行走掩码（bit 0 = P1 受脚本接管行走，`0189CE`） |

### 3.4 实测世界坐标 → 屏幕像素坐标转换公式（已在 `04_stage1_hello_hook_overlay.png` 与 `05_stage1_hello_hook_combat.png` 视觉验证）

由 `014258..01427A`（精灵绘制）与 `viewer.cpp:326` 推导并实机验证：

```cpp
int16_t worldX = static_cast<int16_t>(Ram16(entity + 0x08));
int16_t height = static_cast<int16_t>(Ram16(entity + 0x0C)); // 0=地面, >0=离地高度
int16_t depthZ = static_cast<int16_t>(Ram16(entity + 0x10)); // 越大越靠画面上方
int16_t camX   = static_cast<int16_t>(Ram16(0xFF8744));
int16_t camY   = static_cast<int16_t>(Ram16(0xFF8748));

int screenX = worldX - camX;                       // 0..383 (CPS-1 帧缓冲像素 X)
int screenY = 239 - (depthZ + height - camY);      // 0..223 (脚底锚点像素 Y；空中时随 height 上移)
```

---

## 4. 敌人与可破坏道具实体数组布局 & 最小判伤/击倒/HUD 方案

### 4.1 全部 5 个非玩家实体池（`0x004C1A..0x004CEC` 初始化，`0x0233CE..0x0237E4` 更新）

| 池名 | RAM 基址 | 步长 | 槽位数 | 地址范围 | 每帧更新例程 | 用途与实机验证样本 |
| --- | --- | --- | --- | --- | --- | --- |
| **Pool 4（敌人主池 ★）** | **`0xFFC8F4`** (`A5+0x48F4`) | **`0xE0`** | **24 (`0x18`)** | `0xFFC8F4..0xFFDFB3` | `0x023420` / `0x02345E` | 所有杂兵、恐龙、Boss（实机 frame 1265 槽 17 `0xFFD7D4`: Ferris, `X=1176 H=0 Z=315 HP=44 +20=0x0008`） |
| **Pool 1（可破坏道具池 ★）** | **`0xFF8874`** (`A5+0x0874`) | **`0xC0`** | **24 (`0x18`)** | `0xFF8874..0xFF9A73` | `0x0233CE` / `0x0233E2` | 油桶、木箱、轮胎等可破坏场景道具（实机 frame 1265 槽 23 `0xFF99B4`: 橙色油桶, `X=1440 H=0 Z=335 HP=4 +20=0x0014`） |
| Pool 2（特效/飞行物） | `0xFF9A74` (`A5+0x1A74`) | `0x80` | 48 (`0x30`) | `0xFF9A74..0xFFB273` | `0x0237B2` / `0x0237D8` | 打击火花、碎片、子弹、爆炸等小对象 |
| Pool 3（武器/掉落/场景控） | `0xFFB6F4` (`A5+0x36F4`) | `0xC0` | 24 (`0x18`) | `0xFFB6F4..0xFFC8F3` | `0x023604` / `0x023620` | 地面武器、回血食物、刷怪触发器、凯迪拉克等 |
| Pool 5（辅助对象） | `0xFFDDF4` (`A5+0x5DF4`) | `0x80` | 16 (`0x10`) | `0xFFDDF4..0xFFE5F3` | — | 辅助槽位（空闲栈 `0x6718(a5)`） |

> 快捷活动指针表（每帧由 `0x004BC0-0x004C18` 维护，也可直接遍历 24 槽位判断 `Ram8(slot) != 0`）：
> - 活跃敌人列表：数量 `Ram16(0xFFE71E)`，16 位低地址数组首址 `0xFF0000 | Ram16(0xFFE726)`
> - 活跃道具列表：数量 `Ram16(0xFFE71C)`，16 位低地址数组首址 `0xFF0000 | Ram16(0xFFE724)`

### 4.2 敌人/道具单槽关键字段

| 偏移 | 类型 | 含义 |
| --- | --- | --- |
| `+0x00` | `uint8_t` | `active`：`0`=空槽，`1`=可交互/存活，`2`=受击态/出场/无敌态 |
| `+0x02` | `uint8_t` | 最后攻击者玩家槽号（`0`=P1，决定敌人血条显示在谁的 HUD 下方） |
| `+0x03` | `uint8_t` | 敌人头像/种类显示 ID（被 `0x016B36` 读取写入 HUD 队列） |
| `+0x04..+0x07` | `uint32_t` | 状态机：`0x02020000` 为敌人受击态（`+0x06` 反应码，`+0x07=0` 初始化步）；道具受击态为 `0x04000000` |
| `+0x08 / +0x0C / +0x10` | `int16_t` × 3 | 世界 `X` / 离地高度 `H` / 地面纵深 `Z` |
| `+0x20` | `uint16_t` | 实体类型分发表索引（步长 4，决定 AI 类，如 `0x0008`=Ferris，`0x0014`=油桶） |
| `+0x24` | `uint8_t` | 朝向（`0`=左, `1`=右） |
| `+0x44 / +0x48 / +0x4A` | `uint32_t`/`uint8_t` | **碰撞箱体积**：`0x0128F8-0x0129A6` 从 `ROM[Ram32(e+0x44) + Ram8(e+0x48)*12]` 读取 6 个 `int16_t`：`{zOff, zHalf, xOff, xWidth, hOff, hHeight}`（`facing!=0` 时 `xOff = -xOff - xWidth`） |
| `+0x51` | `uint8_t` | 是否滞空（`!=0` 时任何命中直接触发击倒 `02A656`） |
| `+0x59` | `uint8_t` | 受击顿帧/硬直倒计时（`02A676` 每帧减 1） |
| `+0x5E` | `uint8_t` | 上次命中批次 ID（防同一招重复伤害） |
| `+0x68` | `uint16_t` | 攻击者实体低 16 位指针（P1=`0xB274`） |
| `+0x6A / +0x6C / +0x6E` | `uint16_t` × 3 | **最大血量 `+0x6A`** / **当前血量 `+0x6C`** / **受击前血量 `+0x6E`**（HUD 扣血红条用） |
| `+0x78` | `uint8_t` | **韧性/晕眩槽**：归零时即使轻击也会强制进入击倒（`02A64E`） |
| `+0x7A / +0x7B` | `uint8_t` × 2 | `+0x7A` 击中子标记清零；`+0x7B` 反应类型备份（与 `+0x06` 一致） |

### 4.3 给敌人造成伤害 / 硬直 / 击倒 + 刷新敌人血条 + 触发音效的【最小可行方案】

反汇编 `0x0109C2..0x010B38`（玩家击中敌人）、`0x010D4A..0x010DCA`（玩家击中道具）及 `0x02A640..0x02A710`（敌人受击状态机）证实：

- **最简且 100% 稳定方案：直接写敌人受击字段 + 写 68k 音效队列（无需伪造原版 `a4` 攻击表即可精确控制任意伤害/硬直/击倒！）**
- 当自定义角色攻击框命中 Pool 4 敌人 `e`（且 `Ram8(e) == 1`、`Ram8(e+0x48) != 0`、`Ram16(e+0x6C) > 0`）时执行：

```cpp
// 1. 写入攻击者归属与反多段标记（决定敌人血条挂在 P1 栏位下）
SetRam8(e + 0x5E, attackHitId);
SetRam8(e + 0x02, 0);                      // 0 = P1
SetRam16(e + 0x68, 0xB274);                // Player(0) 低 16 位地址

// 2. 切换至原版敌人受击状态机 (02A640+)
//    reaction: 0x00=轻硬直, 0x02=重硬直, 0x04=常规击倒击飞, 0x06=强力击飞(Jack 末段连招), 0x10/0x12=上挑/特殊受击
SetRam8(e + 0x00, 2);                      // 标记本帧进入受击态
SetRam32(e + 0x04, 0x02020000u | (uint32_t(reaction) << 8)); // +04=2, +05=2, +06=reaction, +07=0
SetRam8(e + 0x7A, 0);
SetRam8(e + 0x7B, reaction);

// 3. 扣血 + 韧性 + 硬直顿帧 + 朝向（受击者面朝攻击者，击飞自然背向攻击者）
uint16_t oldHp = Ram16(e + 0x6C);
uint16_t newHp = oldHp > dmg ? static_cast<uint16_t>(oldHp - dmg) : 0;
SetRam16(e + 0x6E, oldHp);                 // ★ HUD 红条动画的扣血前参考值
SetRam16(e + 0x6C, newHp);
uint8_t oldPoise = Ram8(e + 0x78);
SetRam8(e + 0x78, oldPoise > stun ? static_cast<uint8_t>(oldPoise - stun) : 0);
SetRam8(e + 0x59, hitstopFrames);          // 如轻击 6~8, 重击 9~13
SetRam8(e + 0x24, attackerX > static_cast<int16_t>(Ram16(e + 0x08)) ? 1 : 0);
SetRam8(e + 0x9A, 0);

// 4. 自动刷新屏幕上方敌人血条：
//    ★ 无需手写 HUD 显存！因为 +07=0，下一帧敌人自身状态机 (02A660/02A6A2/02A6E4) 会自动调用
//    jsr $016B36，把 (portrait=+03, maxHP=+6A, oldHP=+6E, newHP=+6C, ptr=e) 压入 P1 的敌人血条队列 A5+6BDE！
//    如需立即在同帧强制入队（或对非通用杂兵保底），可 CallKeeping(c, 0x016B36, [&]{ c.a[6] = e; c.d[0] = 0; });

// 5. 触发打击音效（见第 6 节，向 0xFF803A 队列写入 sfxId 如 0x39/0x3A/0x3B）
// 6. 可选：加分 CallKeeping(c, 0x00FFC8, [&]{ c.a[2]=Player(0); c.d[0]=0x14; });
//    以及刷出原版 Capcom 打击火花 CallKeeping(c, 0x012720, [&]{ c.a[2]=Player(0); c.a[3]=e; c.d[5]=sparkId; });
```

- **破坏油桶/木箱（Pool 1 `0xFF8874`，步长 `0xC0`，参考 `0x010D52..0x010DC6`）**：
  - 仅需写 `e+0x5E = hitId`、`e+0x02 = 0`、`e+0x04 = 0x04000000`（32 位）、`e+0x7A = 0`、`e+0x68 = 0xB274`、`e+0x6E = oldHp`、`e+0x6C = newHp`、`e+0x59 = hitstop`，油桶会自动破裂并掉落原版食物/武器！
- **屏蔽原版 Jack 攻击判定**：当由自定义角色控制战斗时，在 `beforeFrame`（或 Hook `0x0109C2` / `0x010D4A`）把 `SetRam8(Player(0) + 0x49, 0)`，原版 Jack 招式不会产生幽灵判定，而敌人攻击打中 P1（`0x011652`）可按需放行或转给自定义受击状态机。

---

## 5. 渲染层拦截与 32 位 RGBA 自定义精灵叠加（含精确 Z 深度遮挡）

### 5.1 隐藏原版 P1 身体精灵、同时完整保留脚底影子

反汇编 `0x013FB0..0x01409C` 证实 `dino` 的 OBJ 绘制严格分为**两趟**：
1. **身体精灵趟（`0x01404A..0x014060`）**：按 Z 排序结果，对每个实体调用 `0x01405A: bsr $0141F8`（`A0` = 实体 RAM 地址，`A4` = 当前 CPS-1 VRAM OBJ 表写入指针，位于 `0x900000` 或 `0x904000`）。
2. **脚底影子趟（`0x014064: jsr $014EC0`）**：在所有身体精灵写完之后，**单独重走一遍排序表**绘制全部实体的地面影子！

**结论（零副作用隐藏方案）**：
- 在 `0x01405A` 注册 `AddHook(At(0x01405A), "HideP1Body", ...)`：
  - 当启用自定义角色、且 `(c.a[0] & 0xFFFF) == (Player(0) & 0xFFFF)`、且非开车/选人阶段（`Ram8(0xFF84D0) == 0x0C && Ram8(Player(0) + 0x11A) == 0`）时：
    - 记录本帧 P1 在 CPS-1 OBJ 列表中的精确切分槽位索引：`g_p1ObjSplitIndex = ((c.a[4] & 0xFFFF) - objListBase) / 8`（`objListBase = Ram16(0xFFE9B4) ? 0x0000 : 0x4000`）。
    - 设置 `c.pc = At(0x01405E); return true;` 直接跳过 `0x0141F8`。
  - **效果**：原版 Jack 身体精灵彻底消失，而 `0x014EC0` 照常运行，原版脚底黑影 100% 留在 Jimmy 脚下且自动跟随坡度与跳跃高度！

### 5.2 `dino` 的 OBJ 精灵 Z 深度排序机制

- **入队（`0x0049D4..0x0049E2`）**：每个可见实体向 `0xFFE9B0` (`A5+0x69B0`) 向下压入 1 个 32 位键：
  `entry32 = (uint32_t(Ram16(entity + 0x10)) << 16) | (entity & 0xFFFF)`（高 16 位就是地面纵深 `Z`！）。数量存在 `Ram16(0xFFE7C0)`。
- **排序（`0x014002..0x01403E`）**：冒泡排序为升序后，由 `0x014054` 逆序弹出——**`Z` 越小（越靠画面下方/越近镜头）的实体越先写入 CPS-1 OBJ 表（槽位号越小）**。
- **CPS-1 渲染顺序（`video/video.cpp:328-376`, `Video::DrawObjectsCps1`）**：从槽位 `0` 到 `m_lastObject` **由前向后绘制**，`claimed[px]` 先占先得，同时尊重前景卷轴高优先级掩码 `high[px]`。

### 5.3 32 位 RGBA 自定义精灵（Jimmy 45 色 PNG + 气功波 + Charge HUD）叠加与 Z 遮挡落地方案

`cps2recomp` 默认渲染管线为：**CPU `Video::RenderLineCps1`（`384×224` 32 位 ABGR/RGBA）→ `Port::Shown()` 叠加 HUD → `Presenter::Show()` 上传至 SDL3 GPU Vulkan/D3D12 纹理并按 4:3 Sharp/Smooth 呈像**（`display_drawn` 默认选择 `0 = The CPU`，见 `port/main.cpp:1254`）。

推荐采用**双通道清晰分层**，兼顾像素级 Z 遮挡与高清 HUD：

1. **游戏世界内 32 位 RGBA 精灵（Jimmy 角色 + 气功波 + 特效）—— 精确 Z 深度切分合成（首选）**：
   - **切入点**：`video/video.cpp:328-425`（`Video::RenderLineCps1` 与 `Video::DrawObjectsCps1`）。
   - **实现步骤**（仅需在 `Video` 增加约 30 行通用回调 `customSprites`，不污染 68k 逻辑）：
     1. 帧开始前（`beforeFrame` 或 `0x01405A`），通过 `0x01405A` 采集 P1 的 `splitIndex`（以及任意自定义飞行道具按自身 `Z` 对比排序表 `0xFFE9B0` 算出的 `splitIndex`），将待绘制的 32 位 RGBA 精灵列表按 `splitIndex` 挂到 `machine.video`。
     2. 在 `Video::DrawObjectsCps1` 扫描线循环内，将 CPS-1 OBJ 分成两段，或在 `RenderLineCps1` 渲染出 `out[x]`（32 位 RGB）的同时保留 `objFrontMask[x]`（槽位 `< splitIndex` 的前景 OBJ 是否已覆盖该像素）与 `high[x]`（前景卷轴高优先级遮挡掩码）：
        - 对自定义 32 位 RGBA 精灵的每个不透明/半透明像素 `(px, line)`：仅当 `!high[px]` 且未被更靠前的 OBJ（`slot < sprite.splitIndex`）覆盖时，做标准 Alpha 混合写入 `out[px]`！
        - Scroll 1（顶部血条、分数、对话文字层）在 `RenderLineCps1` 中位于 OBJ 层之上，**自动覆盖在 Jimmy 之上**，不会穿帮！
     3. **附带红利**：因为直接合进 `Machine::Picture()`，所以 SDL3 GPU 呈像（`Presenter::Show`）、RetroArch CRT 着色器、F12 截图、MP4 录屏、Zoom 缩放全部自动生效！
     - *（备选注意：若用户手动切换到 `--video gpu` / `display_drawn=1`，可临时对启用自定义精灵的帧回退 CPU 路径，或将同样的 `splitIndex` 拆分为 `GpuPicture` 内的 2 个深度贴图 pass；默认 `display_drawn=0` 下已全程走 SDL3 GPU 呈像，实测帧率 >550 FPS，无性能瓶颈。）*

2. **顶层 HUD 叠加（底部 Charge 气槽 / 搓招显示 / 调试面板）**：
   - **原生分辨率（384×224）**：直接在 `games/dino/src/game.cpp` 通过 `SetHud()` / `SetBoxes()`（已在本次 `Hello Hook` 中验证打通），或在 `port/main.cpp:2898`（`Port::Overlays`）做 32 位 RGBA 图像块 Alpha 混合。
   - **窗口高清分辨率（如 896×672 / 1080p）**：通过 `Presenter::SetOverlay()`（`port/present.h:106`），由 SDL3 GPU `m_overlayPipeline`（预乘 Alpha 全屏混合管线）直接叠加高清 HUD 纹理。

---

## 6. 音效触发接口（QSound 68k→Z80 队列 & 外部音效混音）

### 6.1 触发原版 `dino` QSound 打击/击倒音效（零延迟、走原版 Z80+QSound 管线）

反汇编 `0x000610..0x0006BE`（VBlank 消费）与 `0x00962A..0x0096A8`（入队）已完全摸清 `dino` 的 68k→Z80 音效队列：

- **环形队列位置**：`0xFF803A`（`A5+0x3A`），共 **64 槽 × 16 字节**（总长 `0x400` 字节，偏移掩码 `& 0x3F0`）。
- **写指针 / 读指针**：`writeIdx = Ram16(0xFF8034)`（`A5+0x34`），`readIdx = Ram16(0xFF8036)`（`A5+0x36`）。
- **VBlank 硬件映射**：每次 VBlank，`0x000610` 检查 `soundRam[0x00F] == 0xFF`（即 `0xF1801F == 0xFF`）后，取出 16 字节槽位写入 QSound 共享内存 `0xF18000..0xF1801F`，并写 `0xF1801F = 0` 触发 Z80 驱动播放。
- **C++ 直接入队触发任意原版音效（推荐）**：
  ```cpp
  // sfxId: 16 位编号；pan: 0x00(左)..0x10(中)..0x20(右)
  void EnqueueDinoSfx(uint16_t sfxId, uint8_t pan = 0x10) {
      uint16_t w = Ram16(0xFF8034);
      uint16_t next = static_cast<uint16_t>((w + 0x10) & 0x3F0);
      if (next == Ram16(0xFF8036)) return; // 队列满
      uint32_t slot = 0xFF803A + w;
      SetRam16(slot + 0, sfxId);
      SetRam32(slot + 2, 0x00032000u | pan); // 优先级/通道 + 声像 (参考 009646-009678)
      SetRam32(slot + 6, 0x15000000u);       // 默认音量/包络参数 (参考 00967C)
      SetRam16(0xFF8034, next);
  }
  ```
- **已核实的原版打击音效 ID（`0x0096AA` 表，每组交替双采样防机械感）**：
  - 轻击命中：`0x39` / `0xA9`（`0x00962A` 参数 `d0 = 0x03`）
  - 中击命中：`0x3A` / `0xAA`（`d0 = 0x06`）
  - 重击 / 击倒命中：`0x3B` / `0xAB`（`d0 = 0x09`）
  - 利器 / 斩击命中：`0x63` / `0xE2`（`d0 = 0x0C`），重斩 `0x46` / `0xBC`（`d0 = 0x15`）
  - 若在 68k Hook 内，也可直接调用原版 `0x00962A`（自动根据实体 `X - camX` 查 `0x00A66A` 表做立体声左右声像定位）。
- **底层直写接口（备用）**：`machine.LeaveSoundRequest(const uint8_t req[16])`（`machine/machine.cpp:1289`），但需避让游戏自身队列，优先推荐写 `0xFF803A` 环。

### 6.2 混入外部《双截龙》音效 / 语音（SDL3 音频层）

- **切入点**：`port/frontend_sdl.cpp:1810-1890`。
- **方案 A（推荐，独立混音零重采样干扰）**：仿照 `frontend_sdl.cpp:1849` 的 `music` 流，创建一个独立 `SDL_AudioStream`（44.1 kHz / 48 kHz 立体声）绑定默认播放设备，在 `!RunningAhead()` 时推送解码后的双截龙招式语音/气功波 WAV PCM，由 SDL3 自动混音并与原版 QSound 并行播放。
- **方案 B（同步进录屏 MP4）**：若需要 MP4 录像同时收录外部音效，在 `frontend_sdl.cpp:1833` `SDL_PutAudioStreamData(audio, ...)` 前，将重采样到 `QSound::kSampleRate (24038 Hz)` 的 `int16_t` 立体声样本饱和累加到 `port.machine->audio` 即可。

---

## 7. 本阶段“Hello Hook”冒烟验证记录

- **改动位置**：`games/dino/src/game.cpp`（分支 `hello-hook-smoke`，新增可选特性 `hello_hook`，默认关闭，零侵入原版游玩）。
- **启用方式**：命令行追加 `--features hello_hook`（或在游戏内菜单 `Esc -> Game -> Hello Hook HUD` 开关）；设置环境变量 `CPS2RECOMP_HELLO_HOOK_LOG=1` 可向 `stderr` 打印每 30 帧的实测遥测。
- **验证结论**：
  - 增量编译耗时：**3.5 秒**（`ninja -C build/dino dino`）。
  - 实机画面（`reports/04_stage1_hello_hook_overlay.png` 与 `reports/05_stage1_hello_hook_combat.png`）已目视确认：左下角自定义青色半透明框 + `HOOK P1 X:1079 H:62 Z:296 HP:100 E:0` / `HOOK P1 X:1203 H:0 Z:296 HP:100 E:2` 实时显示，且脚底绿色追踪框在地面 (`H=0`) 与空中跳踢 (`H=62`) 均精确锚定 Jack 脚底，全链路 100% 打通。
