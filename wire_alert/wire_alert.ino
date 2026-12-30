/*
  Wire overheating and overload alert for Arduino Uno

  DS18B20 (1 to 4 of them)  -> how HOT the wire is
  SCT-013-000 clamp         -> how much CURRENT flows in the wire
  Knob                      -> sets the current limit
  OLED, 3 LEDs, buzzer      -> tell people what is happening

  TEST button: short press = test the lights and buzzer
               hold 3 s    = demo mode on/off (the knob pretends to be the clamp)
  MUTE button: silence the buzzer for 2 minutes

  Libraries (Arduino IDE > Library Manager): OneWire, DallasTemperature, U8g2

  This is a warning device for learning. It does not replace a circuit breaker.
*/
#include <Wire.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <U8g2lib.h>
#include <avr/wdt.h>
#include "alarm_logic.h"

// ---------- Pins ----------
const uint8_t PIN_TEMP = 2;
const uint8_t PIN_TEST = 3;
const uint8_t PIN_MUTE = 4;
const uint8_t PIN_GREEN = 5;
const uint8_t PIN_YELLOW = 6;
const uint8_t PIN_RED = 7;
const uint8_t PIN_BUZZER = 8;
const uint8_t PIN_CLAMP = A0;
const uint8_t PIN_KNOB = A1;
// The OLED uses SDA = A4 and SCL = A5.

// ---------- Settings you can change ----------
const float TEMP_WARN_C = 45.0;
const float TEMP_DANGER_C = 60.0;
const float TEMP_MARGIN_C = 2.0;

const float LIMIT_MIN_A = 2.0;       // knob fully left
const float LIMIT_MAX_A = 16.0;      // knob fully right
const float CURRENT_WARN_PART = 0.8; // warn at 80 % of the limit
const float CURRENT_MARGIN_A = 0.3;

const float MAINS_VOLTS = 220.0;     // assumed, only used to estimate watts

const float CLAMP_TURNS = 2000.0;    // SCT-013-000: 100 A in, 50 mA out
const float BURDEN_OHMS = 33.0;
const float CALIBRATION = 1.00;      // see "Calibrate" in the README
const float NOISE_FLOOR_A = 0.25;    // smaller readings are shown as 0

const float DEMO_LIMIT_A = 10.0;     // in demo mode the knob is the current
const float DEMO_MAX_A = 20.0;

// ---------- Hardware ----------
OneWire oneWire(PIN_TEMP);
DallasTemperature tempBus(&oneWire);
U8G2_SSD1306_128X64_NONAME_1_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);

const uint8_t MAX_SENSORS = 4;
DeviceAddress sensorAddress[MAX_SENSORS];
uint8_t sensorCount = 0;

// ---------- State ----------
Channel heat, load;
Mute mute;
Level level = SAFE;

float hottestC = 0;
uint8_t hottestIndex = 0;
bool haveTemp = false;    // at least one good reading so far
bool tempFault = false;
bool clampFault = false;
float amps = 0;
float limitA = LIMIT_MAX_A;
bool demo = false;

uint32_t tempAskedAt = 0;
uint32_t lastLogAt = 0;
uint32_t selfTestAt = 0;
bool selfTest = false;

struct Button {
  uint8_t pin;
  bool down;
  bool longDone;
  uint32_t changedAt;
};
Button testButton = {PIN_TEST, false, false, 0};
Button muteButton = {PIN_MUTE, false, false, 0};

// ---------- Buttons, lights and sound ----------
enum Press : uint8_t { NONE, PRESSED, RELEASED, HELD };

Press readButton(Button &b) {
  uint32_t now = millis();
  bool down = digitalRead(b.pin) == LOW;  // pressed = connected to GND
  if (down != b.down && now - b.changedAt > 30) {
    b.down = down;
    b.changedAt = now;
    if (down) { b.longDone = false; return PRESSED; }
    return b.longDone ? NONE : RELEASED;
  }
  if (b.down && down && !b.longDone && now - b.changedAt >= 3000) {
    b.longDone = true;
    return HELD;
  }
  return NONE;
}

