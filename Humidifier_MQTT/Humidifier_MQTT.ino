// 瓶盖加湿器 ESP32-C3 联网控制固件
// 硬件：ESP32-C3 SuperMini（ESP32-C3，4MB Flash） + HW-803 继电器模块（H 高电平触发）
// 继电器 NO/COM -> 加湿器按键 B/C，IN -> GPIO4
// 三态循环：OFF(0) -> CONTINUOUS(1) -> INTERMITTENT(2) -> OFF(0)
// MQTT 话题：
//   home/humidifier/set         ON / OFF
//   home/humidifier/mode        连续 / 间歇（也接受 CONTINUOUS / INTERMITTENT）
//   home/humidifier/state       ON / OFF（retained）
//   home/humidifier/mode_state  连续 / 间歇（retained）
//   home/humidifier/availability online / offline（LWT，retained）
//   home/humidifier/water_state  NORMAL / LOW / UNKNOWN（retained）
// M03 非接触式水位模块：VCC 3.3V、GND、OUT -> GPIO5；检测到水为 LOW，无水为 HIGH。
// WiFi/MQTT 凭据放在 secrets.h（不要提交到公共仓库）。

#include <WiFi.h>
#include <PubSubClient.h>
#include "secrets.h"

#define BTN_PIN        4       // 继电器 IN（C3 Mini 用 GPIO4）
#define PRESS_MS       300     // 继电器吸合保持（按下时长）
#define RELEASE_MS     500     // 继电器释放间隔
#define AUTO_OFF_HOURS 2       // 防干烧：连续开机超时自动关机并归位

// M03 水位检测参数
#define WATER_SENSOR_PIN         5
#define WATER_SENSOR_ACTIVE_LOW  1   // 1: 检测到水输出 LOW（M03 商品默认逻辑）
#define WATER_SAMPLE_MS          100UL
#define WATER_LOW_CONFIRM_MS     5000UL
#define WATER_NORMAL_CONFIRM_MS  3000UL
#define WATER_LOG_INTERVAL_MS    5000UL
#define WATER_LOW_AUTO_OFF_COUNT 3       // 连续 3 次确认缺水后自动关机
#define WATER_LOW_RECHECK_MS     5000UL  // 之后每 5 秒再确认一次

const char* TOPIC_SET        = "home/humidifier/set";
const char* TOPIC_MODE       = "home/humidifier/mode";
const char* TOPIC_STATE      = "home/humidifier/state";
const char* TOPIC_MODE_STATE  = "home/humidifier/mode_state";
const char* TOPIC_AVAIL       = "home/humidifier/availability";
const char* TOPIC_WATER_STATE = "home/humidifier/water_state";
const char* CLIENT_ID         = "bottle-humidifier-c3";

// HA fan 的 preset_modes 必须与下面字符串完全一致
const char* PRESET_CONTINUOUS   = "连续";
const char* PRESET_INTERMITTENT = "间歇";

enum Mode : uint8_t { OFF = 0, CONTINUOUS = 1, INTERMITTENT = 2 };
Mode currentMode = OFF;                 // 上电假定加湿器为关态
unsigned long mistStartMs = 0;

enum WaterState : uint8_t { WATER_UNKNOWN = 0, WATER_NORMAL = 1, WATER_LOW = 2 };
WaterState waterState = WATER_UNKNOWN;  // 启动时不假定水位正常
bool waterCandidateLow = false;
bool waterCandidateValid = false;
unsigned long waterCandidateSinceMs = 0;
unsigned long lastWaterSampleMs = 0;
unsigned long lastWaterLogMs = 0;
uint8_t waterLowCount = 0;
unsigned long lastWaterLowCountMs = 0;

WiFiClient espClient;
PubSubClient client(espClient);

void pressOnce() {
  digitalWrite(BTN_PIN, HIGH);
  delay(PRESS_MS);
  digitalWrite(BTN_PIN, LOW);
  delay(RELEASE_MS);
}

void reportState() {
  client.publish(TOPIC_STATE, currentMode == OFF ? "OFF" : "ON", true);
  // OFF 时上报“连续”，因为 set=ON 默认进入连续模式
  client.publish(TOPIC_MODE_STATE,
                 currentMode == INTERMITTENT ? PRESET_INTERMITTENT : PRESET_CONTINUOUS,
                 true);
}

