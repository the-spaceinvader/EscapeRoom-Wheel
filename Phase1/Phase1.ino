/*
 * Project:     Wheel
 * Phase:       1 - Master, sensors and motor
 * Hardware:    M5Stack AtomS3 Lite + Atomic Port ABC Base + 3 x HALL Unit
 *              + Unit HBridge v1.1 (I2C, on the Grove port) + 12 V DC motor
 *              (Cytron Power Window Motor) coupled to the cylinder
 * Author:      <author>
 * Date:        <date>
 *
 * Description: Bench sketch to measure the rotation time of the cylinder
 *              (0 -> 180 and 180 -> 0 degrees). One press of the AtomS3 Lite
 *              button rotates the cylinder towards the target HALL (0 or 180
 *              degrees). The next press rotates the opposite way. The motor
 *              never starts on its own.
 *              A sensor is "active" when a magnet is detected (pin LOW).
 *              Stop sequence: when the target HALL is reached, when the
 *              button is pressed during the rotation or when the test maximum
 *              rotation time expires, the duty cycle ramps down (35, 30, 25,
 *              20 %, 100 ms each) and then the STOP is written. The STOP is
 *              confirmed by reading the direction register back, with repeated
 *              attempts. A press during the ramp skips it and goes straight to
 *              the STOP.
 *              The rotation time is taken when the HALL is detected (or the
 *              button pressed), before the ramp.
 *              HALL changes and the rotation time are printed on Serial
 *              (115200 baud).
 *              The motor current is NOT read: reading it while the motor runs
 *              blocks the HBridge microcontroller (I2C stops answering and the
 *              STOP fails). During the rotation and the ramp the only I2C
 *              traffic is the writes.
 *              If the STOP cannot be confirmed, cut the 12 V. The sketch keeps
 *              trying every STOP_REPEAT_MS until the HBridge confirms it.
 *              Test series (temporary): with TEST_AUTO_ROTATIONS_PER_DIRECTION > 0,
 *              one press at rest starts a series of automatic rotations, in
 *              alternating directions, with a pause between them. A press during
 *              the series aborts it. The series also stops if the automatic
 *              maximum rotation time is exceeded or the STOP is not confirmed.
 *              At the end (or on abort) the rotation times of each direction are
 *              printed, with mean, minimum and maximum.
 *              The button control is temporary: remove in phase 2. See SPEC.md.
 */

#include <Arduino.h>
#include <Wire.h>
#include "M5UnitHbridge.h"

// ---------------------------------------------------------------------------
// Build flags and test settings (phase 1 only)
// ---------------------------------------------------------------------------
#define DEBUG_SERIAL 1   // 1 = print values and state changes on Serial

constexpr bool TEST_START_TO_180 = true;  // target of the first rotation

// Test maximum rotation time in ms, 0 = no limit. Not the factory value of the
// maximum rotation time (that one is set after the bench measurements).
constexpr unsigned long TEST_MAX_ROTATION_MS = 0;

// Motor direction that moves the cylinder towards 180 degrees (confirmed on the
// bench: FORWARD turns towards 180). If the motor turns the other way, change
// to HBRIDGE_BACKWARD.
constexpr hbridge_direction_t TEST_DIRECTION_TO_180 = HBRIDGE_FORWARD;
constexpr hbridge_direction_t TEST_DIRECTION_TO_0 =
    (TEST_DIRECTION_TO_180 == HBRIDGE_FORWARD) ? HBRIDGE_BACKWARD : HBRIDGE_FORWARD;

// Test series (temporary). 0 = disabled: one press = one rotation.
constexpr uint8_t TEST_AUTO_ROTATIONS_PER_DIRECTION = 20;
constexpr unsigned long TEST_AUTO_PAUSE_MS = 2000;
// Maximum rotation time used only during a test series (the series stops)
constexpr unsigned long TEST_AUTO_MAX_ROTATION_MS = 10000;

// ---------------------------------------------------------------------------
// Motor settings (SPEC.md)
// ---------------------------------------------------------------------------
constexpr uint8_t  PWM_PERCENT = 40;
constexpr uint16_t PWM_FREQ_HZ = 2000;

