/*
  Huawei R4850G2 CAN controller
  Board:  ESP32-C3 SuperMini
  CAN:    MCP2515 module (8 MHz crystal), 125 kbit/s, library autowp/arduino-mcp2515
  UI:     0.91" 128x32 SSD1306 OLED (U8g2) and a rotary encoder with button

  Controls
    Rotate       change the selected value (voltage or current)
    Short click  switch between voltage and current editing
    Long press   save to ESP32 flash and, if the PSU answers on CAN, to the PSU (offline values)
*/
#include <Arduino.h>
#include <SPI.h>
#include <mcp2515.h>        // autowp/arduino-mcp2515
#include <Wire.h>
#include <U8g2lib.h>
#include <Preferences.h>

// ---------------- Pins (same as the Emerson project) ----------------
// MCP2515 (SPI)
#define PIN_SCK   4
#define PIN_MISO  5
#define PIN_MOSI  6
#define PIN_CS    7
// OLED I2C
#define PIN_SDA   8
#define PIN_SCL   9
// Encoder
#define ENC_A     2   // CLK
#define ENC_B     3   // DT
#define ENC_SW    0

// ---------------- Limits and steps ----------------
const float V_MIN = 42.0, V_MAX = 58.4, V_STEP = 0.1;
const float I_MIN = 0.5,  I_MAX = 45.0, I_STEP = 0.5;

const uint32_t IDLE_MS    = 3000;   // no activity for this long => big idle screen
const uint32_t NC_MS      = 3000;   // no CAN messages for this long => NC
const uint32_t BLINK_MS   = 500;
const uint32_t SEND_MS    = 1000;   // periodic resend of commands + status request
const uint32_t LONG_PRESS = 1000;

// ---------------- Huawei R4850G2 protocol (125 kbit/s, extended ID) ----------------
// 0x108180FE = command to the PSU with address 1
// If the PSU does not react, try 0x108080FE (all PSUs on the bus)
const uint32_t ID_SET = 0x108180FE;
const uint32_t ID_REQ = 0x108040FE;   // data request; the PSU answers with 0x1081407F
enum : uint8_t { CMD_V_ON = 0x00, CMD_V_OFF = 0x01, CMD_I_ON = 0x03, CMD_I_OFF = 0x04 };

MCP2515 mcp(PIN_CS);
U8G2_SSD1306_128X32_UNIVISION_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
Preferences prefs;

float setV = 56.8, setI = 20.0;     // defaults on first boot
bool editVoltage = true;
bool dirty = true;
uint32_t lastSend = 0, savedMsgUntil = 0;
uint32_t lastActivity = 0;
uint32_t lastRx = 0;
bool everRx = false;
bool savedToPsu = false;   // true if the last save also reached the PSU

// ---------------- CAN ----------------
bool sendCmd(uint8_t cmd, uint32_t raw) {
  can_frame f = {};
  f.can_id  = ID_SET | CAN_EFF_FLAG;
  f.can_dlc = 8;
  f.data[0] = 0x01;
  f.data[1] = cmd;
  f.data[4] = raw >> 24; f.data[5] = raw >> 16;
  f.data[6] = raw >> 8;  f.data[7] = raw;
  return mcp.sendMessage(&f) == MCP2515::ERROR_OK;
}

void sendRequest() {
  can_frame f = {};
  f.can_id  = ID_REQ | CAN_EFF_FLAG;
  f.can_dlc = 8;                    // 8 zero bytes
  mcp.sendMessage(&f);
}

void sendOnline() {
  sendCmd(CMD_V_ON, (uint32_t)(setV * 1024.0f + 0.5f));
  sendCmd(CMD_I_ON, (uint32_t)(setI * 20.0f + 0.5f));
}

void saveAll() {
  prefs.putFloat("v", setV);
  prefs.putFloat("i", setI);
  // offline values are sent to the PSU ONLY if there is CAN communication (not NC),
  // so frames do not stay in the controller's queue and get sent later
  savedToPsu = !isNC();
  if (savedToPsu) {
    sendCmd(CMD_V_OFF, (uint32_t)(setV * 1024.0f + 0.5f));
    sendCmd(CMD_I_OFF, (uint32_t)(setI * 20.0f + 0.5f));
  }
  savedMsgUntil = millis() + 1500;
  lastActivity = millis();
  dirty = true;
}

bool isNC() {
  return !everRx || (millis() - lastRx > NC_MS);
}

bool isEditing() {
  return millis() - lastActivity < IDLE_MS;
}

