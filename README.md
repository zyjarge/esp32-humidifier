# 瓶盖加湿器 ESP32 改造（MQTT / Home Assistant）

用一块 **ESP32-C3 SuperMini** 和一路继电器模块，把 USB 5V 供电的瓶盖式超声波加湿器接入 MQTT 和 Home Assistant。

> **版本说明：** 当前 `main` 是 ESP32-C3 SuperMini 版本（继电器 GPIO4）；经典 ESP32 Dev Module 版本（GPIO26）保留在历史提交 `a960010`。

原机主控是一颗 **OTP 一次性烧录 MCU**，不能刷写自定义程序。本项目不改原机固件，而是用继电器模拟原机按键，复用原机自带的三态循环，实现手机 / HA 控制。

![Home Assistant 控制界面](docs/dashboard.png)

> 截图中的仪表盘来自实际部署；仓库不包含 HA 数据库、账户资料或任何登录凭据。

## 功能

- 手机或 Home Assistant 开关加湿器
- 连续喷雾 / 间歇喷雾切换
- HA 里三个独立按钮：关闭 / 常开 / 间歇
- M03 非接触式水位检测：串口日志、MQTT 上报、HA 状态显示
- 缺水时通过 HA Companion App 推送手机通知
- 连续 3 次确认缺水后自动关机（用于过滤偶发误报）
- MQTT 状态回传、availability、LWT 掉线标记
- 2 小时软件超时自动关机
- 分阶段固件：继电器自检 → 三态按键测试 → 最终联网固件
- 可选部署 Mosquitto + Home Assistant（Docker Compose）

## 硬件

| 部件 | 说明 |
|---|---|
| 加湿器 | USB 5V 瓶盖式超声波加湿器，板上主控为 OTP MCU，丝印板号 BBD-01 |
| 主控 | ESP32-C3 SuperMini（ESP32-C3，4MB Flash，原生 USB），2.4GHz WiFi |
| 按键模拟 | HW-803 一路光耦隔离继电器模块，JQC3F-05VDC-C 5V 继电器，支持高/低电平触发 |
| 水位检测 | M03 非接触式电容水位模块，3.3V 供电，数字输出；贴塑料瓶外壁，不接触水 |
| 雾化驱动 | 原机自带升压电路，**不要改动或触碰** |

### 接线

继电器模块跳线帽插在 **H（高电平触发）**：

| 继电器端子 | 接到 |
|---|---|
| DC+ | 5V |
| DC- | GND（必须与 ESP32 共地） |
| IN | ESP32-C3 GPIO 4 |
| NO | 加湿器按键 B 焊点 |
| COM | 加湿器按键 C 焊点 |
| NC | 不接 |

原理：原机按键 B 对地约 5V（上拉端），C 为 0V（接地端）；按下时 B 被拉到 C。继电器吸合就等价于短按一次。GPIO 4 输出 HIGH → 继电器吸合 → 模拟按键按下。

M03 水位模块接线（固定 GPIO5）：

| M03 引脚 | ESP32-C3 引脚 | 说明 |
|---|---|---|
| `+` | 3.3V | 供电 |
| `-` | GND | 地线 |
| `O` | GPIO 5 | 数字水位信号 |

M03 的感应面贴在塑料瓶外壁，位置略高于吸水棉棒底端；不要隔着金属容器检测。传感器与瓶壁之间尽量贴合、减少空气间隙。

### 安全注意

- **不要触碰雾化片升压区、功率电感和两根红线焊盘。**
- 本项目针对 USB 5V 供电的同类加湿器；不要直接套用到 220V 市电加湿器。
- 焊接 B / C 时防止连锡；连锡等于按键一直被按住。焊完先用蜂鸣档确认未吸合时 B-C 断开。
- 如果给 ESP32-C3 的 5V/VIN 另接 5V，不要再同时插电脑 USB；烧录阶段只共地即可。
- 继电器模块与 ESP32 必须共地。
- M03 用 3.3V 供电，OUT 只接 ESP32-C3 的 3.3V GPIO5，不要用 5V 给 OUT 上拉；传感器不接触水，也不要拆改雾化升压区。
- 固件 `setup()` 先写 LOW 再把 GPIO 4 设为输出，避免上电瞬间误吸合。
- C3 Mini 的 GPIO 是 3.3V 且不耐 5V；不要让 5V 直接进入 GPIO4。继电器 IN 若不能可靠触发，优先换 3.3V 继电器模块或加三极管/电平转换，不要简单改成 L 触发后把 5V 上拉灌入 GPIO。
- 继电器吸合有“咔哒”声；长期静音可改为 PC817 光耦方案，B / C 控制逻辑相同。

