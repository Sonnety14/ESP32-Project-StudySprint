#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

namespace {
constexpr uint8_t PIN_I2C_SDA = 4;
constexpr uint8_t PIN_I2C_SCL = 5;

constexpr uint8_t PIN_BUTTON_SW1 = 0;
constexpr uint8_t PIN_BUTTON_SW2 = 1;
constexpr uint8_t PIN_BUTTON_SW3 = 3;

constexpr uint8_t SCREEN_WIDTH = 128;
constexpr uint8_t SCREEN_HEIGHT = 64;
constexpr int8_t OLED_RESET = -1;
constexpr uint8_t OLED_ADDR_PRIMARY = 0x3C;
constexpr uint8_t OLED_ADDR_FALLBACK = 0x3D;

constexpr unsigned long BUTTON_DEBOUNCE_MS = 40;
constexpr unsigned long SCREEN_REFRESH_MS = 100;
constexpr unsigned long SERIAL_PRINT_MS = 1000;
constexpr uint8_t PAGE_COUNT = 3;

constexpr uint8_t PROBE_PIN_COUNT = 5;
const uint8_t PROBE_PINS[PROBE_PIN_COUNT] = {0, 1, 3, 8, 9};
const char* const PROBE_PIN_NAMES[PROBE_PIN_COUNT] = {
    "GPIO0", "GPIO1", "GPIO3", "GPIO8", "GPIO9"};
}  // namespace

struct Button {
  uint8_t pin;
  const char* name;
  bool activeLow;
  unsigned long debounceMs;
  bool stableState = HIGH;
  bool lastReading = HIGH;
  bool pressedEvent = false;
  bool releasedEvent = false;
  unsigned long lastChangeMs = 0;

  Button(
      uint8_t buttonPin,
      const char* buttonName,
      bool buttonActiveLow,
      unsigned long buttonDebounceMs)
      : pin(buttonPin),
        name(buttonName),
        activeLow(buttonActiveLow),
        debounceMs(buttonDebounceMs) {}

  void begin(uint8_t mode) {
    pinMode(pin, mode);
    stableState = digitalRead(pin);
    lastReading = stableState;
    lastChangeMs = millis();
    pressedEvent = false;
    releasedEvent = false;
  }

  void update(unsigned long now) {
    pressedEvent = false;
    releasedEvent = false;

    const bool reading = digitalRead(pin);
    if (reading != lastReading) {
      lastReading = reading;
      lastChangeMs = now;
    }

    if ((now - lastChangeMs) >= debounceMs && stableState != lastReading) {
      stableState = lastReading;
      if (isPressed()) {
        pressedEvent = true;
      } else {
        releasedEvent = true;
      }
    }
  }

  bool isPressed() const {
    return activeLow ? (stableState == LOW) : (stableState == HIGH);
  }
};

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

Button buttonSw1{PIN_BUTTON_SW1, "SW1", true, BUTTON_DEBOUNCE_MS};
Button buttonSw2{PIN_BUTTON_SW2, "SW2", true, BUTTON_DEBOUNCE_MS};
Button buttonSw3{PIN_BUTTON_SW3, "SW3", true, BUTTON_DEBOUNCE_MS};

bool oledReady = false;
uint8_t oledAddress = OLED_ADDR_PRIMARY;

bool studyRunning = false;
bool reminderMuted = false;
uint8_t currentPage = 0;

const char* lastButtonEvent = "None";
unsigned long lastButtonEventMs = 0;
unsigned long sw1PressCount = 0;
unsigned long sw2PressCount = 0;
unsigned long sw3PressCount = 0;

unsigned long lastScreenRefresh = 0;
unsigned long lastSerialPrint = 0;

int probeLastLevels[PROBE_PIN_COUNT] = {HIGH, HIGH, HIGH, HIGH, HIGH};
unsigned long probeLastChangeMs[PROBE_PIN_COUNT] = {0, 0, 0, 0, 0};

const char* boolText(bool value) {
  return value ? "Yes" : "No";
}

