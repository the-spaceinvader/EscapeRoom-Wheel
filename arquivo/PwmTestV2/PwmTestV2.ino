/*
 * Project:     Wheel
 * Phase:       1 - PWM characterisation of the motor (bench test), version 2
 * Hardware:    M5Stack AtomS3 Lite + Unit HBridge v1.1 (I2C, on the Grove port)
 *              + 12 V DC motor (Cytron Power Window Motor with Coupling),
 *              motor loose on the bench
 * Author:      <author>
 * Date:        <date>
 *
 * Description: Same bench test as PwmTest, with two robustness changes:
 *                1. STOP is confirmed. The STOP command is written, the direction
 *                   register is read back and the write is repeated until the
 *                   HBridge reports STOP (up to STOP_MAX_TRIES attempts,
 *                   STOP_RETRY_MS apart). Every I2C result is checked.
 *                2. The motor current is read with a checked I2C transfer. An I2C
 *                   error (no ACK or a short read) stops the trial instead of
 *                   being turned into a NaN value by the library.
 *              Everything else (commands, defaults, trial logic) is unchanged.
 *              Serial commands (115200 baud, end each line with Enter):
 *                d<1..100>       duty cycle in percent        (e.g. d40); applied
 *                                at once if the motor is running
 *                f<100..10000>   PWM frequency in Hz          (e.g. f2000)
 *                g               start a trial
 *                x               stop the motor now
 *                v               toggle the direction
 *                t<1..10>        trial duration in seconds (default 2)
 *                c0 / c1         do not read / read the motor current while the
 *                                motor runs (default c1)
 *                ?               print the current settings
 *              The AtomS3 Lite button also starts a trial and stops it again.
 *              Settings are applied at the start of the next trial.
 *              The motor current is read every CURRENT_LOG_INTERVAL_MS; the
 *              trial stops by itself on an I2C error, on an invalid (NaN) reading
 *              or when the reading stays frozen on the same value. At the end of
 *              each trial the mean and the maximum current are printed.
 *              The HBridge current reading saturates at about 4.1 A (assuming a
 *              3.3 V ADC reference) and is only an indication.
 *              STOP leaves the motor outputs open (coast), not braking.
 *              The HBridge logic is powered from the Grove 5 V and keeps its last
 *              command when the 12 V is cut. If STOP cannot be confirmed, cut the
 *              12 V and also power-cycle the AtomS3 Lite USB before reconnecting.
 *              Temporary test sketch: not part of the final game firmware.
 */

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <string.h>
#include "M5UnitHbridge.h"

// ---------------------------------------------------------------------------
// Hardware
// ---------------------------------------------------------------------------
constexpr uint8_t  HBRIDGE_SDA_PIN = 2;          // Grove yellow
constexpr uint8_t  HBRIDGE_SCL_PIN = 1;          // Grove white
constexpr uint32_t HBRIDGE_I2C_HZ = 100000L;
constexpr uint8_t  BUTTON_PIN = 41;              // AtomS3 Lite button, active LOW

// ---------------------------------------------------------------------------
// Test limits and timing
// ---------------------------------------------------------------------------
constexpr unsigned long SERIAL_BAUD = 115200;
constexpr unsigned long DEFAULT_AUTO_STOP_MS = 2000;
constexpr unsigned long AUTO_STOP_MIN_S = 1;
constexpr unsigned long AUTO_STOP_MAX_S = 10;
constexpr unsigned long CURRENT_LOG_INTERVAL_MS = 100;
constexpr unsigned long BUTTON_RELEASE_MS = 50;      // debounce for the release
constexpr unsigned long HBRIDGE_RETRY_MS = 1000;

constexpr uint8_t  DUTY_MIN_PERCENT = 1;
constexpr uint8_t  DUTY_MAX_PERCENT = 100;
constexpr uint16_t FREQ_MIN_HZ = 100;     // HBridge firmware minimum
constexpr uint16_t FREQ_MAX_HZ = 10000;   // documented range of the Unit HBridge (100..10000 Hz)

constexpr uint8_t  DEFAULT_DUTY_PERCENT = 40;
constexpr uint16_t DEFAULT_FREQ_HZ = 1000;   // HBridge default

// The HBridge current reading has been seen frozen on a fixed value. A trial
// stops when this many consecutive samples are exactly equal.
constexpr uint8_t FROZEN_CURRENT_SAMPLES = 5;

// STOP confirmation: write STOP, read the direction back, repeat if needed
constexpr uint8_t       STOP_MAX_TRIES = 5;
constexpr unsigned long STOP_RETRY_MS = 20;

constexpr size_t COMMAND_BUFFER_SIZE = 16;

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
M5UnitHbridge hbridge;

uint8_t  dutyPercent = DEFAULT_DUTY_PERCENT;
uint16_t frequencyHz = DEFAULT_FREQ_HZ;
hbridge_direction_t direction = HBRIDGE_FORWARD;

