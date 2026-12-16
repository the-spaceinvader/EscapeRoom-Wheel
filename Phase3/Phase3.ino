/*
 * Project:     Wheel
 * Phase:       3 - Webapp (access point, settings, calibration, debugging)
 * Hardware:    M5Stack AtomS3 Lite + Atomic Port ABC Base + 3 x HALL Unit
 *              + Unit HBridge v1.1 (I2C, on the Grove port) + 12 V DC motor
 *              (Cytron Power Window Motor) coupled to the cylinder
 *              + Unit Relay (lock) + external push button
 * Wiring:      HALL units on the white wire: object GPIO39 (Port A),
 *              0 deg GPIO8 (Port B), 180 deg GPIO6 (Port C).
 *              Unit Relay on the Port C yellow wire (GPIO5).
 *              External button between the Port B yellow wire (GPIO7)
 *              and GND. Port B and C are shared through a Y cable or Unit Hub.
 * Author:      <author>
 * Date:        <date>
 *
 * Description: Full game sequence of the Master, see SPEC.md:
 *              The game starts when the object is PLACED (present for the
 *              stability time); the rearm needs it removed for the same time.
 *              Armed -> Rotating (0 -> 180) -> Open -> Returning (180 -> 0)
 *              -> Rearm -> Armed, plus the start-up logic and the faults.
 *              A sensor is "active" when a magnet is detected (pin LOW).
 *              The relay is HIGH = active, at rest from the start of setup()
 *              and latched from the arrival at 180 deg until the rearm.
 *              The short press of either button (on-board or external)
 *              returns the cylinder to 0 deg (state Open or Fault). After a
 *              maximum rotation time fault it also returns by itself, once,
 *              5 s later. The long
 *              press (3 s) of the on-board button switches the Wi-Fi access
 *              point and the webapp on or off; the long press of the external
 *              button opens the lock (relay active), with the motor idle.
 *              The motor current is NOT read (see Phase1.ino). The only motor
 *              protection is the maximum rotation time.
 *              Settings (stability time, maximum rotation time, slow approach
 *              on/off and its start time) persist in NVS.
 *              LED states: white = start-up / waiting for the object to be
 *              removed,
 *              green = armed, yellow = rotating, blue = open / rearm,
 *              red = fault. Magenta overrides the state colour: 3 fast blinks
 *              when the long press is recognised, then pulses while the AP is
 *              on (1 long = no client, 2 short = client connected).
 *
 *              Threads:
 *                - loop() (core 1): game, motor, relay, buttons, LED. Only this
 *                  code writes the settings, the game state and the outputs.
 *                - serverTask (core 0): access point and web server. It never
 *                  touches the game; it reads a snapshot and leaves requests
 *                  that loop() applies.
 */

#include <Arduino.h>
#include <Wire.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WebServer.h>
#include "M5UnitHbridge.h"
#include "WebPage.h"

// ---------------------------------------------------------------------------
// Build flags
// ---------------------------------------------------------------------------
#define DEBUG_SERIAL      1   // 1 = print values and state changes on Serial
#define USE_STOP_RAMP     1   // 1 = duty ramp before the STOP (SPEC.md), 0 = STOP at once

// ---------------------------------------------------------------------------
// Settings (factory values and intervals from SPEC.md)
// ---------------------------------------------------------------------------
constexpr uint32_t FACTORY_STABILITY_MS = 3000;
constexpr uint32_t FACTORY_MAX_ROTATION_MS = 3000;
constexpr uint32_t MIN_SETTING_MS = 2000;
constexpr uint32_t MAX_SETTING_MS = 5000;
constexpr uint32_t SETTING_STEP_MS = 500;
constexpr bool FACTORY_SLOW_APPROACH = true;
// Slow approach: after the start time the duty goes down from PWM_PERCENT to the
// fixed approach duty, in steps of SLOW_STEP_PERCENT
constexpr uint32_t FACTORY_SLOW_AFTER_MS = 1200;
constexpr uint32_t MIN_SLOW_AFTER_MS = 800;
constexpr uint32_t MAX_SLOW_AFTER_MS = 2000;
constexpr uint32_t SLOW_AFTER_STEP_MS = 100;
constexpr uint8_t  SLOW_DUTY = 30;
constexpr uint8_t  SLOW_STEP_PERCENT = 5;

struct Settings {
  uint32_t stabilityMs;
  uint32_t maxRotationMs;
  bool slowApproach;   // slow down before reaching the HALL
  uint32_t slowAfterMs;  // rotation time at which the slow approach starts
};

Settings settings;
Preferences prefs;

// ---------------------------------------------------------------------------
// Motor settings (SPEC.md)
// ---------------------------------------------------------------------------
constexpr uint8_t  PWM_PERCENT = 40;
constexpr uint16_t PWM_FREQ_HZ = 2000;

// Duty cycle steps written before the STOP, each held for RAMP_STEP_MS
constexpr uint8_t RAMP_PERCENTS[] = {35, 30, 25, 20};
constexpr uint8_t RAMP_STEPS = sizeof(RAMP_PERCENTS) / sizeof(RAMP_PERCENTS[0]);

// Motor direction that moves the cylinder towards 180 degrees (confirmed on the
// bench in phase 1: FORWARD turns towards 180)
constexpr hbridge_direction_t DIRECTION_TO_180 = HBRIDGE_FORWARD;
constexpr hbridge_direction_t DIRECTION_TO_0 =
    (DIRECTION_TO_180 == HBRIDGE_FORWARD) ? HBRIDGE_BACKWARD : HBRIDGE_FORWARD;