// ---------------- Display ----------------
void draw() {
  char b[24];
  u8g2.clearBuffer();

  if (isEditing()) {
    u8g2.setFont(u8g2_font_ncenB10_tr);
    const int xt = u8g2.getStrWidth(">") + 4;   // fixed text position

    snprintf(b, sizeof b, "U: %.1f V", setV);
    u8g2.drawStr(xt, 14, b);
    snprintf(b, sizeof b, "I: %.1f A", setI);
    u8g2.drawStr(xt, 31, b);

    u8g2.drawStr(0, editVoltage ? 14 : 31, ">");   // the cursor, drawn separately

    if (millis() < savedMsgUntil) {
      u8g2.setFont(u8g2_font_6x10_tr);
      u8g2.drawStr(92, 31, savedToPsu ? "SAVED" : "NO PSU");
    }
  } else {
    // idle: big V on the left, then A, then a small NC, all on one line
    char sv[12], si[12];
    snprintf(sv, sizeof sv, "%.1f", setV);
    snprintf(si, sizeof si, "%.1f", setI);

    // area reserved for NC (6x10: 2 characters x 6 px) + 3 px margin
    const int limit = 128 - 12 - 3;
    const int unitW = 6, gapVA = 6, unitGap = 2;

    // pick the largest font at which V + A + units do not reach the NC area
    const uint8_t* fonts[] = { u8g2_font_logisoso20_tr,
                               u8g2_font_logisoso18_tr,
                               u8g2_font_logisoso16_tr };
    const uint8_t* big = fonts[2];
    for (auto f : fonts) {
      u8g2.setFont(f);
      int w = u8g2.getStrWidth(sv) + unitGap + unitW + gapVA
            + u8g2.getStrWidth(si) + unitGap + unitW;
      if (w <= limit) { big = f; break; }
    }

    int x = 0;
    u8g2.setFont(big);
    u8g2.drawStr(x, 27, sv);
    x += u8g2.getStrWidth(sv) + unitGap;
    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.drawStr(x, 27, "V");
    x += unitW + gapVA;

    u8g2.setFont(big);
    u8g2.drawStr(x, 27, si);
    x += u8g2.getStrWidth(si) + unitGap;
    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.drawStr(x, 27, "A");

    if (isNC() && ((millis() / BLINK_MS) & 1)) {
      u8g2.setFont(u8g2_font_6x10_tr);
      u8g2.drawStr(128 - u8g2.getStrWidth("NC"), 31, "NC");   // bottom right, small
    }
  }
  u8g2.sendBuffer();
}

// ---------------- Encoder (logic from the Emerson project) ----------------
int8_t readEncoder() {
  static int prevClk = HIGH;
  static uint32_t tLast = 0;
  int clk = digitalRead(ENC_A);
  int8_t r = 0;
  if (clk != prevClk && clk == LOW && millis() - tLast > 35) {
    r = (digitalRead(ENC_B) != clk) ? 1 : -1;
    tLast = millis();
  }
  prevClk = clk;
  return r;
}

void handleButton() {
  static bool down = false, longDone = false, wasIdle = false;
  static uint32_t t0 = 0;
  bool p = (digitalRead(ENC_SW) == LOW);
  uint32_t now = millis();
  if (p && !down) {
    down = true; longDone = false; t0 = now;
    wasIdle = !isEditing();      // the first press from idle only wakes the screen
    lastActivity = now; dirty = true;
  }
  else if (p && down && !longDone && now - t0 > LONG_PRESS) { longDone = true; saveAll(); }
  else if (!p && down) {
    down = false;
    lastActivity = now;
    if (!longDone && !wasIdle && now - t0 > 50) { editVoltage = !editVoltage; dirty = true; }
  }
}

// ---------------- Setup / loop ----------------
void setup() {
  Serial.begin(115200);

  pinMode(ENC_A, INPUT_PULLUP);
  pinMode(ENC_B, INPUT_PULLUP);
  pinMode(ENC_SW, INPUT_PULLUP);

  prefs.begin("psu", false);
  setV = constrain(prefs.getFloat("v", setV), V_MIN, V_MAX);
  setI = constrain(prefs.getFloat("i", setI), I_MIN, I_MAX);

  Wire.begin(PIN_SDA, PIN_SCL);
  u8g2.begin();

  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_CS);
  mcp.reset();
  mcp.setBitrate(CAN_125KBPS, MCP_8MHZ);
  mcp.setNormalMode();

  lastActivity = millis() - IDLE_MS;   // at boot, start directly on the big screen
  sendOnline();
  sendRequest();
  draw();
  Serial.printf("Started: %.1f V, %.1f A\n", setV, setI);
}

void loop() {
  // encoder
  int8_t d = readEncoder();
  if (d) {
    if (editVoltage) setV = constrain(setV + d * V_STEP, V_MIN, V_MAX);
    else             setI = constrain(setI + d * I_STEP, I_MIN, I_MAX);
    lastActivity = millis();
    dirty = true;
    sendOnline();
    lastSend = millis();
  }
  handleButton();

  // any message received from the bus => no longer NC
  can_frame rx;
  static uint32_t lastPrint = 0;
  while (mcp.readMessage(&rx) == MCP2515::ERROR_OK) {
    lastRx = millis();
    everRx = true;
    if (millis() - lastPrint > 2000) {       // Serial debug, rarely
      lastPrint = millis();
      Serial.printf("RX 0x%08lX:", (unsigned long)(rx.can_id & CAN_EFF_MASK));
      for (int k = 0; k < rx.can_dlc; k++) Serial.printf(" %02X", rx.data[k]);
      Serial.println();
    }
  }

  // periodic resend: online commands + data request (the reply resets NC)
  if (millis() - lastSend > SEND_MS) {
    sendOnline();
    sendRequest();
    lastSend = millis();
  }

  // redraw: on changes, on blink (idle and NC only) and on the edit -> idle transition
  static uint32_t lastDraw = 0;
  static bool prevEditing = false;
  static uint32_t prevPhase = 0;
  bool editing = isEditing();
  uint32_t phase = millis() / BLINK_MS;

  static bool prevNC = true;
  bool nc = isNC();

  if (editing != prevEditing) { dirty = true; prevEditing = editing; }
  if (nc != prevNC) { dirty = true; prevNC = nc; }   // redraw on any NC <-> OK change
  if (!editing && nc && phase != prevPhase) { dirty = true; prevPhase = phase; }
  if (savedMsgUntil && millis() > savedMsgUntil) { savedMsgUntil = 0; dirty = true; }

  if (dirty && millis() - lastDraw > 50) {
    draw(); dirty = false; lastDraw = millis();
  }
}