bool running = false;
bool readCurrent = true;   // false = no I2C reads while the motor runs (c0)
unsigned long autoStopMs = DEFAULT_AUTO_STOP_MS;
unsigned long trialStartMs = 0;
unsigned long lastCurrentMs = 0;

// Current statistics of the running trial
uint16_t currentSamples = 0;
float currentSumMa = 0.0f;
float currentMaxMa = 0.0f;
float previousCurrentMa = 0.0f;
uint8_t repeatedCurrentCount = 0;   // consecutive samples equal to the previous one

char commandBuffer[COMMAND_BUFFER_SIZE];
size_t commandLength = 0;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
const char* directionName(hbridge_direction_t dir) {
  return dir == HBRIDGE_FORWARD ? "FORWARD" : "BACKWARD";
}

uint16_t dutyToSpeed16Bits(uint8_t percent) {
  return static_cast<uint16_t>((static_cast<uint32_t>(percent) * 65535UL + 50UL) / 100UL);
}

void printSettings() {
  // The HBridge timer runs at 1 MHz, so one period has 1000000 / frequency steps
  const unsigned long periodSteps = 1000000UL / frequencyHz;
  Serial.printf("Settings: duty %u %%, frequency %u Hz (%lu steps per period, "
                "duty step %.2f %%), direction %s, auto-stop %lu ms, current reading %s\n",
                dutyPercent, frequencyHz, periodSteps,
                100.0f / static_cast<float>(periodSteps), directionName(direction),
                autoStopMs, readCurrent ? "ON" : "OFF");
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

// Reads the motor current in amperes. Returns false on an I2C error.
bool readMotorCurrentAmps(float& amps) {
  uint8_t data[4];
  if (!readRegister(HBRIDGE_MOTOR_CURRENT_REG, data, sizeof(data))) return false;
  memcpy(&amps, data, sizeof(amps));
  return true;
}

// Stops the motor and confirms it by reading the direction back. Repeats up to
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
      if (attempt > 1) {
        Serial.printf("STOP confirmed after %u attempts\n", attempt);
      }
      return true;
    }
    delay(STOP_RETRY_MS);
  }

  Serial.printf("WARNING: HBridge did not confirm STOP after %u attempts "
                "(last write %s, last read %s, direction=%u). "
                "Cut the 12 V now.\n",
                STOP_MAX_TRIES, lastWriteOk ? "ok" : "no ACK",
                lastReadOk ? "ok" : "failed", lastReported);
  return false;
}

// ---------------------------------------------------------------------------
// Motor
// ---------------------------------------------------------------------------
void initMotor() {
  while (!hbridge.begin(&Wire, HBRIDGE_I2C_ADDR, HBRIDGE_SDA_PIN,
                        HBRIDGE_SCL_PIN, HBRIDGE_I2C_HZ)) {
    Serial.println("HBridge not found");
    delay(HBRIDGE_RETRY_MS);
  }

  // The library stores the I2C clock in 8 bits, so set it again here
  Wire.setClock(HBRIDGE_I2C_HZ);

  // The HBridge keeps its last command when only the AtomS3 Lite resets
  stopDriver();

  Serial.printf("HBridge firmware version: %u\n", hbridge.getFirmwareVersion());
}

void printTrialSummary(const char* reason) {
  const unsigned long durationMs = millis() - trialStartMs;
  if (currentSamples > 0) {
    Serial.printf("Trial ended (%s) after %lu ms: duty %u %%, %u Hz, %s | "
                  "current mean %.0f mA, max %.0f mA, %u valid samples\n",
                  reason, durationMs, dutyPercent, frequencyHz, directionName(direction),
                  currentSumMa / currentSamples, currentMaxMa, currentSamples);
  } else {
    Serial.printf("Trial ended (%s) after %lu ms: duty %u %%, %u Hz, %s | %s\n",
                  reason, durationMs, dutyPercent, frequencyHz, directionName(direction),
                  readCurrent ? "no valid current samples" : "current not read");
  }
}

void stopMotor(const char* reason) {
  const bool stopped = stopDriver();
  running = false;
  printTrialSummary(reason);
  if (!stopped) {
    Serial.println("STOP NOT CONFIRMED: the motor may still be running.");
  }
}

void startMotor() {
  currentSamples = 0;
  currentSumMa = 0.0f;
  currentMaxMa = 0.0f;
  previousCurrentMa = 0.0f;
  repeatedCurrentCount = 0;

  // Frequency and speed first, direction last (the direction write starts the motor)
  hbridge.setDriverPWMFreq(frequencyHz);
  hbridge.setDriverSpeed16Bits(dutyToSpeed16Bits(dutyPercent));
  hbridge.setDriverDirection(direction);

  Serial.printf("Start: duty %u %%, %u Hz, %s\n",
                dutyPercent, frequencyHz, directionName(direction));
  trialStartMs = millis();
  lastCurrentMs = trialStartMs;
  running = true;
}