// ---------------------------------------------------------------------------
// Hardware
// ---------------------------------------------------------------------------
constexpr uint8_t SENSOR_COUNT = 3;
constexpr uint8_t SENSOR_OBJECT = 0;
constexpr uint8_t SENSOR_0_DEG = 1;
constexpr uint8_t SENSOR_180_DEG = 2;
constexpr uint8_t SENSOR_PINS[SENSOR_COUNT] = {39, 8, 6};  // Port A, B, C
constexpr const char* SENSOR_NAMES[SENSOR_COUNT] = {"Object", "0 deg", "180 deg"};

constexpr uint8_t  HBRIDGE_SDA_PIN = 2;          // Grove yellow
constexpr uint8_t  HBRIDGE_SCL_PIN = 1;          // Grove white
constexpr uint32_t HBRIDGE_I2C_HZ = 100000L;

constexpr uint8_t BUTTON_PIN = 41;               // AtomS3 Lite button, active LOW
constexpr uint8_t LED_PIN = 35;                  // AtomS3 Lite WS2812
constexpr uint8_t EXT_BUTTON_PIN = 7;            // Port B yellow, active LOW

constexpr uint8_t RELAY_PIN = 5;                 // Port C yellow (DIN)
constexpr uint8_t RELAY_ON  = HIGH;              // NO and COM connected
constexpr uint8_t RELAY_OFF = LOW;               // rest state

// ---------------------------------------------------------------------------
// Timing
// ---------------------------------------------------------------------------
constexpr unsigned long SERIAL_BAUD = 115200;
constexpr unsigned long BUTTON_DEBOUNCE_MS = 50;
constexpr unsigned long BUTTON_LONG_PRESS_MS = 3000;
constexpr unsigned long HBRIDGE_RETRY_MS = 1000;
constexpr unsigned long RAMP_STEP_MS = 100;
constexpr unsigned long FAULT_AUTO_RETURN_MS = 5000;  // after a timeout fault

// STOP confirmation: write STOP, read the direction back, repeat if needed
constexpr uint8_t       STOP_MAX_TRIES = 5;
constexpr unsigned long STOP_RETRY_MS = 20;
constexpr unsigned long STOP_REPEAT_MS = 500;    // when all the tries failed

// ---------------------------------------------------------------------------
// Access point and LED
// ---------------------------------------------------------------------------
constexpr char AP_SSID[]     = "Wheel";
constexpr char AP_PASSWORD[] = "mission2escape";

constexpr unsigned long SNAPSHOT_PERIOD_MS = 50;
constexpr unsigned long AP_IDLE_TIMEOUT_MS = 5UL * 60UL * 1000UL;  // AP off with no client

// Access point LED pattern (same timing as EscapeRoom-HALLtoRelay, in magenta)
constexpr unsigned long LED_CONFIRM_BLINK_MS = 100;   // long press: 3 fast blinks
constexpr uint8_t       LED_CONFIRM_BLINKS   = 3;
constexpr unsigned long LED_AP_CYCLE_MS      = 3000;
constexpr unsigned long LED_AP_LONG_MS       = 1000;  // no client: 1 long pulse
constexpr unsigned long LED_AP_SHORT_MS      = 250;   // with a client: 2 short pulses
constexpr unsigned long LED_AP_SHORT_GAP_MS  = 500;   // start of the second short pulse
constexpr uint8_t       LED_AP_LEVEL         = 24;

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
enum class GameState : uint8_t {
  WaitingObject,   // at 0 deg, object present: waiting for it to be removed to arm
  Armed,
  Rotating,        // towards 180 deg
  Open,            // at 180 deg, relay active, waiting for the short press
  Returning,       // towards 0 deg
  Rearm,           // at 0 deg, relay active, waiting for the object to be removed
  Fault
};

constexpr const char* STATE_NAMES[] = {
  "WAITING_OBJECT", "ARMED", "ROTATING", "OPEN", "RETURNING", "REARM", "FAULT"
};

enum MotorState : uint8_t {
  MOTOR_IDLE,
  MOTOR_RUNNING,
  MOTOR_RAMPING,
  MOTOR_STOP_PENDING   // STOP not confirmed yet, trying again
};

enum StopReason : uint8_t {
  STOP_AT_HALL,
  STOP_BY_TIMEOUT,
  STOP_BOTH_HALL       // both limit switches active
};

// One debounce state per button
struct Button {
  uint8_t pin;
  const char* name;
  bool pressed;
  bool longReported;
  unsigned long pressStartMs;
  unsigned long changeStartMs;
};

// Last error, kept in RAM only (shown by the webapp)
enum class ErrorKind : uint8_t {
  None,
  TimeoutTo0,
  TimeoutTo180,
  BothHall,
  StopNotConfirmed
};

// Debugging commands of the webapp
enum class Command : uint8_t { None, RotateTo0, RotateTo180, RelayOn, RelayOff };

// Data read by the server task (protected by sharedMutex)
struct Snapshot {
  Settings  settings;
  GameState state;
  bool      motorIdle;
  bool      relayOn;
  bool      sensors[SENSOR_COUNT];   // true = magnet detected (ON)
  ErrorKind error;
  unsigned long errorAtMs;
};

M5UnitHbridge hbridge;

GameState gameState = GameState::WaitingObject;
bool relayActive = false;

// -1 = not read yet, 0 = inactive, 1 = active
int8_t lastSensorState[SENSOR_COUNT];

// Object stability counting
bool objectHeld = false;
unsigned long objectHeldStartMs = 0;

// Motor
MotorState motorState = MOTOR_IDLE;
StopReason stopReason = STOP_AT_HALL;
bool motorTargetIs180 = true;
unsigned long rotationStartMs = 0;
unsigned long rotationMs = 0;             // taken when the STOP is ordered
unsigned long stopStartMs = 0;
unsigned long stopRetryStartMs = 0;
unsigned long rampStepStartMs = 0;
uint8_t rampIndex = 0;
uint8_t slowIndex = 0;                    // slow approach steps already written
uint8_t dutyPercent = PWM_PERCENT;        // duty now written to the HBridge