## 三态状态机

原机按键短按循环：

```text
OFF(0) 关  →  CONTINUOUS(1) 连续喷雾  →  INTERMITTENT(2) 间歇喷雾  →  OFF(0)
```

固件用 300ms 吸合、500ms 释放的节奏模拟一次按键：

- `PRESS_MS = 300`
- `RELEASE_MS = 500`

首次通电建议确认两件事：

1. 断电再上电后，原机确实回到“关”态；
2. 300ms 按下、500ms 释放的节奏能稳定切换，不跳档、不漏按。

> 固件在启动时假定加湿器为 OFF。若你的机器有记忆功能，需要先手动归位或修改启动逻辑。

## 水位检测（M03）

M03 是电容式非接触水位模块，数字输出：

- 检测到水：`LOW`
- 未检测到水：`HIGH`
- ESP32-C3：GPIO 5 配置为 `INPUT`，不主动输出
- 上电/未确认：软件状态为 `UNKNOWN`，不假定水位正常

固件采样与防抖参数（集中在 `Humidifier_MQTT.ino` 顶部）：

| 参数 | 值 |
|---|---|
| 采样周期 | 100 ms |
| 缺水确认 | 连续 LOW 5 秒 |
| 恢复确认 | 连续 HIGH 3 秒 |
| 自动关机 | 连续 3 次确认缺水；首次 LOW 确认后再等 2 次，每次间隔 5 秒，约 15 秒 |
| 串口日志 | 每 5 秒及状态变化时输出，含确认计数 `count=1/3` |
| 串口波特率 | 115200 |

实际电平默认按商品说明配置为“有水 LOW”，对应宏 `WATER_SENSOR_ACTIVE_LOW 1`。如果实测相反，将该宏改为 `0`。串口会打印 `[water] raw=HIGH/LOW low=0/1 state=UNKNOWN/NORMAL/LOW`，可据此校准。

状态变化或 MQTT 重连时会重新发布 retained 的 `home/humidifier/water_state`。MQTT 断开期间固件仍持续本地采样，恢复连接后发布当前状态。加水后只恢复 `NORMAL`，**不会自动启动加湿器**。

> 已实现缺水自动关机：传感器确认 LOW 后计入第 1 次，之后每 5 秒再确认一次；累计 3 次连续缺水后，固件按当前档位发出 `gotoMode(OFF)`，切到关机。若期间水位恢复为 `NORMAL`，计数清零。关机后会重新开始计数，因此即使手动在缺水时启动，也会再次触发自动关机。
>
> 尚未启用：缺水禁止启动、缺水量/持续时间统计、历史记录。缺水禁止启动属于 P1，当前仍允许手动启动。

## 目录结构

```text
.
├── Humidifier_MQTT/
│   ├── Humidifier_MQTT.ino     最终联网固件（当前使用）
│   ├── secrets.h.example       配置示例，复制成 secrets.h 后填写
│   ├── ha_mqtt_fan.yaml        Home Assistant MQTT fan + 水位 binary_sensor 配置
│   └── ha_water_low_automation.yaml  缺水手机通知自动化
├── Stage1_RelayTest/
│   └── Stage1_RelayTest.ino    阶段 1：继电器自检，不要接加湿器
├── Stage2_ButtonCycle/
│   └── Stage2_ButtonCycle.ino  阶段 2：三态按键循环测试
├── deploy/
│   ├── docker-compose.yml      Mosquitto + Home Assistant
│   ├── mosquitto/config/       Mosquitto 配置
│   ├── template_humidifier.yaml  HA 三个按钮定义
│   └── README.md               服务端部署说明
├── docs/dashboard.png          HA 界面示例（已裁掉账户侧边栏）
└── README.md
```

