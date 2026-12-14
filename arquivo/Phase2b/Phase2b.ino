/*
 * Project:     Wheel
 * Phase:       2b - Real relay and external reset button (no webapp)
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
 *              Armed -> Rotating (0 -> 180) -> Open -> Returning (180 -> 0)
 *              -> Rearm -> Armed, plus the start-up logic and the faults.
 *              A sensor is "active" when a magnet is detected (pin LOW).
 *              The relay is HIGH = active, at rest from the start of setup()
 *              and latched from the arrival at 180 deg until the rearm.
 *              The short press of either button (on-board or external)
 *              returns the cylinder to 0 deg (state Open or Fault). The long
 *              press (3 s) of the on-board button is reserved for the access
 *              point of phase 3 and is ignored here; on the external button it
 *              is always ignored.
 *              The motor current is NOT read (see Phase1.ino). The only motor
 *              protection is the maximum rotation time.
 *              Settings (stability time, maximum rotation time) persist in NVS.
 *              LED states: white = start-up / waiting for the object,
 *              green = armed, yellow = rotating, blue = open / rearm,
 *              red = fault.
 */

#include <Arduino.h>
#include <Wire.h>
#include <Preferences.h>
#include "M5UnitHbridge.h"

// ---------------------------------------------------------------------------
// Temporary build flags (bench tests)
// ---------------------------------------------------------------------------
#define DEBUG_SERIAL      1   // 1 = print values and state changes on Serial
#define SAVE_TEST_VALUES  0   // 1 = write the test values below to NVS at boot
#define EXHAUSTION_TEST   0// 1 = short press starts 40 automatic rotations, no game
#define USE_SLOW_APPROACH 1 // 1 = slow down after SLOW_AFTER_MS, before reaching the HALL
#define USE_STOP_RAMP     1 // 1 = duty ramp before the STOP (SPEC.md), 0 = STOP at once

// Test values, different from the factory ones so that the persistence is
// visible. Inside the accepted intervals of SPEC.md.
constexpr uint32_t TEST_STABILITY_MS = 2500;
constexpr uint32_t TEST_MAX_ROTATION_MS = 4000;

// ---------------------------------------------------------------------------
// Settings (factory values and intervals from SPEC.md)
// ---------------------------------------------------------------------------
constexpr uint32_t FACTORY_STABILITY_MS = 3000;
constexpr uint32_t FACTORY_MAX_ROTATION_MS = 3000;
constexpr uint32_t MIN_SETTING_MS = 2000;
constexpr uint32_t MAX_SETTING_MS = 5000;
constexpr uint32_t SETTING_STEP_MS = 500;