void setSound(uint16_t hz) {
  static uint16_t playing = 0;
  if (hz == playing) return;
  playing = hz;
  if (hz) tone(PIN_BUZZER, hz); else noTone(PIN_BUZZER);
}

void updateLightsAndSound() {
  uint32_t now = millis();
  if (selfTest && now - selfTestAt >= 3000) selfTest = false;

  bool blink = (now / 250) % 2;
  bool quiet = mute.active(level, now);
  uint16_t hz = 0;

  switch (level) {
    case DANGER:  hz = blink ? 2700 : 2000; break;                 // siren
    case WARNING: hz = (now % 2000 < 120) ? 1500 : 0; break;       // one beep
    case FAULT:   hz = (now % 5000 < 400 && now % 200 < 100) ? 1000 : 0; break;
    default: break;
  }
  if (quiet) hz = 0;

  bool green = level == SAFE;
  bool yellow = level == WARNING || (level == FAULT && blink);
  bool red = level == DANGER && blink;

  if (selfTest) {
    green = yellow = red = true;
    hz = blink ? 2700 : 2000;
  }
  digitalWrite(PIN_GREEN, green);
  digitalWrite(PIN_YELLOW, yellow);
  digitalWrite(PIN_RED, red);
  setSound(hz);
}

// Called very often, so buttons and the siren keep working during measurements.
void service() {
  Press t = readButton(testButton);
  if (t == RELEASED) { selfTest = true; selfTestAt = millis(); }
  if (t == HELD) { demo = !demo; load.reset(); clampFault = false; amps = 0; }
  if (readButton(muteButton) == PRESSED) mute.press(level, millis());
  updateLightsAndSound();
}

// ---------- Measuring ----------
void findSensors() {
  tempBus.begin();
  tempBus.setWaitForConversion(false);
  sensorCount = 0;
  uint8_t found = tempBus.getDeviceCount();
  for (uint8_t i = 0; i < found && sensorCount < MAX_SENSORS; i++) {
    if (tempBus.getAddress(sensorAddress[sensorCount], i)) sensorCount++;
  }
  tempBus.requestTemperatures();
  tempAskedAt = millis();
}

// The DS18B20 needs 0.75 s for each reading, so ask now and collect it later.
void readTemperatures() {
  if (millis() - tempAskedAt < 800) return;
  if (sensorCount == 0) { tempFault = true; findSensors(); return; }

  bool anyBad = false, anyGood = false;
  float hottest = -100;
  for (uint8_t i = 0; i < sensorCount; i++) {
    float c = tempBus.getTempC(sensorAddress[i]);
    if (c <= DEVICE_DISCONNECTED_C || c > 125) { anyBad = true; continue; }
    anyGood = true;
    if (c > hottest) { hottest = c; hottestIndex = i; }
  }
  tempFault = anyBad;
  if (anyGood) {
    hottestC = hottest;
    haveTemp = true;
    heat.update(hottestC, TEMP_WARN_C, TEMP_DANGER_C, TEMP_MARGIN_C, millis());
  }
  tempBus.requestTemperatures();
  tempAskedAt = millis();
}

// Mains current is a wave. Sample it for 200 ms (10 waves at 50 Hz, 12 at
// 60 Hz) and work out the RMS value, the number an ammeter would show.
void readCurrent() {
  uint16_t knob = analogRead(PIN_KNOB);
  int32_t sum = 0;
  uint32_t sumSquares = 0;
  uint16_t n = 0;

  analogRead(PIN_CLAMP);  // throw away the first reading after changing pin
  uint32_t start = millis();
  while (millis() - start < 200) {
    int16_t x = (int16_t)analogRead(PIN_CLAMP) - 512;
    sum += x;
    sumSquares += (int32_t)x * x;
    n++;
    service();
  }

  if (demo) {
    amps = knob * DEMO_MAX_A / 1023.0;
    limitA = DEMO_LIMIT_A;
    clampFault = false;
  } else {
    float mean = (float)sum / n;
    // The two 10k resistors hold A0 near the middle (2.5 V). If it is far
    // away from there, that part of the circuit is wired wrongly.
    clampFault = fabs(mean) > 100;
    float variance = (float)sumSquares / n - mean * mean;
    float volts = sqrt(variance > 0 ? variance : 0) * 5.0 / 1024.0;
    amps = volts / BURDEN_OHMS * CLAMP_TURNS * CALIBRATION;
    if (amps < NOISE_FLOOR_A) amps = 0;
    limitA = LIMIT_MIN_A + knob * (LIMIT_MAX_A - LIMIT_MIN_A) / 1023.0;
  }
  if (!clampFault) {
    load.update(amps, limitA * CURRENT_WARN_PART, limitA, CURRENT_MARGIN_A, millis());
  }
}