三个 sketch 目录是**同一项目的不同开发阶段**，不是三个同时运行的程序。Arduino 要求每个 sketch 一个目录；烧录时选其中一个。当前使用的是 `Humidifier_MQTT`。

## 编译与烧录

环境：Arduino IDE 或 `arduino-cli`，ESP32 Arduino core，库 **PubSubClient**。

### 1. 准备配置

```bash
cd Humidifier_MQTT
cp secrets.h.example secrets.h
```

编辑 `secrets.h`：

```cpp
#define WIFI_SSID   "你的 2.4GHz WiFi 名称"
#define WIFI_PASS   "你的 WiFi 密码"

#define MQTT_SERVER "你的 MQTT broker 地址"
#define MQTT_PORT   1883

#define MQTT_USER   "MQTT 用户名"   // broker 不需要认证时留空
#define MQTT_PASS   "MQTT 密码"     // broker 不需要认证时留空
```

`secrets.h` 已被 `.gitignore` 忽略，**不要提交到公共仓库**。

### 2. 安装库并烧录

Arduino IDE：

- Board: `ESP32C3 Dev Module`
- USB CDC On Boot: `Enabled`（串口走原生 USB；若看不到串口，可按住 BOOT/GPIO9 再按 RESET）
- Flash Size: `4MB`
- 安装库：`PubSubClient`
- 打开 `Humidifier_MQTT/Humidifier_MQTT.ino`，选择 `/dev/cu.usbmodem*` 串口后上传

`arduino-cli`：

```bash
arduino-cli lib install PubSubClient
arduino-cli compile --fqbn esp32:esp32:esp32c3:CDCOnBoot=cdc Humidifier_MQTT
arduino-cli upload -p /dev/cu.usbmodemXXXX --fqbn esp32:esp32:esp32c3:CDCOnBoot=cdc Humidifier_MQTT
```

串口监视器波特率 115200。上电后如果无法联网，串口会打印 WiFi / MQTT 重试信息。

> 3.3V GPIO 直接驱动 H 触发多数模块可以工作；若你的模块不吸合，可改跳线到 L 低电平触发并把固件输出逻辑反过来。

## MQTT 协议

| Topic | 方向 | Payload | 说明 |
|---|---|---|---|
| `home/humidifier/set` | 命令 | `ON` / `OFF` | ON = 连续喷雾；OFF = 关 |
| `home/humidifier/mode` | 命令 | `连续` / `间歇`，也接受 `CONTINUOUS` / `INTERMITTENT` | 切到对应档位 |
| `home/humidifier/state` | 状态 | `ON` / `OFF` | retained |
| `home/humidifier/mode_state` | 状态 | `连续` / `间歇` | retained；OFF 时也上报“连续” |
| `home/humidifier/availability` | 状态 | `online` / `offline` | retained，LWT 掉线时 offline |
| `home/humidifier/water_state` | 状态 | `NORMAL` / `LOW` / `UNKNOWN` | retained；缺水确认后为 LOW |

当前 C3 版本的设备端 client ID 为 `bottle-humidifier-c3`；经典 ESP32 版本为 `bottle-humidifier`。

> **换板提醒：** 不要同时让旧经典板和 C3 接入同一个 broker。两块板共用同一组 `home/humidifier/*` topic，同时在线会争抢 `state` / `availability`。接 C3 前先断开旧板电源。

> 状态是 ESP32 内部“记账”，不是从加湿器读取的。详见下面的“状态同步”。

## 接入 Home Assistant

把 `Humidifier_MQTT/ha_mqtt_fan.yaml` 的 `mqtt:` 内容合并进 HA 的 `configuration.yaml`：