// Automatic return after a timeout fault: one attempt until the cylinder
// arrives at 0 or 180 deg again
bool autoReturnPending = false;
bool autoReturnUsed = false;
unsigned long faultStartMs = 0;

// Last error
ErrorKind lastError = ErrorKind::None;
unsigned long lastErrorAtMs = 0;

// Shared with the server task
SemaphoreHandle_t sharedMutex;
Snapshot snapshot;
Settings pendingSettings;
bool pendingSettingsFlag = false;
Command pendingCommand = Command::None;

volatile bool apWanted = false;    // set by the button, applied by serverTask
volatile uint8_t apClients = 0;    // stations on the AP, updated by serverTask

// Long press confirmation blinks
bool ledConfirmActive = false;
unsigned long ledConfirmStartMs = 0;

WebServer server(80);

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
uint16_t dutyToSpeed16Bits(uint8_t percent) {
  return static_cast<uint16_t>((static_cast<uint32_t>(percent) * 65535UL + 50UL) / 100UL);
}

uint8_t targetSensor() {
  return motorTargetIs180 ? SENSOR_180_DEG : SENSOR_0_DEG;
}

// ---------------------------------------------------------------------------
// Settings persistence
// ---------------------------------------------------------------------------
bool settingValid(uint32_t valueMs) {
  return valueMs >= MIN_SETTING_MS && valueMs <= MAX_SETTING_MS &&
         (valueMs % SETTING_STEP_MS) == 0;
}

bool slowValid(uint32_t afterMs) {
  return afterMs >= MIN_SLOW_AFTER_MS && afterMs <= MAX_SLOW_AFTER_MS &&
         (afterMs % SLOW_AFTER_STEP_MS) == 0;
}

bool settingsValid(const Settings& s) {
  return settingValid(s.stabilityMs) && settingValid(s.maxRotationMs) &&
         slowValid(s.slowAfterMs);
}

void saveSettings(const Settings& s) {
  prefs.begin("wheel", false);
  // Write only what changed, to spare the flash
  if (prefs.getULong("stab_ms", 0) != s.stabilityMs)  prefs.putULong("stab_ms", s.stabilityMs);
  if (prefs.getULong("rot_ms", 0) != s.maxRotationMs) prefs.putULong("rot_ms", s.maxRotationMs);
  if (prefs.getBool("slow", !s.slowApproach) != s.slowApproach) prefs.putBool("slow", s.slowApproach);
  if (prefs.getULong("slow_ms", 0) != s.slowAfterMs)            prefs.putULong("slow_ms", s.slowAfterMs);
  prefs.end();
}

void loadSettings() {
  Settings loaded;
  prefs.begin("wheel", true);
  loaded.stabilityMs = prefs.getULong("stab_ms", FACTORY_STABILITY_MS);
  loaded.maxRotationMs = prefs.getULong("rot_ms", FACTORY_MAX_ROTATION_MS);
  loaded.slowApproach = prefs.getBool("slow", FACTORY_SLOW_APPROACH);
  loaded.slowAfterMs = prefs.getULong("slow_ms", FACTORY_SLOW_AFTER_MS);
  prefs.end();

  if (!settingsValid(loaded)) {
    loaded.stabilityMs = FACTORY_STABILITY_MS;
    loaded.maxRotationMs = FACTORY_MAX_ROTATION_MS;
    loaded.slowAfterMs = FACTORY_SLOW_AFTER_MS;
  }
  settings = loaded;
}

void printSettings() {
#if DEBUG_SERIAL
  Serial.printf("Settings: stability=%lu ms, maximum rotation time=%lu ms, "
                "slow approach %s (at %lu ms)\n",
                static_cast<unsigned long>(settings.stabilityMs),
                static_cast<unsigned long>(settings.maxRotationMs),
                settings.slowApproach ? "on" : "off",
                static_cast<unsigned long>(settings.slowAfterMs));
#endif
}

// ---------------------------------------------------------------------------
// LED
// ---------------------------------------------------------------------------
// Writes the LED only when the colour changes
void writeLed(uint8_t r, uint8_t g, uint8_t b) {
  static uint32_t lastColor = 0xFFFFFFFF;
  const uint32_t color = (static_cast<uint32_t>(r) << 16) |
                         (static_cast<uint32_t>(g) << 8) | b;
  if (color == lastColor) return;
  lastColor = color;
  neopixelWrite(LED_PIN, r, g, b);
}

// True while the AP pulse is on: 1 long pulse per cycle without clients,
// 2 short pulses per cycle with at least one client
bool apPulseOn(unsigned long now) {
  const unsigned long phase = now % LED_AP_CYCLE_MS;
  if (apClients == 0) return phase < LED_AP_LONG_MS;
  return phase < LED_AP_SHORT_MS ||
         (phase >= LED_AP_SHORT_GAP_MS && phase < LED_AP_SHORT_GAP_MS + LED_AP_SHORT_MS);
}

// State colour, overridden by magenta for the access point
void updateLed() {
  const unsigned long now = millis();
  if (ledConfirmActive) {
    const unsigned long elapsed = now - ledConfirmStartMs;
    if (elapsed < 2UL * LED_CONFIRM_BLINKS * LED_CONFIRM_BLINK_MS) {
      if ((elapsed / LED_CONFIRM_BLINK_MS) % 2 == 0) writeLed(LED_AP_LEVEL, 0, LED_AP_LEVEL);
      else                                           writeLed(0, 0, 0);
      return;
    }
    ledConfirmActive = false;
  }
  if (apWanted && apPulseOn(now)) {
    writeLed(LED_AP_LEVEL, 0, LED_AP_LEVEL);
    return;
  }

  uint8_t r = 0, g = 0, b = 0;
  switch (gameState) {
    case GameState::WaitingObject: r = 12; g = 12; b = 12; break;   // white
    case GameState::Armed:         g = 20; break;                    // green
    case GameState::Rotating:
    case GameState::Returning:     r = 20; g = 12; break;            // yellow
    case GameState::Open:
    case GameState::Rearm:         b = 20; break;                    // blue
    case GameState::Fault:         r = 24; break;                    // red
  }
  writeLed(r, g, b);
}