void updateTrial() {
  if (!running) return;

  const unsigned long now = millis();
  if ((now - trialStartMs) >= autoStopMs) {
    stopMotor("auto-stop");
    return;
  }

  if (readCurrent && (now - lastCurrentMs) >= CURRENT_LOG_INTERVAL_MS) {
    lastCurrentMs = now;

    float currentA = 0.0f;
    if (!readMotorCurrentAmps(currentA)) {
      Serial.printf("t=%lu ms  I2C error reading the current\n", now - trialStartMs);
      stopMotor("I2C error reading current");
      return;
    }

    const float currentMa = currentA * 1000.0f;
    if (isnan(currentMa)) {
      Serial.printf("t=%lu ms  current=NaN\n", now - trialStartMs);
      stopMotor("invalid current reading");
      return;
    }
    currentSamples++;
    currentSumMa += currentMa;
    if (currentMa > currentMaxMa) currentMaxMa = currentMa;
    Serial.printf("t=%lu ms  current=%.0f mA\n", now - trialStartMs, currentMa);

    // Detect a frozen reading (identical value several times in a row)
    if (currentSamples > 1 && currentMa == previousCurrentMa) {
      repeatedCurrentCount++;
    } else {
      repeatedCurrentCount = 0;
    }
    previousCurrentMa = currentMa;
    if (repeatedCurrentCount >= FROZEN_CURRENT_SAMPLES - 1) {
      stopMotor("frozen current reading");
      return;
    }
  }
}

// ---------------------------------------------------------------------------
// Serial commands
// ---------------------------------------------------------------------------
void handleCommand(const char* command) {
  const char letter = command[0];
  const long value = atol(command + 1);

  switch (letter) {
    case 'd':
      if (value < DUTY_MIN_PERCENT || value > DUTY_MAX_PERCENT) {
        Serial.printf("Duty must be %u..%u %%\n", DUTY_MIN_PERCENT, DUTY_MAX_PERCENT);
      } else {
        dutyPercent = static_cast<uint8_t>(value);
        if (running) {
          // Applied at once while the motor runs (start high, then lower the duty)
          hbridge.setDriverSpeed16Bits(dutyToSpeed16Bits(dutyPercent));
          Serial.printf("t=%lu ms  duty changed to %u %% while running\n",
                        millis() - trialStartMs, dutyPercent);
        } else {
          printSettings();
        }
      }
      break;
    case 'f':
      if (value < FREQ_MIN_HZ || value > FREQ_MAX_HZ) {
        Serial.printf("Frequency must be %u..%u Hz\n", FREQ_MIN_HZ, FREQ_MAX_HZ);
      } else {
        frequencyHz = static_cast<uint16_t>(value);
        printSettings();
      }
      break;
    case 'g':
      if (!running) startMotor();
      break;
    case 'x':
      if (running) stopMotor("stopped by command");
      break;
    case 'v':
      if (running) {
        Serial.println("Stop the motor before changing the direction");
      } else {
        direction = (direction == HBRIDGE_FORWARD) ? HBRIDGE_BACKWARD : HBRIDGE_FORWARD;
        printSettings();
      }
      break;
    case 't':
      if (value < static_cast<long>(AUTO_STOP_MIN_S) ||
          value > static_cast<long>(AUTO_STOP_MAX_S)) {
        Serial.printf("Trial time must be %lu..%lu s\n", AUTO_STOP_MIN_S, AUTO_STOP_MAX_S);
      } else {
        autoStopMs = static_cast<unsigned long>(value) * 1000UL;
        printSettings();
      }
      break;
    case 'c':
      if (running) {
        Serial.println("Stop the motor before changing the current reading");
      } else if (value == 0 || value == 1) {
        readCurrent = (value == 1);
        printSettings();
      } else {
        Serial.println("Use c0 (current not read) or c1 (current read)");
      }
      break;
    case '?':
      printSettings();
      break;
    default:
      Serial.println("Commands: d<1..100>  f<100..10000>  c<0|1>  t<1..10>  g  x  v  ?");
      break;
  }
}

void updateSerialCommands() {
  while (Serial.available() > 0) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\n' || c == '\r') {
      if (commandLength > 0) {
        commandBuffer[commandLength] = '\0';
        handleCommand(commandBuffer);
        commandLength = 0;
      }
    } else if (commandLength < COMMAND_BUFFER_SIZE - 1) {
      commandBuffer[commandLength++] = c;
    }
  }
}

// ---------------------------------------------------------------------------
// Button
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

  if (running) {
    stopMotor("stopped by button");
  } else {
    startMotor();
  }
}

// ---------------------------------------------------------------------------
// Arduino entry points
// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(SERIAL_BAUD);
  pinMode(BUTTON_PIN, INPUT);  // as in M5Unified for the AtomS3 Lite
  initMotor();
  Serial.println("PwmTestV2 ready. Commands: d<1..100>  f<100..10000>  c<0|1>  t<1..10>  g  x  v  ?");
  printSettings();
}

void loop() {
  updateSerialCommands();
  updateTrial();
  updateButton();
}