const char* waterStateName(WaterState state) {
  switch (state) {
    case WATER_NORMAL: return "NORMAL";
    case WATER_LOW:    return "LOW";
    default:           return "UNKNOWN";
  }
}

// 返回 true 表示“低于传感器安装位置”（缺水）。
bool waterLowRaw() {
#if WATER_SENSOR_ACTIVE_LOW
  // M03：检测到水为 LOW；因此 HIGH 表示无水/低水位
  return digitalRead(WATER_SENSOR_PIN) == HIGH;
#else
  return digitalRead(WATER_SENSOR_PIN) == LOW;
#endif
}

void publishWaterState() {
  if (!client.connected()) return;
  client.publish(TOPIC_WATER_STATE, waterStateName(waterState), true);
}

void setWaterState(WaterState next) {
  if (next == waterState) return;
  waterState = next;
  if (next == WATER_LOW) {
    waterLowCount = 1;                 // 第一次确认缺水
    lastWaterLowCountMs = millis();
  } else if (next == WATER_NORMAL) {
    waterLowCount = 0;
  }
  Serial.printf("[water] state -> %s\n", waterStateName(waterState));
  Serial.flush();
  publishWaterState();
}

// 100ms 采样；连续缺水 5s 才确认 LOW，连续有水 3s 才确认 NORMAL。
// 使用无符号减法处理 millis() 回绕；不阻塞 MQTT 重连。
void updateWaterState() {
  unsigned long now = millis();
  if (now - lastWaterSampleMs < WATER_SAMPLE_MS) return;
  lastWaterSampleMs = now;

  bool lowNow = waterLowRaw();
  if (!waterCandidateValid || lowNow != waterCandidateLow) {
    waterCandidateValid = true;
    waterCandidateLow = lowNow;
    waterCandidateSinceMs = now;
  }

  unsigned long confirmMs = waterCandidateLow ? WATER_LOW_CONFIRM_MS : WATER_NORMAL_CONFIRM_MS;
  if (now - waterCandidateSinceMs >= confirmMs) {
    setWaterState(waterCandidateLow ? WATER_LOW : WATER_NORMAL);
  }

  // 已确认缺水后，每 5 秒再次确认；连续 3 次才自动关机，防止偶发误报。
  if (waterState == WATER_LOW) {
    if (now - lastWaterLowCountMs >= WATER_LOW_RECHECK_MS) {
      lastWaterLowCountMs = now;
      if (waterLowCount < WATER_LOW_AUTO_OFF_COUNT) {
        waterLowCount++;
        if (waterLowCount > 1) {
          Serial.printf("[water] low confirm %u/%u\n", (unsigned)waterLowCount,
                        (unsigned)WATER_LOW_AUTO_OFF_COUNT);
          Serial.flush();
        }
      }
      if (waterLowCount >= WATER_LOW_AUTO_OFF_COUNT) {
        waterLowCount = 0;   // 下一轮重新计数；若再次启动，仍会再次保护
        if (currentMode != OFF) {
          Serial.printf("[water] %u consecutive LOW -> auto OFF\n", (unsigned)WATER_LOW_AUTO_OFF_COUNT);
          Serial.flush();
          gotoMode(OFF);
        }
      }
    }
  } else {
    waterLowCount = 0;
  }

  if (now - lastWaterLogMs >= WATER_LOG_INTERVAL_MS) {
    lastWaterLogMs = now;
    Serial.printf("[water] raw=%s low=%u state=%s count=%u\n",
                  digitalRead(WATER_SENSOR_PIN) == HIGH ? "HIGH" : "LOW",
                  lowNow ? 1u : 0u,
                  waterStateName(waterState),
                  (unsigned)waterLowCount);
    Serial.flush();
  }
}