// ---------------------------------------------------------------------------
// Sensors
// ---------------------------------------------------------------------------
void initSensors() {
  for (uint8_t i = 0; i < SENSOR_COUNT; i++) {
    lastSensorState[i] = -1;
    pinMode(SENSOR_PINS[i], INPUT);  // as in the official M5Stack HALL example
  }
}

bool readSensorActive(uint8_t index) {
  return digitalRead(SENSOR_PINS[index]) == LOW;
}

bool bothLimitSwitchesActive() {
  return readSensorActive(SENSOR_0_DEG) && readSensorActive(SENSOR_180_DEG);
}

void updateSensors() {
  for (uint8_t i = 0; i < SENSOR_COUNT; i++) {
    const int8_t state = readSensorActive(i) ? 1 : 0;
    if (state != lastSensorState[i]) {
      lastSensorState[i] = state;
#if DEBUG_SERIAL
      Serial.printf("%s (GPIO %u): %s\n", SENSOR_NAMES[i], SENSOR_PINS[i],
                    state == 1 ? "ACTIVE" : "inactive");
#endif
    }
  }
}

// True once the object has been in the wanted state for the stability time;
// any change restarts the count.
bool objectStable(bool wantPresent) {
  if (readSensorActive(SENSOR_OBJECT) != wantPresent) {
    objectHeld = false;
    return false;
  }
  const unsigned long now = millis();
  if (!objectHeld) {
    objectHeld = true;
    objectHeldStartMs = now;
  }
  return (now - objectHeldStartMs) >= settings.stabilityMs;
}

// ---------------------------------------------------------------------------
// Relay
// ---------------------------------------------------------------------------
void setRelay(bool on) {
  if (relayActive == on) return;
  relayActive = on;
  digitalWrite(RELAY_PIN, on ? RELAY_ON : RELAY_OFF);
#if DEBUG_SERIAL
  Serial.printf("Relay %s\n", on ? "ON" : "OFF");
#endif
}

// ---------------------------------------------------------------------------
// Game state
// ---------------------------------------------------------------------------
void recordError(ErrorKind kind) {
  lastError = kind;
  lastErrorAtMs = millis();
}

void setGameState(GameState next) {
  gameState = next;
  objectHeld = false;
#if DEBUG_SERIAL
  Serial.printf("State: %s\n", STATE_NAMES[static_cast<uint8_t>(next)]);
#endif
  updateLed();
}

void enterFault(bool openRelay) {
  setGameState(GameState::Fault);
  autoReturnPending = false;
  // A fault on the way to 180 deg opens the door anyway
  if (openRelay) setRelay(true);
}

// The cylinder is now at 180 or 0 deg and the motor is stopped
void onArrived(bool at180) {
  autoReturnUsed = false;
  if (at180) {
    setGameState(GameState::Open);
    setRelay(true);
  } else if (relayActive) {
    setGameState(GameState::Rearm);
  } else {
    setGameState(readSensorActive(SENSOR_OBJECT) ? GameState::WaitingObject
                                                 : GameState::Armed);
  }
}