// Duty cycle steps written before the STOP, each held for RAMP_STEP_MS
constexpr uint8_t RAMP_PERCENTS[] = {35, 30, 25, 20};
constexpr uint8_t RAMP_STEPS = sizeof(RAMP_PERCENTS) / sizeof(RAMP_PERCENTS[0]);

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

// ---------------------------------------------------------------------------
// Timing
// ---------------------------------------------------------------------------
constexpr unsigned long SERIAL_BAUD = 115200;
constexpr unsigned long BUTTON_RELEASE_MS = 50;      // debounce for the release
constexpr unsigned long HBRIDGE_RETRY_MS = 1000;
constexpr unsigned long RAMP_STEP_MS = 100;

// STOP confirmation: write STOP, read the direction back, repeat if needed
constexpr uint8_t       STOP_MAX_TRIES = 5;
constexpr unsigned long STOP_RETRY_MS = 20;
constexpr unsigned long STOP_REPEAT_MS = 500;        // when all the tries failed

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
enum MotorState : uint8_t {
  MOTOR_IDLE,
  MOTOR_RUNNING,
  MOTOR_RAMPING,
  MOTOR_STOP_PENDING   // STOP not confirmed yet, trying again
};

enum StopReason : uint8_t {
  STOP_AT_HALL,
  STOP_BY_BUTTON,
  STOP_BY_TIMEOUT
};

M5UnitHbridge hbridge;

// -1 = not read yet, 0 = inactive, 1 = active
int8_t lastSensorState[SENSOR_COUNT];

MotorState motorState = MOTOR_IDLE;
StopReason stopReason = STOP_AT_HALL;
bool targetIs180 = TEST_START_TO_180;     // target of the current or next rotation
unsigned long rotationStartMs = 0;
unsigned long rotationMs = 0;             // taken before the ramp
unsigned long rampStartMs = 0;
unsigned long rampStepStartMs = 0;
unsigned long stopRetryStartMs = 0;
uint8_t rampIndex = 0;

// Test series: slot 0 = rotations to 0 deg, slot 1 = rotations to 180 deg
constexpr uint8_t SERIES_SLOTS = (TEST_AUTO_ROTATIONS_PER_DIRECTION > 0)
                                     ? TEST_AUTO_ROTATIONS_PER_DIRECTION : 1;
bool seriesActive = false;
bool seriesPausing = false;               // waiting between two rotations
unsigned long seriesPauseStartMs = 0;
uint8_t seriesCount[2] = {0, 0};
unsigned long seriesTimes[2][SERIES_SLOTS];

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
uint16_t dutyToSpeed16Bits(uint8_t percent) {
  return static_cast<uint16_t>((static_cast<uint32_t>(percent) * 65535UL + 50UL) / 100UL);
}