struct Settings {
  uint32_t stabilityMs;
  uint32_t maxRotationMs;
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

// Slow approach (test): after SLOW_AFTER_MS of rotation the duty goes down
// through these steps (RAMP_STEP_MS each) and stays at the last one until the
// HALL of the target is reached
constexpr unsigned long SLOW_AFTER_MS = 1200;
constexpr uint8_t SLOW_PERCENTS[] = {35, 30};
constexpr uint8_t SLOW_STEPS = sizeof(SLOW_PERCENTS) / sizeof(SLOW_PERCENTS[0]);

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

// STOP confirmation: write STOP, read the direction back, repeat if needed
constexpr uint8_t       STOP_MAX_TRIES = 5;
constexpr unsigned long STOP_RETRY_MS = 20;
constexpr unsigned long STOP_REPEAT_MS = 500;    // when all the tries failed

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
enum class GameState : uint8_t {
  WaitingObject,   // at 0 deg, waiting for the object to arm
  Armed,
  Rotating,        // towards 180 deg
  Open,            // at 180 deg, relay active, waiting for the short press
  Returning,       // towards 0 deg
  Rearm,           // at 0 deg, relay active, waiting for the object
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
  STOP_BOTH_HALL,      // both limit switches active
  STOP_BY_BUTTON       // exhaustion test aborted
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
uint8_t slowIndex = 0;                    // next slow approach step
uint8_t dutyPercent = PWM_PERCENT;        // duty now written to the HBridge

#if EXHAUSTION_TEST
// Exhaustion test: index 0 = rotations to 0 deg, index 1 = to 180 deg
constexpr uint8_t EXHAUSTION_ROTATIONS = 40;          // 20 cycles
constexpr unsigned long EXHAUSTION_PAUSE_MS = 2000;
bool seriesActive = false;
bool seriesPausing = false;
unsigned long seriesPauseStartMs = 0;
uint8_t seriesDone = 0;
uint8_t seriesCount[2] = {0, 0};
unsigned long seriesSumMs[2] = {0, 0};
unsigned long seriesMinMs[2] = {0, 0};
unsigned long seriesMaxMs[2] = {0, 0};
#endif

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

bool settingsValid(const Settings& s) {
  return settingValid(s.stabilityMs) && settingValid(s.maxRotationMs);
}

void saveSettings(const Settings& s) {
  prefs.begin("wheel", false);
  // Write only what changed, to spare the flash
  if (prefs.getULong("stab_ms", 0) != s.stabilityMs)  prefs.putULong("stab_ms", s.stabilityMs);
  if (prefs.getULong("rot_ms", 0) != s.maxRotationMs) prefs.putULong("rot_ms", s.maxRotationMs);
  prefs.end();
}

void loadSettings() {
  Settings loaded;
  prefs.begin("wheel", true);
  loaded.stabilityMs = prefs.getULong("stab_ms", FACTORY_STABILITY_MS);
  loaded.maxRotationMs = prefs.getULong("rot_ms", FACTORY_MAX_ROTATION_MS);
  prefs.end();

  if (!settingsValid(loaded)) {
    loaded = {FACTORY_STABILITY_MS, FACTORY_MAX_ROTATION_MS};
  }
  settings = loaded;
}

// ---------------------------------------------------------------------------
// LED
// ---------------------------------------------------------------------------
void updateLed() {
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
  neopixelWrite(LED_PIN, r, g, b);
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
  // A fault on the way to 180 deg opens the door anyway
  if (openRelay) setRelay(true);
}

// The cylinder is now at 180 or 0 deg and the motor is stopped
void onArrived(bool at180) {
  if (at180) {
    setGameState(GameState::Open);
    setRelay(true);
  } else if (relayActive) {
    setGameState(GameState::Rearm);
  } else {
    setGameState(readSensorActive(SENSOR_OBJECT) ? GameState::Armed
                                                 : GameState::WaitingObject);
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
    delay(HBRIDGE_RETRY_MS);
  }

  // The library stores the I2C clock in 8 bits, so set it again here
  Wire.setClock(HBRIDGE_I2C_HZ);

  // The HBridge keeps its last command when only the AtomS3 Lite resets
  stopDriver();

#if DEBUG_SERIAL
  Serial.printf("HBridge firmware version: %u\n", hbridge.getFirmwareVersion());
#endif
}

// Starts a rotation towards 180 or 0 deg. If the cylinder is already at the
// target, nothing rotates and the arrival is handled at once.
void startRotation(bool to180) {
  if (bothLimitSwitchesActive()) {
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

#if EXHAUSTION_TEST
// ---------------------------------------------------------------------------
// Exhaustion test (temporary): automatic rotations 0 <-> 180
// ---------------------------------------------------------------------------
void finishStop();

// Index 0 = rotations to 0 deg, index 1 = rotations to 180 deg
void printSeriesSummary() {
#if DEBUG_SERIAL
  Serial.printf("Rotations completed: %u of %u\n", seriesDone, EXHAUSTION_ROTATIONS);
  for (uint8_t i = 0; i < 2; i++) {
    if (seriesCount[i] == 0) continue;
    Serial.printf("  to %s: %u, mean %lu ms, min %lu ms, max %lu ms\n",
                  i == 1 ? "180 deg" : "0 deg", seriesCount[i],
                  seriesSumMs[i] / seriesCount[i], seriesMinMs[i], seriesMaxMs[i]);
  }
#endif
}

void endSeries(const char* reason) {
  seriesActive = false;
  seriesPausing = false;
#if DEBUG_SERIAL
  Serial.printf("Series ended: %s\n", reason);
#endif
  printSeriesSummary();
}

void seriesArrived() {
  const uint8_t i = motorTargetIs180 ? 1 : 0;
  if (seriesCount[i] == 0 || rotationMs < seriesMinMs[i]) seriesMinMs[i] = rotationMs;
  if (seriesCount[i] == 0 || rotationMs > seriesMaxMs[i]) seriesMaxMs[i] = rotationMs;
  seriesSumMs[i] += rotationMs;
  seriesCount[i]++;
  seriesDone++;
  if (seriesDone >= EXHAUSTION_ROTATIONS) {
    onArrived(motorTargetIs180);
    endSeries("complete");
  } else {
    seriesPausing = true;
    seriesPauseStartMs = millis();
  }
}

// Short press: starts the series, or aborts it (immediate STOP)
void toggleSeries() {
  if (seriesActive) {
    endSeries("aborted by button");
    if (motorState == MOTOR_RUNNING || motorState == MOTOR_RAMPING) {
      stopReason = STOP_BY_BUTTON;
      stopStartMs = millis();
      finishStop();
    }
    return;
  }
  if (motorState != MOTOR_IDLE || bothLimitSwitchesActive()) return;

  for (uint8_t i = 0; i < 2; i++) {
    seriesCount[i] = 0;
    seriesSumMs[i] = 0;
  }
  seriesDone = 0;
  seriesPausing = false;
  seriesActive = true;
#if DEBUG_SERIAL
  Serial.printf("Series start: %u rotations, pause %lu ms\n",
                EXHAUSTION_ROTATIONS, EXHAUSTION_PAUSE_MS);
#endif
  // To 180 deg only from 0 deg; from anywhere else go to 0 deg first
  startRotation(readSensorActive(SENSOR_0_DEG));
}

void updateSeries() {
  if (!seriesActive) return;
  if (gameState == GameState::Fault) {
    endSeries("fault");
    return;
  }
  if (!seriesPausing || motorState != MOTOR_IDLE) return;
  if ((millis() - seriesPauseStartMs) < EXHAUSTION_PAUSE_MS) return;
  seriesPausing = false;
  startRotation(!motorTargetIs180);
}
#endif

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
    case STOP_BY_BUTTON:
      Serial.println("Stopped by button");
      break;
  }
#endif

  switch (stopReason) {
    case STOP_AT_HALL:
#if EXHAUSTION_TEST
      if (seriesActive) {
        seriesArrived();
        break;
      }
#endif
      onArrived(motorTargetIs180);
      break;
    case STOP_BY_TIMEOUT:
    case STOP_BOTH_HALL:
      enterFault(motorTargetIs180);
      break;
    case STOP_BY_BUTTON:
      break;   // exhaustion test only
  }
}

// Writes the STOP with confirmation. If it is not confirmed, keeps trying.
void finishStop() {
  if (stopDriver()) {
    completeStop();
  } else {
    motorState = MOTOR_STOP_PENDING;
    stopRetryStartMs = millis();
#if DEBUG_SERIAL
    Serial.printf("STOP NOT CONFIRMED: the motor may still be running. "
                  "Trying again every %lu ms.\n", STOP_REPEAT_MS);
#endif
  }
}

void writeSlowStep() {
  dutyPercent = SLOW_PERCENTS[slowIndex++];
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
      } else if (USE_SLOW_APPROACH && slowIndex < SLOW_STEPS &&
                 (now - rotationStartMs) >= SLOW_AFTER_MS + slowIndex * RAMP_STEP_MS) {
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
    enterFault(false);
    return;
  }

#if EXHAUSTION_TEST
  return;   // the game is stopped in the exhaustion test build
#endif