// ---------------------------------------------------------------------------
// Checked I2C access to the HBridge (the library ignores I2C errors)
// ---------------------------------------------------------------------------
// Writes one byte to a register. Returns true only if the HBridge acknowledged.
bool writeRegisterByte(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(static_cast<uint8_t>(HBRIDGE_I2C_ADDR));
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

// Reads length bytes from a register. Returns true only if the register address
// was acknowledged and all the requested bytes were received.
bool readRegister(uint8_t reg, uint8_t* buffer, uint8_t length) {
  Wire.beginTransmission(static_cast<uint8_t>(HBRIDGE_I2C_ADDR));
  Wire.write(reg);
  if (Wire.endTransmission() != 0) return false;

  const size_t received = Wire.requestFrom(static_cast<uint8_t>(HBRIDGE_I2C_ADDR), length);
  if (received != length) {
    while (Wire.available() > 0) Wire.read();   // drop a partial answer
    return false;
  }
  for (uint8_t i = 0; i < length; i++) {
    buffer[i] = static_cast<uint8_t>(Wire.read());
  }
  return true;
}

// Writes STOP and confirms it by reading the direction back. Repeats up to
// STOP_MAX_TRIES times. Returns true only when the HBridge reports STOP.
bool stopDriver() {
  bool lastWriteOk = false;
  bool lastReadOk = false;
  uint8_t lastReported = 0xFF;

  for (uint8_t attempt = 1; attempt <= STOP_MAX_TRIES; attempt++) {
    lastWriteOk = writeRegisterByte(HBRIDGE_CONFIG_REG, HBRIDGE_STOP);
    lastReported = 0xFF;
    lastReadOk = readRegister(HBRIDGE_CONFIG_REG, &lastReported, 1);

    if (lastWriteOk && lastReadOk && lastReported == HBRIDGE_STOP) {
#if DEBUG_SERIAL
      if (attempt > 1) {
        Serial.printf("STOP confirmed after %u attempts\n", attempt);
      }
#endif
      return true;
    }
    delay(STOP_RETRY_MS);
  }

#if DEBUG_SERIAL
  Serial.printf("WARNING: HBridge did not confirm STOP after %u attempts "
                "(last write %s, last read %s, direction=%u). "
                "Cut the 12 V now.\n",
                STOP_MAX_TRIES, lastWriteOk ? "ok" : "no ACK",
                lastReadOk ? "ok" : "failed", lastReported);
#endif
  return false;
}

// ---------------------------------------------------------------------------
// Motor
// ---------------------------------------------------------------------------
void initMotor() {
  while (!hbridge.begin(&Wire, HBRIDGE_I2C_ADDR, HBRIDGE_SDA_PIN,
                        HBRIDGE_SCL_PIN, HBRIDGE_I2C_HZ)) {
#if DEBUG_SERIAL
    Serial.println("HBridge not found");
#endif
    writeLed(24, 0, 0);   // red (error) until the HBridge answers
    delay(HBRIDGE_RETRY_MS);
  }

  // The library stores the I2C clock in 8 bits, so set it again here
  Wire.setClock(HBRIDGE_I2C_HZ);

  // The HBridge keeps its last command when only the AtomS3 Lite resets
  if (!stopDriver()) recordError(ErrorKind::StopNotConfirmed);

#if DEBUG_SERIAL
  Serial.printf("HBridge firmware version: %u\n", hbridge.getFirmwareVersion());
#endif
}

// Starts a rotation towards 180 or 0 deg. If the cylinder is already at the
// target, nothing rotates and the arrival is handled at once.
void startRotation(bool to180) {
  autoReturnPending = false;   // any rotation cancels the pending return
  if (bothLimitSwitchesActive()) {
    recordError(ErrorKind::BothHall);
    enterFault(false);
    return;
  }

  motorTargetIs180 = to180;
  if (readSensorActive(targetSensor())) {
#if DEBUG_SERIAL
    Serial.printf("Already at %s, motor not started\n", SENSOR_NAMES[targetSensor()]);
#endif
    onArrived(to180);
    return;
  }

#if DEBUG_SERIAL
  Serial.printf("Rotating to %s, PWM %u %% at %u Hz, maximum rotation time %lu ms\n",
                SENSOR_NAMES[targetSensor()], PWM_PERCENT, PWM_FREQ_HZ,
                static_cast<unsigned long>(settings.maxRotationMs));
#endif
  setGameState(to180 ? GameState::Rotating : GameState::Returning);

  // Frequency and speed first, direction last (the direction write starts the motor)
  hbridge.setDriverPWMFreq(PWM_FREQ_HZ);
  hbridge.setDriverSpeed16Bits(dutyToSpeed16Bits(PWM_PERCENT));
  hbridge.setDriverDirection(to180 ? DIRECTION_TO_180 : DIRECTION_TO_0);
  dutyPercent = PWM_PERCENT;
  slowIndex = 0;
  rotationStartMs = millis();
  motorState = MOTOR_RUNNING;
}

// The motor is stopped: act on the reason
void completeStop() {
  motorState = MOTOR_IDLE;
#if DEBUG_SERIAL
  const unsigned long stopMs = millis() - stopStartMs;
  switch (stopReason) {
    case STOP_AT_HALL:
      Serial.printf("Reached %s, rotation time: %lu ms (STOP: %lu ms)\n",
                    SENSOR_NAMES[targetSensor()], rotationMs, stopMs);
      break;
    case STOP_BY_TIMEOUT:
      Serial.printf("Maximum rotation time reached, rotation time: %lu ms "
                    "(STOP: %lu ms)\n", rotationMs, stopMs);
      break;
    case STOP_BOTH_HALL:
      Serial.println("Both limit switches active: immediate STOP");
      break;
  }
#endif

  switch (stopReason) {
    case STOP_AT_HALL:
      onArrived(motorTargetIs180);
      break;
    case STOP_BY_TIMEOUT:
      recordError(motorTargetIs180 ? ErrorKind::TimeoutTo180 : ErrorKind::TimeoutTo0);
      enterFault(motorTargetIs180);
      if (!autoReturnUsed) {
        autoReturnPending = true;
        faultStartMs = millis();
      }
      break;
    case STOP_BOTH_HALL:
      recordError(ErrorKind::BothHall);
      enterFault(motorTargetIs180);
      break;
  }
}

// Writes the STOP with confirmation. If it is not confirmed, keeps trying.
void finishStop() {
  if (stopDriver()) {
    completeStop();
  } else {
    motorState = MOTOR_STOP_PENDING;
    stopRetryStartMs = millis();
    recordError(ErrorKind::StopNotConfirmed);
#if DEBUG_SERIAL
    Serial.printf("STOP NOT CONFIRMED: the motor may still be running. "
                  "Trying again every %lu ms.\n", STOP_REPEAT_MS);
#endif
  }
}

void writeSlowStep() {
  dutyPercent -= SLOW_STEP_PERCENT;
  slowIndex++;
  hbridge.setDriverSpeed16Bits(dutyToSpeed16Bits(dutyPercent));
#if DEBUG_SERIAL
  Serial.printf("Slow approach: %u %%\n", dutyPercent);
#endif
}

void writeRampStep() {
  dutyPercent = RAMP_PERCENTS[rampIndex];
  hbridge.setDriverSpeed16Bits(dutyToSpeed16Bits(dutyPercent));
  rampStepStartMs = millis();
}

// Takes the rotation time, then ramps the duty down (if USE_STOP_RAMP) and
// stops. With both limit switches active the STOP is immediate.
void stopMotor(StopReason reason) {
  rotationMs = millis() - rotationStartMs;
  stopReason = reason;
  stopStartMs = millis();
#if USE_STOP_RAMP
  if (reason != STOP_BOTH_HALL) {
    // Skip the steps that would speed the motor up after the slow approach
    rampIndex = 0;
    while (rampIndex < RAMP_STEPS && RAMP_PERCENTS[rampIndex] >= dutyPercent) rampIndex++;
    if (rampIndex < RAMP_STEPS) {
      motorState = MOTOR_RAMPING;
      writeRampStep();
      return;
    }
  }
#endif
  finishStop();
}

void updateMotor() {
  const unsigned long now = millis();

  switch (motorState) {
    case MOTOR_IDLE:
      break;

    case MOTOR_RUNNING:
      if (bothLimitSwitchesActive()) {
        stopMotor(STOP_BOTH_HALL);
      } else if (readSensorActive(targetSensor())) {
        stopMotor(STOP_AT_HALL);
      } else if ((now - rotationStartMs) >= settings.maxRotationMs) {
        stopMotor(STOP_BY_TIMEOUT);
      } else if (settings.slowApproach && dutyPercent > SLOW_DUTY &&
                 (now - rotationStartMs) >= settings.slowAfterMs + slowIndex * RAMP_STEP_MS) {
        writeSlowStep();
      }
      break;

    case MOTOR_RAMPING:
      if (bothLimitSwitchesActive()) {
        stopMotor(STOP_BOTH_HALL);
      } else if ((now - rampStepStartMs) >= RAMP_STEP_MS) {
        rampIndex++;
        if (rampIndex >= RAMP_STEPS) {
          finishStop();
        } else {
          writeRampStep();
        }
      }
      break;

    case MOTOR_STOP_PENDING:
      if ((now - stopRetryStartMs) >= STOP_REPEAT_MS) {
        stopRetryStartMs = now;
        if (stopDriver()) completeStop();
      }
      break;
  }
}

// ---------------------------------------------------------------------------
// Game logic
// ---------------------------------------------------------------------------
void updateGame() {
  // Both limit switches active while the motor is idle: fault, motor inhibited
  if (motorState == MOTOR_IDLE && gameState != GameState::Fault &&
      bothLimitSwitchesActive()) {
#if DEBUG_SERIAL
    Serial.println("Both limit switches active");
#endif
    recordError(ErrorKind::BothHall);
    enterFault(false);
    return;
  }

  switch (gameState) {
    case GameState::WaitingObject:
      if (objectStable(false)) setGameState(GameState::Armed);
      break;

    case GameState::Armed:
      if (objectStable(true)) startRotation(true);
      break;

    case GameState::Rearm:
      if (objectStable(false)) {
        setRelay(false);
        setGameState(GameState::Armed);
      }
      break;

    case GameState::Rotating:
    case GameState::Open:
    case GameState::Returning:
      break;   // the object is ignored

    case GameState::Fault:
      if (autoReturnPending && motorState == MOTOR_IDLE &&
          (millis() - faultStartMs) >= FAULT_AUTO_RETURN_MS) {
        autoReturnUsed = true;
#if DEBUG_SERIAL
        Serial.println("Automatic return to 0 deg after the fault");
#endif
        startRotation(false);
      }
      break;
  }
}

// ---------------------------------------------------------------------------
// Button
// ---------------------------------------------------------------------------
void onShortPress(const char* source) {
  switch (gameState) {
    case GameState::Open:
    case GameState::Fault:
      if (bothLimitSwitchesActive()) {
#if DEBUG_SERIAL
        Serial.println("Short press ignored: both limit switches active");
#endif
        return;
      }
#if DEBUG_SERIAL
      Serial.printf("Short press (%s): return to 0 deg\n", source);
#endif
      startRotation(false);
      break;

    default:
      break;   // ignored in the other states
  }
}

// Short press = released before BUTTON_LONG_PRESS_MS. The long press of the
// on-board button switches the access point on or off. The long press of the
// external button activates the relay, like the webapp command (motor idle
// only). Each button keeps its own debounce state.
Button onBoardButton  = {BUTTON_PIN, "on-board", false, false, 0, 0};
Button externalButton = {EXT_BUTTON_PIN, "external", false, false, 0, 0};

void updateButton(Button& button) {
  const unsigned long now = millis();
  const bool down = digitalRead(button.pin) == LOW;

  if (!button.pressed) {
    if (!down) {
      button.changeStartMs = 0;
      return;
    }
    if (button.changeStartMs == 0) button.changeStartMs = now;
    if ((now - button.changeStartMs) >= BUTTON_DEBOUNCE_MS) {
      button.pressed = true;
      button.longReported = false;
      button.pressStartMs = button.changeStartMs;
      button.changeStartMs = 0;
    }
    return;
  }

  if (down) {
    button.changeStartMs = 0;
    if (!button.longReported && (now - button.pressStartMs) >= BUTTON_LONG_PRESS_MS) {
      button.longReported = true;
      if (button.pin == BUTTON_PIN) {
        apWanted = !apWanted;
        ledConfirmStartMs = now;
        ledConfirmActive = true;
#if DEBUG_SERIAL
        Serial.printf("Long press: access point %s\n", apWanted ? "ON" : "OFF");
#endif
      } else if (motorState == MOTOR_IDLE) {
#if DEBUG_SERIAL
        Serial.printf("Long press (%s): relay ON\n", button.name);
#endif
        applyRelayCommand(true);
      } else {
#if DEBUG_SERIAL
        Serial.printf("Long press ignored (%s): motor running\n", button.name);
#endif
      }
    }
    return;
  }

  if (button.changeStartMs == 0) button.changeStartMs = now;
  if ((now - button.changeStartMs) >= BUTTON_DEBOUNCE_MS) {
    button.pressed = false;
    button.changeStartMs = 0;
    if (!button.longReported) onShortPress(button.name);
  }
}

// ---------------------------------------------------------------------------
// Start-up (SPEC.md, "Arranque do Mestre")
// ---------------------------------------------------------------------------
void startUp() {
  if (bothLimitSwitchesActive()) {
    recordError(ErrorKind::BothHall);
    enterFault(false);
  } else if (readSensorActive(SENSOR_0_DEG)) {
    onArrived(false);          // at 0 deg, relay at rest: Armed or WaitingObject
  } else {
    startRotation(false);      // at 180 deg or unknown position: back to 0 deg
  }
}

// ---------------------------------------------------------------------------
// Requests from the webapp
// ---------------------------------------------------------------------------
// Current values for the webapp. A setting waiting for the motor to stop is
// already reported as the value in use.
Snapshot makeSnapshot() {
  Snapshot s;
  s.settings = pendingSettingsFlag ? pendingSettings : settings;
  s.state = gameState;
  s.motorIdle = motorState == MOTOR_IDLE;
  s.relayOn = relayActive;
  for (uint8_t i = 0; i < SENSOR_COUNT; i++) {
    s.sensors[i] = readSensorActive(i);
  }
  s.error = lastError;
  s.errorAtMs = lastErrorAtMs;
  return s;
}

void updateSnapshot() {
  xSemaphoreTake(sharedMutex, portMAX_DELAY);
  snapshot = makeSnapshot();
  xSemaphoreGive(sharedMutex);
}

Snapshot readSnapshot() {
  xSemaphoreTake(sharedMutex, portMAX_DELAY);
  const Snapshot s = snapshot;
  xSemaphoreGive(sharedMutex);
  return s;
}

// nullptr = the command is accepted, otherwise the reason of the refusal
const char* commandError(Command command, const Snapshot& s) {
  if (!s.motorIdle) return "Recusado: o motor está a rodar.";
  if (command == Command::RelayOn || command == Command::RelayOff) return nullptr;

  if (s.sensors[SENSOR_0_DEG] && s.sensors[SENSOR_180_DEG]) {
    return "Recusado: os dois fins de curso estão ativos.";
  }
  if (command == Command::RotateTo180) {
    if (s.state == GameState::Fault) return "Recusado: em Falha só é possível rodar para 0°.";
    if (s.sensors[SENSOR_180_DEG]) return "Recusado: o cilindro já está a 180°.";
  } else if (s.sensors[SENSOR_0_DEG]) {
    return "Recusado: o cilindro já está a 0°.";
  }
  return nullptr;
}

// Relay buttons of the webapp. The game state follows them.
void applyRelayCommand(bool on) {
  if (on) {
    setRelay(true);
    // At 0 deg the door is now open: wait for the rearm, as after a normal opening
    if (gameState == GameState::Armed || gameState == GameState::WaitingObject) {
      setGameState(GameState::Rearm);
    }
  } else {
    setRelay(false);
    if (gameState == GameState::Rearm) setGameState(GameState::WaitingObject);
  }
}

// Applied by loop(). Settings are saved and applied only with the motor idle, so
// the limit of a running rotation does not change and nothing is written to the
// flash while the motor turns.
void applyPendingRequests() {
  Settings newSettings;
  bool applySettings = false;

  xSemaphoreTake(sharedMutex, portMAX_DELAY);
  if (pendingSettingsFlag && motorState == MOTOR_IDLE) {
    newSettings = pendingSettings;
    applySettings = true;
    pendingSettingsFlag = false;
  }
  const Command command = pendingCommand;
  pendingCommand = Command::None;
  xSemaphoreGive(sharedMutex);

  if (applySettings && settingsValid(newSettings)) {
    saveSettings(newSettings);
    settings = newSettings;
    objectHeld = false;   // restart any count; state and relay are kept
    printSettings();
  }

  // Checked again here: the state may have changed since the HTTP request
  if (command == Command::None || commandError(command, makeSnapshot()) != nullptr) return;
#if DEBUG_SERIAL
  Serial.printf("Webapp command %u\n", static_cast<uint8_t>(command));
#endif
  switch (command) {
    case Command::RotateTo0:   startRotation(false); break;
    case Command::RotateTo180: startRotation(true); break;
    case Command::RelayOn:     applyRelayCommand(true); break;
    case Command::RelayOff:    applyRelayCommand(false); break;
    case Command::None:        break;
  }
}

// ---------------------------------------------------------------------------
// Web server handlers (run in serverTask, core 0)
// ---------------------------------------------------------------------------
void sendJson(int code, const char* body) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", body);
}

