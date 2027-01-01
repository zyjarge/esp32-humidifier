// 阶段 1：继电器自检（不要接加湿器主板！）
// 接线：DC+ -> 5V，DC- -> GND，IN -> GPIO26，跳线帽 H（高电平触发）
// 现象：上电 3 秒不吸合（LOW），随后 GPIO26 高 1s / 低 1s 循环，
//       继电器应发出稳定的“咔—哒”声，对应吸合 1s / 释放 1s。
// 调试：串口 115200 打印每一步状态。

#define BTN_PIN 26
#define ON_MS   1000
#define OFF_MS  1000
#define BOOT_QUIET_MS 3000

void setup() {
  Serial.begin(115200);
  // 先写 LOW 再设输出，避免上电瞬间 GPIO 浮空导致误吸合
  digitalWrite(BTN_PIN, LOW);
  pinMode(BTN_PIN, OUTPUT);
  delay(200);
  Serial.println();
  Serial.println("[stage1] boot: GPIO26 = LOW, relay must stay released");
  Serial.println("[stage1] wait 3s ...");
  Serial.flush();
  delay(BOOT_QUIET_MS);
  Serial.println("[stage1] start cycle: HIGH 1000ms / LOW 1000ms");
}

void loop() {
  Serial.println("[stage1] GPIO26 HIGH -> relay ON (should click)");
  Serial.flush();
  digitalWrite(BTN_PIN, HIGH);
  delay(ON_MS);

  Serial.println("[stage1] GPIO26 LOW  -> relay OFF (should release)");
  Serial.flush();
  digitalWrite(BTN_PIN, LOW);
  delay(OFF_MS);
}