const char* buttonStateText(const Button& button) {
  return button.isPressed() ? "Pressed" : "Released";
}

int buttonRawLevel(const Button& button) {
  return digitalRead(button.pin);
}

const char* levelText(int level) {
  return level == LOW ? "LOW" : "HIGH";
}

void setupProbePins() {
  Serial.println("Probe pins:");
  for (uint8_t i = 0; i < PROBE_PIN_COUNT; ++i) {
    pinMode(PROBE_PINS[i], INPUT_PULLUP);
    probeLastLevels[i] = digitalRead(PROBE_PINS[i]);
    probeLastChangeMs[i] = millis();
    Serial.printf("  %s = %s\n", PROBE_PIN_NAMES[i], levelText(probeLastLevels[i]));
  }
}

void updateProbePins() {
  const unsigned long now = millis();

  for (uint8_t i = 0; i < PROBE_PIN_COUNT; ++i) {
    const int level = digitalRead(PROBE_PINS[i]);
    if (level != probeLastLevels[i]) {
      probeLastLevels[i] = level;
      probeLastChangeMs[i] = now;
      Serial.printf("Probe change: %s -> %s\n", PROBE_PIN_NAMES[i], levelText(level));
    }
  }
}

bool i2cDeviceExists(uint8_t address) {
  Wire.beginTransmission(address);
  return Wire.endTransmission() == 0;
}

void printI2cScan() {
  Serial.println("I2C scan start...");
  bool foundAny = false;

  for (uint8_t address = 1; address < 127; ++address) {
    Wire.beginTransmission(address);
    if (Wire.endTransmission() == 0) {
      foundAny = true;
      Serial.printf("  Found I2C device at 0x%02X\n", address);
    }
  }

  if (!foundAny) {
    Serial.println("  No I2C devices found.");
  }
}

void setupPins() {
  Serial.println("Pin config:");
  Serial.printf("  OLED SDA = GPIO%u\n", PIN_I2C_SDA);
  Serial.printf("  OLED SCL = GPIO%u\n", PIN_I2C_SCL);
  Serial.printf("  SW1 = GPIO%u (do not hold during power-on)\n", PIN_BUTTON_SW1);
  Serial.printf("  SW2 = GPIO%u\n", PIN_BUTTON_SW2);
  Serial.printf("  SW3 = GPIO%u\n", PIN_BUTTON_SW3);

  buttonSw1.begin(INPUT_PULLUP);
  buttonSw2.begin(INPUT_PULLUP);
  buttonSw3.begin(INPUT_PULLUP);
  setupProbePins();
}

void setupOLED() {
  Serial.printf("OLED init: SDA=GPIO%u, SCL=GPIO%u\n", PIN_I2C_SDA, PIN_I2C_SCL);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  printI2cScan();

  if (i2cDeviceExists(OLED_ADDR_PRIMARY)) {
    oledAddress = OLED_ADDR_PRIMARY;
  } else if (i2cDeviceExists(OLED_ADDR_FALLBACK)) {
    oledAddress = OLED_ADDR_FALLBACK;
  } else {
    Serial.println("OLED not detected at 0x3C or 0x3D.");
    oledReady = false;
    return;
  }

  if (!display.begin(SSD1306_SWITCHCAPVCC, oledAddress)) {
    Serial.println("OLED begin() failed, continue with Serial only.");
    oledReady = false;
    return;
  }

  oledReady = true;
  Serial.printf("OLED init success at 0x%02X\n", oledAddress);
}

void recordButtonEvent(const char* name, unsigned long now) {
  lastButtonEvent = name;
  lastButtonEventMs = now;
}