void sendResult(int code, const char* error) {
  char body[220];
  if (error == nullptr) snprintf(body, sizeof(body), "{\"ok\":true}");
  else snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"%s\"}", error);
  sendJson(code, body);
}

bool parseUnsigned(const String& text, uint32_t& value) {
  if (text.length() == 0 || text.length() > 9) return false;
  for (size_t i = 0; i < text.length(); i++) {
    if (!isDigit(text[i])) return false;
  }
  value = static_cast<uint32_t>(text.toInt());
  return true;
}

void handleRoot() {
  server.send_P(200, "text/html", WEB_PAGE);
}

void handleState() {
  const Snapshot s = readSnapshot();
  const unsigned long errorAgeMs =
      (s.error == ErrorKind::None) ? 0 : (millis() - s.errorAtMs);
  char body[420];
  snprintf(body, sizeof(body),
           "{\"p\":{\"stab\":%lu,\"rot\":%lu,\"slow\":%u,\"at\":%lu},"
           "\"lim\":{\"min\":%lu,\"max\":%lu,\"step\":%lu,"
           "\"atMin\":%lu,\"atMax\":%lu,\"atStep\":%lu},"
           "\"s\":[%u,%u,%u],\"state\":%u,\"idle\":%u,\"relay\":%u,"
           "\"err\":%u,\"errAge\":%lu}",
           static_cast<unsigned long>(s.settings.stabilityMs),
           static_cast<unsigned long>(s.settings.maxRotationMs),
           s.settings.slowApproach ? 1 : 0,
           static_cast<unsigned long>(s.settings.slowAfterMs),
           static_cast<unsigned long>(MIN_SETTING_MS),
           static_cast<unsigned long>(MAX_SETTING_MS),
           static_cast<unsigned long>(SETTING_STEP_MS),
           static_cast<unsigned long>(MIN_SLOW_AFTER_MS),
           static_cast<unsigned long>(MAX_SLOW_AFTER_MS),
           static_cast<unsigned long>(SLOW_AFTER_STEP_MS),
           s.sensors[0], s.sensors[1], s.sensors[2],
           static_cast<uint8_t>(s.state), s.motorIdle ? 1 : 0, s.relayOn ? 1 : 0,
           static_cast<uint8_t>(s.error), errorAgeMs);
  sendJson(200, body);
}