// 按 (目标 - 当前 + 3) % 3 次切换到目标档位
void gotoMode(Mode target) {
  uint8_t steps = (target - currentMode + 3) % 3;
  Serial.printf("[mode] %d -> %d, %u press(es)\n", (int)currentMode, (int)target, steps);
  Serial.flush();
  for (uint8_t i = 0; i < steps; i++) pressOnce();
  currentMode = target;
  if (target != OFF) mistStartMs = millis();
  reportState();
  Serial.printf("[mode] now %d (%lu ms)\n", (int)currentMode, millis());
  Serial.flush();
}

void callback(char* topic, byte* payload, unsigned int len) {
  String cmd;
  cmd.reserve(len + 1);
  for (unsigned int i = 0; i < len; i++) cmd += (char)payload[i];
  cmd.trim();
  cmd.toUpperCase();          // 只影响 ASCII 字母，中文保持不变
  Serial.printf("[mqtt] rx %s = '%s'\n", topic, cmd.c_str());
  Serial.flush();

  if (String(topic) == TOPIC_SET) {
    if (cmd == "ON")  gotoMode(CONTINUOUS);
    if (cmd == "OFF") gotoMode(OFF);
  } else if (String(topic) == TOPIC_MODE) {
    if (cmd == PRESET_CONTINUOUS || cmd == "CONTINUOUS")     gotoMode(CONTINUOUS);
    if (cmd == PRESET_INTERMITTENT || cmd == "INTERMITTENT") gotoMode(INTERMITTENT);
  }
}

void ensureWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  static unsigned long lastTryMs = 0;
  unsigned long now = millis();
  if (lastTryMs != 0 && now - lastTryMs < 10000) return;
  lastTryMs = now;
  Serial.println("[wifi] connecting ...");
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 8000) {
    delay(200);
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("[wifi] connected, IP=%s RSSI=%d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
  } else {
    Serial.printf("[wifi] not connected (status=%d), retry in 10s\n", WiFi.status());
  }
  Serial.flush();
}

void ensureMQTT() {
  if (client.connected()) return;
  static unsigned long lastTryMs = 0;
  unsigned long now = millis();
  if (lastTryMs != 0 && now - lastTryMs < 5000) return;
  lastTryMs = now;

  bool useAuth = strlen(MQTT_USER) > 0;
  const char* user = useAuth ? MQTT_USER : nullptr;
  const char* pass = useAuth ? MQTT_PASS : nullptr;

  Serial.printf("[mqtt] connecting to %s:%u ...\n", MQTT_SERVER, (unsigned)MQTT_PORT);
  Serial.flush();
  bool ok = client.connect(CLIENT_ID, user, pass, TOPIC_AVAIL, 0, true, "offline");
  if (ok) {
    Serial.println("[mqtt] connected");
    client.publish(TOPIC_AVAIL, "online", true);
    client.subscribe(TOPIC_SET);
    client.subscribe(TOPIC_MODE);
    reportState();
    publishWaterState();   // 重连后重新发布当前水位（含 UNKNOWN）
  } else {
    Serial.printf("[mqtt] connect failed, rc=%d, retry in 5s\n", client.state());
  }
  Serial.flush();
}

void setup() {
  // 先写 LOW 再设输出，确保上电瞬间继电器不误吸合
  digitalWrite(BTN_PIN, LOW);
  pinMode(BTN_PIN, OUTPUT);
  pinMode(WATER_SENSOR_PIN, INPUT);   // M03 输出为数字信号，不主动驱动

  Serial.begin(115200);
  delay(200);
  Serial.println();
  Serial.println("[boot] bottle humidifier controller");
  Serial.flush();

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.setHostname(CLIENT_ID);
  ensureWiFi();

  client.setServer(MQTT_SERVER, MQTT_PORT);
  client.setCallback(callback);
  ensureMQTT();
}

void loop() {
  // 水位检测放在网络逻辑之前，MQTT/WiFi 断开时仍继续本地判断。
  updateWaterState();

  ensureWiFi();
  if (WiFi.status() == WL_CONNECTED) {
    ensureMQTT();
    client.loop();
  }

  // 防干烧：从最近一次切到非 OFF 档开始计时
  if (currentMode != OFF &&
      millis() - mistStartMs > (unsigned long)AUTO_OFF_HOURS * 3600UL * 1000UL) {
    Serial.println("[auto] timeout -> OFF");
    Serial.flush();
    gotoMode(OFF);
  }
}