uint8_t targetSensor() {
  return targetIs180 ? SENSOR_180_DEG : SENSOR_0_DEG;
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

void updateSensors() {
  for (uint8_t i = 0; i < SENSOR_COUNT; i++) {
    const int8_t state = readSensorActive(i) ? 1 : 0;
    if (state != lastSensorState[i]) {
      lastSensorState[i] = state;
#if DEBUG_SERIAL
      if (motorState == MOTOR_IDLE) {
        Serial.printf("%s (GPIO %u): %s\n", SENSOR_NAMES[i], SENSOR_PINS[i],
                      state == 1 ? "ACTIVE" : "inactive");
      } else {
        Serial.printf("t=%lu ms  %s (GPIO %u): %s\n", millis() - rotationStartMs,
                      SENSOR_NAMES[i], SENSOR_PINS[i],
                      state == 1 ? "ACTIVE" : "inactive");
      }
#endif
    }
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

// Maximum rotation time in force now (0 = no limit)
unsigned long maxRotationMs() {
  return seriesActive ? TEST_AUTO_MAX_ROTATION_MS : TEST_MAX_ROTATION_MS;
}

void printSeriesSummary() {
#if DEBUG_SERIAL
  for (uint8_t slot = 0; slot < 2; slot++) {
    Serial.printf("Rotations to %s: %u\n", slot == 1 ? "180 deg" : "0 deg",
                  seriesCount[slot]);
    if (seriesCount[slot] == 0) continue;
    unsigned long sum = 0;
    unsigned long minMs = seriesTimes[slot][0];
    unsigned long maxMs = seriesTimes[slot][0];
    for (uint8_t i = 0; i < seriesCount[slot]; i++) {
      const unsigned long ms = seriesTimes[slot][i];
      Serial.printf("  %u: %lu ms\n", i + 1, ms);
      sum += ms;
      if (ms < minMs) minMs = ms;
      if (ms > maxMs) maxMs = ms;
    }
    Serial.printf("  mean %lu ms, min %lu ms, max %lu ms\n",
                  sum / seriesCount[slot], minMs, maxMs);
  }
#endif
}

void abortSeries(const char* reason) {
  seriesActive = false;
  seriesPausing = false;
#if DEBUG_SERIAL
  Serial.printf("Series aborted: %s\n", reason);
#endif
  printSeriesSummary();
}

// Records a finished series rotation and decides what comes next.
// reachedSlot: 0 = reached 0 deg, 1 = reached 180 deg
void onSeriesRotationEnd(uint8_t reachedSlot) {
  if (stopReason != STOP_AT_HALL) {
    abortSeries(stopReason == STOP_BY_TIMEOUT ? "automatic maximum rotation time reached"
                                              : "stopped by button");
    return;
  }
  if (seriesCount[reachedSlot] < SERIES_SLOTS) {
    seriesTimes[reachedSlot][seriesCount[reachedSlot]++] = rotationMs;
  }
  if (seriesCount[0] >= SERIES_SLOTS && seriesCount[1] >= SERIES_SLOTS) {
    seriesActive = false;
#if DEBUG_SERIAL
    Serial.println("Series complete");
#endif
    printSeriesSummary();
  } else {
    seriesPausing = true;
    seriesPauseStartMs = millis();
  }
}

// Returns true if the motor was started
bool startRotation() {
  // Already at the target: nothing to rotate, the next press goes the other way
  if (readSensorActive(targetSensor())) {
#if DEBUG_SERIAL
    Serial.printf("Already at %s, motor not started\n", SENSOR_NAMES[targetSensor()]);
#endif
    targetIs180 = !targetIs180;
    return false;
  }

#if DEBUG_SERIAL
  Serial.printf("Rotating to %s, PWM %u %% at %u Hz, test maximum rotation time %lu ms\n",
                SENSOR_NAMES[targetSensor()], PWM_PERCENT, PWM_FREQ_HZ,
                maxRotationMs());
#endif
  // Frequency and speed first, direction last (the direction write starts the motor)
  hbridge.setDriverPWMFreq(PWM_FREQ_HZ);
  hbridge.setDriverSpeed16Bits(dutyToSpeed16Bits(PWM_PERCENT));
  hbridge.setDriverDirection(targetIs180 ? TEST_DIRECTION_TO_180 : TEST_DIRECTION_TO_0);
  rotationStartMs = millis();
  motorState = MOTOR_RUNNING;
  return true;
}

void startSeries() {
  seriesCount[0] = 0;
  seriesCount[1] = 0;
  seriesActive = true;
  seriesPausing = false;
  // Start towards the HALL that is not active (the cylinder is at the other one)
  if (readSensorActive(targetSensor())) targetIs180 = !targetIs180;
#if DEBUG_SERIAL
  Serial.printf("Series start: %u rotations per direction, pause %lu ms\n",
                TEST_AUTO_ROTATIONS_PER_DIRECTION, TEST_AUTO_PAUSE_MS);
#endif
  if (!startRotation()) abortSeries("could not start the first rotation");
}

void writeRampStep() {
  hbridge.setDriverSpeed16Bits(dutyToSpeed16Bits(RAMP_PERCENTS[rampIndex]));
  rampStepStartMs = millis();
}

// Takes the rotation time and starts the duty cycle ramp
void beginRamp(StopReason reason) {
  rotationMs = millis() - rotationStartMs;
  stopReason = reason;
  rampStartMs = millis();
  rampIndex = 0;
  motorState = MOTOR_RAMPING;
  writeRampStep();
}

void completeStop() {
  motorState = MOTOR_IDLE;
#if DEBUG_SERIAL
  const unsigned long rampMs = millis() - rampStartMs;
  switch (stopReason) {
    case STOP_AT_HALL:
      Serial.printf("Reached %s, rotation time: %lu ms (ramp and STOP: %lu ms)\n",
                    SENSOR_NAMES[targetSensor()], rotationMs, rampMs);
      break;
    case STOP_BY_BUTTON:
      Serial.printf("Stopped by button, rotation time: %lu ms (ramp and STOP: %lu ms)\n",
                    rotationMs, rampMs);
      break;
    case STOP_BY_TIMEOUT:
      Serial.printf("Test maximum rotation time reached, rotation time: %lu ms "
                    "(ramp and STOP: %lu ms)\n", rotationMs, rampMs);
      break;
  }
#endif
  const uint8_t reachedSlot = targetIs180 ? 1 : 0;
  targetIs180 = !targetIs180;
  if (seriesActive) onSeriesRotationEnd(reachedSlot);
}

// Writes the STOP with confirmation. If it is not confirmed, keeps trying.
void finishStop() {
  if (stopDriver()) {
    completeStop();
  } else {
    motorState = MOTOR_STOP_PENDING;
    stopRetryStartMs = millis();
    if (seriesActive) abortSeries("STOP not confirmed");
#if DEBUG_SERIAL
    Serial.printf("STOP NOT CONFIRMED: the motor may still be running. "
                  "Trying again every %lu ms.\n", STOP_REPEAT_MS);
#endif
  }
}

void updateMotor() {
  const unsigned long now = millis();

  switch (motorState) {
    case MOTOR_IDLE:
      break;

    case MOTOR_RUNNING:
      if (readSensorActive(targetSensor())) {
        beginRamp(STOP_AT_HALL);
      } else if (maxRotationMs() > 0 && (now - rotationStartMs) >= maxRotationMs()) {
        beginRamp(STOP_BY_TIMEOUT);
      }
      break;

    case MOTOR_RAMPING:
      if ((now - rampStepStartMs) >= RAMP_STEP_MS) {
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

// Starts the next rotation of a test series after the pause
void updateSeries() {
  if (!seriesActive || !seriesPausing || motorState != MOTOR_IDLE) return;
  if ((millis() - seriesPauseStartMs) < TEST_AUTO_PAUSE_MS) return;
  seriesPausing = false;
  if (!startRotation()) abortSeries("target HALL already active");
}

// ---------------------------------------------------------------------------
// Button (temporary, phase 1 only)
// ---------------------------------------------------------------------------
// Returns true once for each press
bool buttonPressed() {
  static bool pressed = false;
  static unsigned long releaseSinceMs = 0;

  const unsigned long now = millis();
  if (digitalRead(BUTTON_PIN) == LOW) {
    releaseSinceMs = 0;
    if (!pressed) {
      pressed = true;
      return true;
    }
  } else if (pressed) {
    if (releaseSinceMs == 0) releaseSinceMs = now;
    if ((now - releaseSinceMs) >= BUTTON_RELEASE_MS) {
      pressed = false;
    }
  }
  return false;
}

void updateButton() {
  if (!buttonPressed()) return;

  switch (motorState) {
    case MOTOR_IDLE:
      if (seriesActive) {
        abortSeries("stopped by button");
      } else if (TEST_AUTO_ROTATIONS_PER_DIRECTION > 0) {
        startSeries();
      } else {
        startRotation();
      }
      break;
    case MOTOR_RUNNING:
      if (seriesActive) abortSeries("stopped by button");
      beginRamp(STOP_BY_BUTTON);
      break;
    case MOTOR_RAMPING:
      if (seriesActive) abortSeries("stopped by button");
#if DEBUG_SERIAL
      Serial.println("Button during the ramp: ramp skipped, STOP now");
#endif
      finishStop();
      break;
    case MOTOR_STOP_PENDING:
      break;   // already trying to stop
  }
}

// ---------------------------------------------------------------------------
// Arduino entry points
// ---------------------------------------------------------------------------
void setup() {
#if DEBUG_SERIAL
  Serial.begin(SERIAL_BAUD);
#endif

  initMotor();
  initSensors();
  pinMode(BUTTON_PIN, INPUT);  // as in M5Unified for the AtomS3 Lite
}

void loop() {
  updateSensors();
  updateMotor();
  updateSeries();
  updateButton();
}