```yaml
mqtt:
  fan:
    - name: "桌面加湿器"
      unique_id: bottle_humidifier
      command_topic: "home/humidifier/set"
      state_topic: "home/humidifier/state"
      preset_mode_command_topic: "home/humidifier/mode"
      preset_mode_state_topic: "home/humidifier/mode_state"
      preset_modes: ["连续", "间歇"]
      availability_topic: "home/humidifier/availability"
      payload_available: "online"
      payload_not_available: "offline"
  binary_sensor:
    - name: "加湿器缺水"
      unique_id: bottle_humidifier_water_low
      state_topic: "home/humidifier/water_state"
      payload_on: "LOW"
      payload_off: "NORMAL"
      device_class: problem
      availability_topic: "home/humidifier/availability"
      payload_available: "online"
      payload_not_available: "offline"
```

把 `Humidifier_MQTT/ha_water_low_automation.yaml` 的自动化加入 HA 的 `automations.yaml`（或在 UI 中创建等价自动化）。默认只在“正常 → 缺水”持续 5 秒后通知一次，缺水状态持续期间不会重复推送；把示例里的 `notify.mobile_app_YOUR_PHONE` 换成你的 HA Companion App 通知服务名。

把 `deploy/template_humidifier.yaml` 的 `template:` 内容合并进 HA 配置，得到三个按钮：

- `button.jia_shi_qi_guan_bi`：加湿器关闭
- `button.jia_shi_qi_chang_kai`：加湿器常开（连续）
- `button.jia_shi_qi_jian_xie`：加湿器间歇

重启 HA 后在实体里确认。若你的实体 ID 不同，修改 `deploy/template_humidifier.yaml` 里的 `entity_id`。三个按钮是瞬时按钮，当前状态看风扇实体。

HA Companion App 添加服务器地址并登录即可；MQTT 的账号密码和 HA 管理员账号由你自己创建，仓库不包含这些信息。

## 部署 Mosquitto 和 Home Assistant

`deploy/` 里提供了可选的 Docker Compose 编排，包含 Mosquitto 和 Home Assistant。详细步骤见 [deploy/README.md](deploy/README.md)。

要点：

- 先生成 Mosquitto 的 `passwd` 文件，不要使用匿名访问。
- HA 使用 `network_mode: host`，适合 Linux 主机。
- 把上面的 `mqtt:`、`template:` 配置合并到 `deploy/config/configuration.yaml`。
- 不要把 1883 / 8123 直接暴露到公网；远程访问请用 VPN 或 TLS 反向代理。
- `secrets.h`、`deploy/.ha_*`、`deploy/.mqtt_password`、`deploy/mosquitto/config/passwd`、HA 配置目录和数据库都不应提交。

## 状态同步（重要）

原机按键是**无反馈**的三态循环。ESP32 只能记录自己按了几次，无法知道加湿器真实状态。因此：

- 正常使用：加湿器和 ESP32 同时上电，双方从“关”开始。
- 如果只给加湿器断电 / 重新上电，或手动按了原机按键，需要给 ESP32 也断电重启（或按 EN）恢复同步。
- 如果只重启 ESP32，而加湿器正在喷雾，HA 可能显示“关”，但机器仍在工作；需要重新同步。
- 缺水自动关机也依赖固件记录的当前档位。若固件认为的档位和原机真实状态已经不同步，`gotoMode(OFF)` 发出的按键次数可能不对，导致没有真正关机；请先按上面的方法恢复同步。

## 已知限制

- M03 只检测固定安装高度，不是连续液位计；瓶壁厚度、贴合度、水温和传感器靠近金属/人体都会影响稳定性。
- 缺水自动关机已启用，但检测仍依赖 M03 的安装位置和贴合度；它不是连续液位计，不能替代硬件保护。
- 缺水禁止启动尚未启用；缺水时仍允许手动启动，随后由自动关机兜底。
- 2 小时超时是软件定时，仍不能替代硬件保护。
- `gotoMode()` 每次切到非 OFF 都会重置计时，所以频繁切档会延长总运行时间。
- 间歇喷雾的喷停节奏由原机板决定，ESP32 只负责按键。
- 继电器有机械噪音；光耦方案更安静，但需要额外焊接。
- 仅支持 2.4GHz WiFi。
- 原机 OTP MCU 不可编程；本项目只是外部按键模拟。

## License

本项目目前未附加开源许可证。如果希望他人自由使用、修改和分发，请在仓库中添加 `LICENSE`（例如 MIT 或 Apache-2.0）。