// Leaves the new settings for loop() to save and apply
void requestSettings(const Settings& s) {
  xSemaphoreTake(sharedMutex, portMAX_DELAY);
  pendingSettings = s;
  pendingSettingsFlag = true;
  snapshot.settings = s;
  xSemaphoreGive(sharedMutex);
}

void handleSettings() {
  const String slow = server.arg("slow");
  if (slow != "0" && slow != "1") {
    sendResult(400, "Valor inválido.");
    return;
  }
  uint32_t stab = 0, rot = 0, at = 0;
  if (!parseUnsigned(server.arg("stab"), stab) || !parseUnsigned(server.arg("rot"), rot) ||
      !settingValid(stab) || !settingValid(rot)) {
    sendResult(400, "Valor recusado. Os tempos aceitam de 2 a 5 s, em passos de 0,5 s.");
    return;
  }
  if (!parseUnsigned(server.arg("at"), at) || !slowValid(at)) {
    sendResult(400, "Valor recusado. Início de 0,8 a 2 s, em passos de 0,1 s.");
    return;
  }
  requestSettings({stab, rot, slow == "1", at});
  sendResult(200, nullptr);
}

void handleFactory() {
  requestSettings({FACTORY_STABILITY_MS, FACTORY_MAX_ROTATION_MS,
                   FACTORY_SLOW_APPROACH, FACTORY_SLOW_AFTER_MS});
  sendResult(200, nullptr);
}

