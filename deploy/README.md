# 服务端部署：Mosquitto + Home Assistant

本目录是加湿器项目的**可选**服务端编排。ESP32 固件只需要一个 MQTT broker；Home Assistant 用于界面、状态显示和自动化。

仓库不包含任何真实密码、访问令牌、HA 数据库、日志或内网地址。下面的 `<server-ip>` 请替换成你实际服务器的局域网地址。

## 文件

- `docker-compose.yml`：Mosquitto + Home Assistant 编排
- `mosquitto/config/mosquitto.conf`：关闭匿名访问，启用密码文件
- `template_humidifier.yaml`：HA 三个独立按钮的定义
- 固件侧的 HA 风扇配置：`../Humidifier_MQTT/ha_mqtt_fan.yaml`

## 前提

- Docker Engine + Docker Compose v2
- 建议 Linux 主机；`docker-compose.yml` 中 Home Assistant 使用 `network_mode: host`
- 从本目录执行命令

## 启动步骤

### 1. 准备目录

```bash
cd deploy
mkdir -p config mosquitto/data mosquitto/log mosquitto/config
```

`mosquitto/config/mosquitto.conf` 已随仓库提供。`config/` 是 HA 运行时目录，已被 `.gitignore` 忽略。

### 2. 创建 MQTT 密码文件

```bash
docker run --rm -it --entrypoint mosquitto_passwd \
  -v "$PWD/mosquitto/config:/mosquitto/config" \
  eclipse-mosquitto:2 \
  -c /mosquitto/config/passwd humidifier
```

命令会提示输入密码。`-c` 只用于第一次创建文件；之后修改密码时去掉 `-c`。把 `humidifier` 换成你自己的 MQTT 用户名。

如果容器日志提示无法读取密码文件，确认文件对容器内 Mosquitto 用户可读，常见做法：

```bash
sudo chown 1883:1883 mosquitto/config/passwd
sudo chmod 600 mosquitto/config/passwd
```

不要把 `passwd` 提交到 Git。

### 3. 启动服务

```bash
docker compose up -d
docker compose ps
docker compose logs --tail=100 mosquitto
docker compose logs --tail=100 homeassistant
```

### 4. 初始化 Home Assistant

1. 浏览器打开 `http://<server-ip>:8123`。
2. 按向导创建你自己的 HA 管理员账号。仓库不提供默认账号或密码。
3. 进入 **设置 → 设备与服务 → 添加集成 → MQTT**。
4. Broker 填 `<server-ip>`（本编排中 HA 使用 host 网络，也可以填 `127.0.0.1`），端口 `1883`，填写第 2 步创建的用户名和密码；局域网内可先关闭 TLS。
5. 把 `../Humidifier_MQTT/ha_mqtt_fan.yaml` 的 `mqtt:` 内容、`template_humidifier.yaml` 的 `template:` 内容合并进 `config/configuration.yaml`。如果你已有同名顶层键，注意合并列表而不是重复定义；`mqtt:` 下同时包含 fan 和缺水 binary_sensor。
6. 把 `../Humidifier_MQTT/ha_water_low_automation.yaml` 的自动化加入 `config/automations.yaml`（或通过 HA UI 创建等价自动化），并按手机实体名修改通知服务。
7. 重启 HA：

```bash
docker compose restart homeassistant
```

### 5. 添加界面

重启后在实体中应能看到：

- `fan.zhuo_mian_jia_shi_qi`（桌面加湿器）
- `button.jia_shi_qi_guan_bi`（加湿器关闭）
- `button.jia_shi_qi_chang_kai`（加湿器常开）
- `button.jia_shi_qi_jian_xie`（加湿器间歇）
- `binary_sensor.jia_shi_qi_que_shui`（加湿器缺水）

如果实体 ID 不同，以你的 HA 实例为准，并修改 `template_humidifier.yaml` 中的引用。可以在仪表盘里添加三张按钮卡片、一个风扇卡片和一个水位状态卡片；`../docs/dashboard.png` 是界面示例。

手机安装 Home Assistant Companion App 后登录同一个 HA 实例即可。

## 运维

```bash
cd deploy
docker compose ps
docker compose logs -f --tail=100 homeassistant
docker compose logs -f --tail=100 mosquitto
docker compose restart homeassistant
docker compose pull
docker compose up -d
```

HA 配置和数据库位于 `config/` 下，建议定期备份整个目录和 `mosquitto/data/`。

## 安全建议

- 不要将 1883 / 8123 直接映射到公网；远程访问请使用 VPN 或带 TLS 的反向代理。
- MQTT 在本编排中默认是局域网明文；如果需要跨不可信网络，增加 TLS。
- 给 MQTT 和 HA 分别使用强密码，不要复用。
- 仓库中的 `secrets.h`、`deploy/.ha_*`、`deploy/.mqtt_password`、`deploy/mosquitto/config/passwd`、`deploy/config/` 都应保持本地化。
- 提交或 fork 前执行 `git status` 和 `git diff --cached`，确认没有凭据或内网地址。

## 状态同步（重要）

固件无法读取加湿器的真实状态，只记录自己模拟了几次按键。请让 ESP32 和加湿器同时上电；如果只给加湿器断电、手动按键或单独重启 ESP32，双方状态可能不一致。详细说明见仓库根目录 `README.md`。

## 故障排查

- **HA 连不上 MQTT**：确认 broker 主机地址、端口 1883、用户名密码；容器内可用 `docker compose logs mosquitto` 查看拒绝原因。
- **密码文件权限错误**：按上面的 `chown 1883:1883` / `chmod 600` 处理。
- **HA 配置检查失败**：先检查 YAML 缩进，并确认没有同时定义两个 `mqtt:` 或 `template:` 顶层键。
- **按钮无反应**：确认风扇实体 ID 与 `template_humidifier.yaml` 一致，并检查 ESP32 是否在线。

## 说明

本目录是个人项目的部署参考，不是 Home Assistant 或 Mosquitto 的官方安装指南。生产环境请根据你的网络和备份策略调整。