// ---------- Screen ----------
void drawScreen() {
  const bool quiet = mute.active(level, millis());
  oled.firstPage();
  do {
    oled.setFont(u8g2_font_helvB12_tr);
    oled.setCursor(0, 13);
    if (selfTest) oled.print(F("SELF TEST"));
    else if (level == DANGER) oled.print(F("DANGER!"));
    else if (level == FAULT) oled.print(F("FAULT"));
    else if (level == WARNING) oled.print(F("WARNING"));
    else oled.print(F("SAFE"));

    oled.setFont(u8g2_font_6x12_tr);
    oled.setCursor(98, 8);
    if (demo) oled.print(F("DEMO"));
    oled.setCursor(98, 17);
    if (quiet) oled.print(F("MUTED"));
    oled.drawHLine(0, 19, 128);

    oled.setCursor(0, 31);
    oled.print(F("Heat:  "));
    if (haveTemp) { oled.print(hottestC, 1); oled.print(F(" C")); }
    else oled.print(F("--"));
    if (sensorCount > 1) { oled.print(F("  #")); oled.print(hottestIndex + 1); }

    oled.setCursor(0, 42);
    oled.print(F("Now:   "));
    if (clampFault) oled.print(F("--"));
    else {
      oled.print(amps, 1); oled.print(F(" A ~"));
      oled.print((int)(amps * MAINS_VOLTS)); oled.print('W');
    }
    oled.setCursor(0, 53);
    oled.print(F("Limit: "));
    oled.print(limitA, 1); oled.print(F(" A"));

    oled.setCursor(0, 64);
    if (tempFault) oled.print(F("CHECK HEAT SENSOR"));
    else if (clampFault) oled.print(F("CHECK CLAMP CIRCUIT"));
    else if (level != SAFE) {
      bool hot = heat.level() == level, over = load.level() == level;
      if (hot && over) oled.print(F("HOT + TOO MUCH POWER"));
      else if (hot) oled.print(F("WIRE IS HOT"));
      else oled.print(F("TOO MUCH POWER"));
    }
    service();
  } while (oled.nextPage());
}

// One line per second. Copy it into a spreadsheet to make a graph.
void logToSerial() {
  if (millis() - lastLogAt < 1000) return;
  lastLogAt = millis();
  Serial.print(millis() / 1000); Serial.print(',');
  if (haveTemp && !tempFault) Serial.print(hottestC, 1);
  Serial.print(',');
  if (!clampFault) Serial.print(amps, 2);
  Serial.print(','); Serial.print(limitA, 1);
  Serial.print(',');
  Serial.print(level == DANGER ? F("DANGER") : level == FAULT ? F("FAULT")
               : level == WARNING ? F("WARNING") : F("SAFE"));
  Serial.println(demo ? F(",demo") : F(",real"));
}

// ---------- Main program ----------
void setup() {
  pinMode(PIN_GREEN, OUTPUT);
  pinMode(PIN_YELLOW, OUTPUT);
  pinMode(PIN_RED, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_TEST, INPUT_PULLUP);
  pinMode(PIN_MUTE, INPUT_PULLUP);

  Serial.begin(9600);
  Serial.println(F("seconds,temp_c,amps,limit_a,status,mode"));
  oled.begin();
  findSensors();
  wdt_enable(WDTO_4S);  // restart by itself if the program ever freezes
}

void loop() {
  wdt_reset();
  readCurrent();
  readTemperatures();

  Level l = worst(heat.level(), load.level());
  // Never show SAFE while a sensor is missing.
  if (tempFault || clampFault || !haveTemp) l = worst(l, FAULT);
  level = l;

  service();
  drawScreen();
  logToSerial();
}