void requestCommand(Command command) {
  const char* error = commandError(command, readSnapshot());
  if (error != nullptr) {
    sendResult(409, error);
    return;
  }
  xSemaphoreTake(sharedMutex, portMAX_DELAY);
  pendingCommand = command;
  xSemaphoreGive(sharedMutex);
  sendResult(200, nullptr);
}

void handleRotate() {
  const String to = server.arg("to");
  if (to == "0")        requestCommand(Command::RotateTo0);
  else if (to == "180") requestCommand(Command::RotateTo180);
  else                  sendResult(400, "Valor inválido.");
}

void handleRelay() {
  const String on = server.arg("on");
  if (on == "1")      requestCommand(Command::RelayOn);
  else if (on == "0") requestCommand(Command::RelayOff);
  else                sendResult(400, "Valor inválido.");
}

void handleNotFound() {
  server.send(404, "text/plain", "Not found");
}

void startAccessPoint() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.softAPsetHostname(AP_SSID);
  WiFi.softAP(AP_SSID, AP_PASSWORD);
  server.begin();
}

void stopAccessPoint() {
  server.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
}

// Owns the access point and the web server; never touches the game directly
void serverTask(void*) {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/state", HTTP_GET, handleState);
  server.on("/api/settings", HTTP_POST, handleSettings);
  server.on("/api/factory", HTTP_POST, handleFactory);
  server.on("/api/rotate", HTTP_POST, handleRotate);
  server.on("/api/relay", HTTP_POST, handleRelay);
  server.onNotFound(handleNotFound);

  bool apActive = false;
  for (;;) {
    if (apWanted && !apActive) {
      startAccessPoint();
      apActive = true;
    } else if (!apWanted && apActive) {
      stopAccessPoint();
      apActive = false;
    }
    if (apActive) {
      server.handleClient();
      apClients = WiFi.softAPgetStationNum();
    } else {
      apClients = 0;
    }
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

// ---------------------------------------------------------------------------
// Arduino entry points
// ---------------------------------------------------------------------------
void setup() {
  // Relay to rest state before anything else
  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, RELAY_OFF);

#if DEBUG_SERIAL
  Serial.begin(SERIAL_BAUD);
  // Never wait for the computer: with USB plugged in and no monitor reading,
  // each write would block the loop (motor included) for up to about 2 s
  Serial.setTxTimeoutMs(0);
#endif

  updateLed();
  initMotor();
  initSensors();
  pinMode(BUTTON_PIN, INPUT);  // as in M5Unified for the AtomS3 Lite
  pinMode(EXT_BUTTON_PIN, INPUT_PULLUP);

  loadSettings();

  printSettings();
#if DEBUG_SERIAL
  Serial.println("Relay OFF");
#endif

  startUp();

  sharedMutex = xSemaphoreCreateMutex();
  updateSnapshot();
  xTaskCreatePinnedToCore(serverTask, "server", 8192, nullptr, 1, nullptr, 0);
}

// Switches the access point off after AP_IDLE_TIMEOUT_MS with no client. The
// count restarts while a client is connected.
void updateApTimeout() {
  static unsigned long idleStartMs = 0;
  const unsigned long now = millis();
  if (!apWanted || apClients > 0) {
    idleStartMs = now;
    return;
  }
  if ((now - idleStartMs) >= AP_IDLE_TIMEOUT_MS) {
    apWanted = false;
#if DEBUG_SERIAL
    Serial.println("Access point OFF: no client for 5 min");
#endif
  }
}

void loop() {
  static unsigned long lastSnapshotMs = 0;

  updateSensors();
  updateMotor();
  updateGame();
  updateButton(onBoardButton);
  updateButton(externalButton);
  applyPendingRequests();
  updateApTimeout();
  updateLed();

  const unsigned long now = millis();
  if ((now - lastSnapshotMs) >= SNAPSHOT_PERIOD_MS) {
    lastSnapshotMs = now;
    updateSnapshot();
  }
}