  switch (gameState) {
    case GameState::WaitingObject:
      if (objectStable(true)) setGameState(GameState::Armed);
      break;

    case GameState::Armed:
      if (objectStable(false)) startRotation(true);
      break;

    case GameState::Rearm:
      if (objectStable(true)) {
        setRelay(false);
        setGameState(GameState::Armed);
      }
      break;

    case GameState::Rotating:
    case GameState::Open:
    case GameState::Returning:
    case GameState::Fault:
      break;   // the object is ignored
  }
}

// ---------------------------------------------------------------------------
// Button
// ---------------------------------------------------------------------------
void onShortPress(const char* source) {
#if EXHAUSTION_TEST
  toggleSeries();
  return;
#endif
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
// on-board button is reserved for the access point (phase 3) and is ignored here.
// The long press of the external button is always ignored. Each button keeps its
// own debounce state.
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
#if DEBUG_SERIAL
      Serial.printf("Long press ignored (%s)\n", button.name);
#endif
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
    enterFault(false);
  } else if (readSensorActive(SENSOR_0_DEG)) {
    onArrived(false);          // at 0 deg, relay at rest: Armed or WaitingObject
  } else {
    startRotation(false);      // at 180 deg or unknown position: back to 0 deg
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

#if SAVE_TEST_VALUES
  saveSettings({TEST_STABILITY_MS, TEST_MAX_ROTATION_MS});
#endif

  loadSettings();

#if DEBUG_SERIAL
  Serial.printf("Settings: stability=%lu ms, maximum rotation time=%lu ms\n",
                static_cast<unsigned long>(settings.stabilityMs),
                static_cast<unsigned long>(settings.maxRotationMs));
  Serial.println("Relay OFF");
#endif

  startUp();
}

void loop() {
  updateSensors();
  updateMotor();
#if EXHAUSTION_TEST
  updateSeries();
#endif
  updateGame();
  updateButton(onBoardButton);
  updateButton(externalButton);
}
