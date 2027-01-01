// 阶段 2：三态按键整机测试（继电器 NO/COM 接到加湿器按键 B、C）
// 硬件：ESP32-C3 SuperMini，继电器 IN -> GPIO4
// 每 4 秒模拟一次短按：HIGH 300ms（按下）+ LOW 500ms（释放）+ 等待到整 4s。
// 预期加湿器状态：关 -> 长喷 -> 间歇 -> 关，每 4 秒切换一次。
// 串口 115200 打印每次按键的序号和时间，便于核对漏按/跳档。

#define BTN_PIN      4
#define PRESS_MS     300     // 继电器吸合保持（按下时长）
#define RELEASE_MS   500     // 继电器释放区间
#define PERIOD_MS    4000    // 按键周期
#define BOOT_QUIET_MS 4000   // 上电静默，先观察加湿器自身状态

unsigned long pressCount = 0;
unsigned long cycleStartMs = 0;

void setup() {
  Serial.begin(115200);
  digitalWrite(BTN_PIN, LOW);
  pinMode(BTN_PIN, OUTPUT);
  delay(200);
  Serial.println();
  Serial.println("[stage2] boot: GPIO4 LOW, relay released, 4s quiet window");
  Serial.flush();
  delay(BOOT_QUIET_MS);
  cycleStartMs = millis();
  Serial.println("[stage2] start: press every 4s (HIGH 300ms / LOW 500ms)");
  Serial.flush();
}

void loop() {
  unsigned long now = millis();
  if (now - cycleStartMs < PERIOD_MS) return;   // 还没到下一次按键时间

  digitalWrite(BTN_PIN, HIGH);
  delay(PRESS_MS);
  digitalWrite(BTN_PIN, LOW);
  delay(RELEASE_MS);

  pressCount++;
  cycleStartMs += PERIOD_MS;
  // 若被长时间阻塞（理论上不会），避免追赶式连按
  if (millis() - cycleStartMs > PERIOD_MS) cycleStartMs = millis();

  Serial.printf("[stage2] press #%lu at %lu ms (relay released, next in ~%lu ms)\n",
                pressCount, cycleStartMs, PERIOD_MS - PRESS_MS - RELEASE_MS);
  Serial.flush();
}