void updateButtons() {
  const unsigned long now = millis();

  buttonSw1.update(now);
  buttonSw2.update(now);
  buttonSw3.update(now);

  if (buttonSw1.pressedEvent) {
    studyRunning = !studyRunning;
    ++sw1PressCount;
    recordButtonEvent(buttonSw1.name, now);
    Serial.printf("%s pressed -> studyRunning=%s\n", buttonSw1.name, boolText(studyRunning));
  }

  if (buttonSw2.pressedEvent) {
    currentPage = (currentPage + 1) % PAGE_COUNT;
    ++sw2PressCount;
    recordButtonEvent(buttonSw2.name, now);
    Serial.printf("%s pressed -> page=%u\n", buttonSw2.name, currentPage);
  }

  if (buttonSw3.pressedEvent) {
    reminderMuted = !reminderMuted;
    ++sw3PressCount;
    recordButtonEvent(buttonSw3.name, now);
    Serial.printf("%s pressed -> reminderMuted=%s\n", buttonSw3.name, boolText(reminderMuted));
  }
}

void drawPage0() {
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.println("Button Debounce Test");
  display.printf("Page: %u/%u\n", currentPage + 1, PAGE_COUNT);
  display.printf("SW1 Run : %s\n", studyRunning ? "Running" : "Paused");
  display.printf("SW2 Page: %u\n", currentPage);
  display.printf("SW3 Mute: %s\n", reminderMuted ? "Yes" : "No");
  display.printf("Last: %s", lastButtonEvent);
}

void drawPage1() {
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.println("Live Button State");
  display.printf("%s %s %s\n",
                 buttonSw1.name,
                 levelText(buttonRawLevel(buttonSw1)),
                 buttonStateText(buttonSw1));
  display.printf("%s %s %s\n",
                 buttonSw2.name,
                 levelText(buttonRawLevel(buttonSw2)),
                 buttonStateText(buttonSw2));
  display.printf("%s %s %s\n",
                 buttonSw3.name,
                 levelText(buttonRawLevel(buttonSw3)),
                 buttonStateText(buttonSw3));
  display.println("Press=LOW Pullup=On");
  display.println("Debounce=40ms");
}

void drawPage2() {
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.println("GPIO Probe");
  display.printf("0:%s 1:%s\n", levelText(digitalRead(0)), levelText(digitalRead(1)));
  display.printf("3:%s 8:%s\n", levelText(digitalRead(3)), levelText(digitalRead(8)));
  display.printf("9:%s\n", levelText(digitalRead(9)));
  display.printf("SW cnt:%lu/%lu/%lu\n", sw1PressCount, sw2PressCount, sw3PressCount);
  display.printf("Last:%s", lastButtonEvent);
}

void drawOLED() {
  if (!oledReady) {
    return;
  }

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  switch (currentPage) {
    case 0:
      drawPage0();
      break;
    case 1:
      drawPage1();
      break;
    case 2:
    default:
      drawPage2();
      break;
  }

  display.display();
}

void printDebug() {
  Serial.printf(
      "page=%u running=%s muted=%s sw1Raw=%s sw1=%s sw2Raw=%s sw2=%s sw3Raw=%s sw3=%s "
      "counts=[%lu,%lu,%lu] last=%s\n",
      currentPage,
      studyRunning ? "true" : "false",
      reminderMuted ? "true" : "false",
      levelText(buttonRawLevel(buttonSw1)),
      buttonStateText(buttonSw1),
      levelText(buttonRawLevel(buttonSw2)),
      buttonStateText(buttonSw2),
      levelText(buttonRawLevel(buttonSw3)),
      buttonStateText(buttonSw3),
      sw1PressCount,
      sw2PressCount,
      sw3PressCount,
      lastButtonEvent);
}

void setup() {
  Serial.begin(115200);
  delay(50);

  Serial.println();
  Serial.println("=== ESP32-C3 Button Debounce Test ===");
  setupPins();
  setupOLED();
  drawOLED();
  printDebug();
}

void loop() {
  const unsigned long now = millis();

  updateProbePins();
  updateButtons();

  if (now - lastScreenRefresh >= SCREEN_REFRESH_MS) {
    lastScreenRefresh = now;
    drawOLED();
  }

  if (now - lastSerialPrint >= SERIAL_PRINT_MS) {
    lastSerialPrint = now;
    printDebug();
  }
}
