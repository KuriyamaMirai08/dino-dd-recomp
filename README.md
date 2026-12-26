# 恐龙快打 × 双截龙（原生 C++ 静态重编译 · PC / Android 跨平台联机版）

[![License: GPL-3.0](https://img.shields.io/badge/license-GPL--3.0-blue)](LICENSE)

> **Upstream / 上游项目致谢**：本项目基于开源项目 [**`tmcleroy/cps2recomp`**](https://github.com/tmcleroy/cps2recomp)（GPL-3.0）二次开发，完整保留其 CPS-1 / CPS-2 原生静态重编译框架与回滚联机架构。  
> **English Summary**: A GPL-3.0 fork of `tmcleroy/cps2recomp` that injects all 12 fighters from *Double Dragon* (Neo Geo, 1995) into the statically recompiled native C++ port of *Cadillacs and Dinosaurs* (`dino`), adding Simplified Chinese menus (open-source SIL OFL-1.1 **Fusion Pixel 12px** font), 1P–3P co-op, and PC ↔ Android cross-platform rollback netplay. **Zero ROMs, sprites, audio, or proprietary fonts are included** — follow the 5 steps below with your own legally owned `dino.zip` and `doubledr.zip` to reproduce the exact same build locally.

---

## 合规与免责声明（必读）

**本仓库不包含任何受版权保护的游戏资产**：
- ❌ 不包含任何街机 ROM（`dino.zip`、`doubledr.zip` 等）、加密密钥或 BIOS
- ❌ 不包含任何提取后的精灵贴图、头像、语音/音效包（`.pack` / `.png` / `.wav`）
- ❌ 不包含任何商业字体（简体中文点阵字库已替换为开源 **SIL OFL-1.1** 的 [Fusion Pixel 12px](https://github.com/TakWolf/fusion-pixel-font)，详见 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)）
- ✅ 仅提供 **纯源码、声明式角色配置（`fighters/*.json`）、纯 Python 离线解包与构建脚本、编译/联机教程**

你需要自备合法拥有的街机 ROM 集合，按照下文教程在**你自己的电脑上**完成提取与编译。只要使用同一套标准 ROM，本仓库的确定性构建管线生成的 25 个 `.pack` 资源包与原版实测版本 **SHA-256 比特级完全一致**，生成的 PC 与 Android 版本可直接跨平台联机（协议版本 `32`，联机签名 `ddc9a897`）。

---

## 核心功能亮点

1. **原版《恐龙快打》100% 完整保留**：全部 8 关流程、恐龙 / 杂兵 / Boss、油桶与道具拾取、冷热兵器、QSound 原版音乐音效全部原生 C++ 运行，并可随时按 **`F8`** 一键切回原版 4 名主角。
2. **《双截龙》（Neo Geo 1995）全 12 名角色完整融合**：
   - Billy、Jimmy（含 **Dragon Billy / Dragon Jimmy** 双龙变身形态）、Marian、Abobo、Amon、Eddie、Rebecca、Dulton、Cheng-Fu、Burnov、Duke、Shuko 全 12 人解锁
   - 原版 6×2 选人界面、左上角头像/名字、过关结算头像、阵亡续币切换角色
   - 四键普攻（轻/中/重/特重，含蹲姿 4 键与扫堂腿）、6 帧原像素冲刺跑、安全抓取与投掷、76 招原版必杀/超必杀（支持搓招与 `G`/`H` 一键简易施法）、终结技期间真无敌
   - 从自备 `doubledr.zip` 直接解码的 191 条 YM2610 ADPCM-A 原版角色语音与旁白报幕
3. **完整简体中文界面**：基于开源 SIL OFL-1.1 **Fusion Pixel 12px** 点阵字体生成内置字模，暂停菜单（`Esc`）与联机界面零乱码。
4. **PC ↔ Android 跨平台 2P / 3P 回滚联机**：
   - 支持 **六位房间码异地联机**（自动 UDP 穿洞 + TURN 中继兜底）与 **同局域网自动发现 / IP 直连**
   - 内置 Windows 中文图形化联机启动器（`play_dino_online.bat`），游戏内按 `Esc` → **`联机`** 也可随时开房或加入
   - 已修复 Windows Hyper-V/WSL2 占用 7845 UDP 端口自动换端口、以及多路径握手并发误踢问题

---

## 从零复现教程（5 步还原完整游戏）

### 第 1 步：准备环境与自备 ROM

#### 1.1 克隆仓库
```sh
git clone https://github.com/KuriyamaMirai08/dino-dd-recomp.git
cd dino-dd-recomp
```

#### 1.2 准备你的合法 ROM 文件（放入 `rom/` 目录，已被 `.gitignore` 忽略）

将以下两份标准 MAME 非合并（Non-Merged）ROM 压缩包放入仓库根目录下的 `rom/` 文件夹：

| 本地路径 | 对应街机基板 | 说明与校验 |
| :--- | :--- | :--- |
| `rom/dino.zip`（或解压至 `rom/dino/`） | Capcom CPS-1 + QSound | *Cadillacs and Dinosaurs*（`dino`，World 930201），16 个文件 CRC32 清单见 [`games/dino/game.cfg`](games/dino/game.cfg) 与 [`dat/cps2recomp.dat`](dat/cps2recomp.dat) |
| `rom/doubledr.zip` | SNK Neo Geo MVS/AES（NGH-082） | *Double Dragon*（`doubledr`，1995 Technōs），需包含 `082-p1.p1`、`082-c1.c1`~`082-c8.c8`、`082-m1.m1`、`082-v1.v1`、`082-v2.v2` |

> 本项目不提供任何 ROM 获取渠道，请自行使用合法备份并使用 `clrmamepro` / `ROMVault` 核对校验和。

---

### 第 2 步：一键从 `doubledr.zip` 提取并生成全部双截龙素材包（约 15 秒）

安装 Python 3（3.10+）以及依赖库 `numpy` 和 `pillow`：

```sh
pip install numpy pillow
```

运行一键构建脚本（自动调用纯 Python 解包器 [`tools/extract_dd_rom.py`](tools/extract_dd_rom.py) 解析 `doubledr.zip` 的 68k 精灵表、调色板、C-ROM 图块、判定框与 YM2610 ADPCM-A 语音）：

```sh
python tools/build_dd_roster.py --dd-rom rom/doubledr.zip
```

执行完成后会在本地自动生成（均在 `.gitignore` 中，不会被提交到 Git）：
- `work/dd_art/` — 本地解包缓存（14 形态 2,635 帧角色动画 + 318 帧共享特效 + 头像与选人 UI）
- `assets/fighters/<id>.pack`（12 个 `DDF2` 精灵包）与 `assets/fighters/<id>_voice.pack`（12 个 `JVX1` 语音包）
- `assets/dd_select.pack`（`DDS1` 选人界面资源包）
- `games/dino/src/dd_roster_generated.h`（12 角色数据表，与仓库内置版本完全一致）

> 如需重新生成简体中文点阵字库 `recomp-common/cjk_zh.inc`（仓库已自带基于 Fusion Pixel 12px OFL-1.1 生成的版本，通常无需重跑）：
> ```sh
> python tools/build_zh_font.py --download
> ```

---

### 第 3 步：在 Windows 编译 PC 版并启动游玩

Windows 推荐使用 **MSYS2 UCRT64** 工具链（详尽的多平台编译说明也可参阅上游 [`docs/BUILDING.md`](docs/BUILDING.md)）：

#### 3.1 安装 MSYS2 与编译依赖
1. 安装 [MSYS2](https://www.msys2.org/)，打开 **`MSYS2 UCRT64`** 终端。
2. 安装编译器、CMake、Ninja、SDL3 与 zlib：
   ```sh
   pacman -Syu
   pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,python,sdl3,zlib} make
   ```

#### 3.2 首次静态重编译与构建
在 **MSYS2 UCRT64** 终端进入仓库目录，运行：
```sh
make GAME=dino ROM=rom/dino.zip
```
（如果你把 `dino` 解压为文件夹 `rom/dino/`，则用 `make GAME=dino ROM=rom/dino`。）

该命令会自动将 `dino` 的 68000 与 Z80 机器码静态翻译为 C++（输出在 `work/dino/gen/`，不入库），并编译生成原生 64 位可执行文件 **`build/dino/dino.exe`**。

后续如果修改了 C++ 代码，增量重编仅需几秒：
```sh
ninja -C build/dino dino
```

#### 3.3 启动游戏（Windows）
- **跨平台联机启动器（推荐）**：直接双击仓库根目录下的 **[`play_dino_online.bat`](play_dino_online.bat)**
  - 可一键选择 **双截龙 12 人阵容** 或 **原版恐龙快打 4 人阵容**
  - 支持 **单人开始**、**创建 2 人房 / 3 人房**（自动生成 6 位房间码并复制到剪贴板）、**输入房间码或局域网 IP 加入房间**
- **直接启动单机/联机游戏**：双击 **[`play_jimmy_in_dino.bat`](play_jimmy_in_dino.bat)**，游戏中随时按 `Esc` 打开简体中文菜单进入 **`联机`** 页面。

---

### 第 4 步：编译 Android 手机版并与 PC 跨平台联机

Android 版本使用 ARM64 原生 `libdino.so` + SDL3 触屏按键，可在 **Linux 或 Windows WSL2（Ubuntu）** 下编译：

#### 4.1 准备 Android 构建环境
- 安装 JDK 17、CMake 3.28+、Ninja、Python 3、Rust（用于 `librashader`）
- 安装 Android SDK（`platforms;android-34`、`build-tools`）与 **Android NDK `27.2.12479018`**，设置 `ANDROID_HOME`
- 先完成第 2 步（确保 `assets/dd_select.pack` 和 `assets/fighters/*.pack` 已生成）以及一次 `make GAME=dino gen`（生成 `work/dino/gen/` 翻译代码）

#### 4.2 构建纯净无 ROM 的 Android APK 与本地导入包
```sh
GAMES=dino tools/release/android.sh
```
构建完成后你会得到两个本地产物：
1. `build/release/CPS2Recomp-android.apk` — **不含任何 ROM 与素材**的纯净安装包（通过 `check_archive.sh` 校验）
2. `build/android-private/Dino-DD.zip` — 包含你本地 25 个 `.pack` 与 SHA-256 清单的双截龙扩展导入包

#### 4.3 在手机上安装与导入
1. 通过 `adb install -r build/release/CPS2Recomp-android.apk` 或拷贝 APK 安装到 Android 9+ 手机。
2. 将你自备的 `dino.zip` 与本地生成的 `Dino-DD.zip` 传到手机存储中，打开 App 首页依次选择导入。
3. 校验通过后即可直接开玩，并与 Windows PC 版通过六位房间码或同 Wi-Fi 跨平台 2P/3P 联机！

---

### 第 5 步：跨平台联机与自建信令/中继服务（可选）

#### 5.1 联机方式
- **同局域网直连（零延迟）**：PC 与手机连接同一路由器 Wi-Fi，一方创建 2 人/3 人房，另一方在 **`加入联机房间`** 界面即可自动发现房间，或手动输入房主 IP（例如 `203.0.113.5`）。
- **异地六位房间码联机**：房主创建房间后界面会自动显示并复制 6 位房间码（例如 `K7Q-M2X`），好友在 PC 或手机端输入即可自动尝试 UDP 直连穿洞，对称 NAT 环境下自动回退 TURN 中继。
- **阵容一致要求**：联机双方需处于同一阵容模式（同为 **双截龙 12 人** 或同为 **原版 4 人**），房主与加入者可按 `F8` 或在启动器切换。

#### 5.2 自建专属 Cloudflare 信令 + TURN 中继（可选）
如果你希望使用自己的独立域名提供国内更稳定的异地房间码信令与中继转发，本仓库内置了完整的 Cloudflare Worker 服务端代码（[`online/`](online/)），具体部署与 Cloudflare Calls TURN 密钥配置步骤请参阅 [`online/README.md`](online/README.md)。客户端可通过 `--online-service https://你的域名` 或环境变量 `CPS2RECOMP_ONLINE_SERVICE` 指向自建服务。

---

## 默认键位与 12 角色出招速查

| 按键 | 功能 |
| :--- | :--- |
| **`W A S D`** | 八方向移动与九宫格搓招；连按 `D,D` / `A,A` 冲刺跑步 |
| **`J` / `K` / `L` / `I`** | 轻拳 (A) / 轻脚 (B) / 重拳 (C) / 重脚 (D)；贴身抓取敌人后按任意攻击键触发投掷 |
| **`Space`** | 跳跃（冲刺中可远跳） |
| **`Ctrl`（按住）** | 下蹲，配合 `J/K/L/I` 发动蹲姿 4 键攻击与扫堂腿 |
| **`G` / `H`** | 切换快捷必杀/超必杀 / 一键释放（左下角 3 管能量条，超必杀 `*50` 期间真无敌） |
| **`F8`** / **`Esc`** | 实时切换 双截龙 12 人 ↔ 原版恐龙快打 4 人 / 打开简体中文暂停与联机菜单 |

- **全 12 名角色完整出招总表与特性说明**：见 [`JIMMY_CROSSOVER_README.md`](JIMMY_CROSSOVER_README.md)
- **全角色原版技能对照核验记录**：见 [`DD_MOVELIST_REFERENCE.md`](DD_MOVELIST_REFERENCE.md)
- **68000 Hook 与内存注入接口图谱**：见 [`DINO_HOOK_MAP.md`](DINO_HOOK_MAP.md)

---

## 仓库目录结构

| 路径 | 说明 |
| :--- | :--- |
| `games/dino/src/` | 《恐龙快打》原生 C++ 补丁与双截龙 12 角色数据驱动引擎（`jimmy.cpp`、`dd_pack_loader.h`、`dd_roster_types.h`、`dd_roster_generated.h`） |
| `fighters/*.json` | 全 12 名双截龙角色的声明式动作、判定、物理与语音索引配置 |
| `tools/extract_dd_rom.py` | 纯 Python Neo Geo `doubledr.zip` 离线解包器（不附带任何素材） |
| `tools/build_dd_roster.py` | 一键打包全 12 角色精灵包、语音包、选人包与生成 C++ 角色表 |
| `tools/pack_dd_select.py` | 6×2 角色选择界面资源打包脚本 |
| `tools/build_zh_font.py` | 基于 SIL OFL-1.1 Fusion Pixel 12px BDF 生成 `recomp-common/cjk_zh.inc` |
| `tools/dino_pc_launcher.ps1` / `play_dino_online.bat` | Windows 中文图形化跨平台联机启动器 |
| `tools/verify_dd_suite.py` | 全 12 角色 77 招 + 龙化 + 搓招 + 回滚确定性 fail-closed 自动化测试套件 |
| `port/` & `recomp-common/` | SDL3 前端、简体中文翻译、内置中文点阵渲染与跨平台回滚联机层 |
| `android/` | Android ARM64 工程、触屏布局与本地安全资产导入器（`DinoPacks.java`） |
| `online/` | Cloudflare Workers 房间码信令与 TURN 凭证中继服务 |

---

## 验证与合规自检

提交代码或发布前，可运行以下自动化验证确认 **零违规素材** 且 **确定性回滚 100% 一致**：

```sh
# 1. 上游合规审计（检查无 ROM/图片/音频/私钥/私网 IP/个人路径，且源码许可证齐全）
bash tools/audit.sh

# 2. 双截龙全 12 角色 77 招 + 龙化 + 搓招 + 回滚/Run-ahead 确定性回归测试（需本地 ROM）
python tools/verify_dd_suite.py --mode all
```

---

## 开源协议与第三方致谢

- 本项目源码遵循 **GNU General Public License v3.0 (`GPL-3.0-only`)**，详见 [`LICENSE`](LICENSE)。
- 上游静态重编译引擎与联机框架版权归属 Tommy McLeroy 及 [`cps2recomp`](https://github.com/tmcleroy/cps2recomp) 贡献者。
- 简体中文内置点阵字模来源于开源项目 [Fusion Pixel Font](https://github.com/TakWolf/fusion-pixel-font)（SIL Open Font License 1.1，详见 [`recomp-common/FusionPixel-OFL.txt`](recomp-common/FusionPixel-OFL.txt)）。
- 完整第三方开源组件与字体声明请参阅 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)。
- *Cadillacs and Dinosaurs* 版权归属 Capcom / Xenozoic Tales 权利人；*Double Dragon* 版权归属 Arc System Works / 原权利人。本项目为非商业开源技术研究与兼容层，与上述版权方无任何关联。
