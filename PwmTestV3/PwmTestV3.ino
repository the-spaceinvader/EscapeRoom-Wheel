/*
 * Project:     Wheel
 * Phase:       1 - HBridge I2C read test while the motor runs (bench test), version 3
 * Hardware:    M5Stack AtomS3 Lite + Unit HBridge v1.1 (I2C, on the Grove port)
 *              + 12 V DC motor (Cytron Power Window Motor with Coupling),
 *              motor loose on the bench
 * Author:      <author>
 * Date:        <date>
 *
 * Description: Copy of PwmTestV2 to find out why the HBridge stops answering on
 *              I2C when it is read while the motor runs. Added on top of V2:
 *                - r<0..3>   register read while a trial runs:
 *                            0 = motor current (0x30, 4 bytes, default)
 *                            1 = direction (0x00, 1 byte)
 *                            2 = firmware version (0xFE, 1 byte)
 *                            3 = ADC channel 4 12-bit (0x20, 2 bytes, NOT the current)
 *                - i<20..1000>  read interval in ms (default 100, as in V2)
 *                - s<50|100>    I2C clock in kHz (default 100)
 *                - z0 / z1      frozen-current check off / on (default z1, as V2);
 *                               use z0 when the motor has no 12 V (constant reading)
 *                - l<0..4000>   current limit in mA (default 0 = off): the trial stops
 *                               at once when a reading reaches it (sensor saturates at ~4100 mA)
 *                - m            monitor: same reads for the trial duration, but the
 *                               motor is NOT started (PWM off)
 *                A read that fails, or a direction/firmware value that is not the
 *                expected one, stops the trial. Each trial prints how many reads
 *                were done. Everything below is as in V2.
 *              Original V2 description:
 *              Same bench test as PwmTest, with two robustness changes:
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
constexpr unsigned long DEFAULT_READ_INTERVAL_MS = 100;   // as CURRENT_LOG_INTERVAL_MS in V2
constexpr unsigned long READ_INTERVAL_MIN_MS = 20;
constexpr unsigned long READ_INTERVAL_MAX_MS = 1000;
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

// Register read during a trial (r command)
enum ReadTarget : uint8_t { READ_CURRENT = 0, READ_DIRECTION = 1, READ_FIRMWARE = 2, READ_ADC12 = 3 };
constexpr uint8_t FIRMWARE_VERSION_REG = 0xFE;
constexpr uint8_t ADC12_REG = 0x20;
constexpr uint8_t EXPECTED_FIRMWARE_VERSION = 2;   // value read at start-up with this unit

ReadTarget readTarget = READ_CURRENT;
unsigned long readIntervalMs = DEFAULT_READ_INTERVAL_MS;
uint16_t i2cClockKhz = HBRIDGE_I2C_HZ / 1000;
bool frozenCheck = true;    // false = do not stop on an unchanging current (z0)
uint16_t currentLimitMa = 0;  // 0 = off; otherwise the trial stops when the reading reaches it (l command)
bool monitorOnly = false;   // true = the trial reads but the motor is not started
uint16_t readCount = 0;     // successful reads in the running trial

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

const char* readTargetName(ReadTarget target) {
  switch (target) {
    case READ_CURRENT:   return "current (0x30, 4 bytes)";
    case READ_DIRECTION: return "direction (0x00, 1 byte)";
    case READ_FIRMWARE:  return "firmware version (0xFE, 1 byte)";
    default:             return "ADC channel 4 12-bit (0x20, 2 bytes)";
  }
}

void printSettings() {
  // The HBridge timer runs at 1 MHz, so one period has 1000000 / frequency steps
  const unsigned long periodSteps = 1000000UL / frequencyHz;
  Serial.printf("Settings: duty %u %%, frequency %u Hz (%lu steps per period, "
                "duty step %.2f %%), direction %s, auto-stop %lu ms, current reading %s\n",
                dutyPercent, frequencyHz, periodSteps,
                100.0f / static_cast<float>(periodSteps), directionName(direction),
                autoStopMs, readCurrent ? "ON" : "OFF");
  Serial.printf("Reads: %s, every %lu ms, I2C clock %u kHz, frozen check %s, current limit %u mA\n",
                readTargetName(readTarget), readIntervalMs, i2cClockKhz,
                frozenCheck ? "ON" : "OFF", currentLimitMa);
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
                  (readCurrent && readTarget == READ_CURRENT) ? "no valid current samples"
                                                              : "current not read");
  }
  if (readCurrent) {
    Serial.printf("Register reads ok in this trial: %u (%s, every %lu ms, I2C %u kHz%s)\n",
                  readCount, readTargetName(readTarget), readIntervalMs, i2cClockKhz,
                  monitorOnly ? ", monitor only, motor not started" : "");
  }
}

void stopMotor(const char* reason) {
  // In monitor mode the motor was never started: nothing to stop
  const bool stopped = monitorOnly ? true : stopDriver();
  running = false;
  printTrialSummary(reason);
  if (!stopped) {
    Serial.println("STOP NOT CONFIRMED: the motor may still be running.");
  }
}

// monitor = true: run the trial and its reads without starting the motor
void startMotor(bool monitor = false) {
  currentSamples = 0;
  currentSumMa = 0.0f;
  currentMaxMa = 0.0f;
  previousCurrentMa = 0.0f;
  repeatedCurrentCount = 0;
  readCount = 0;
  monitorOnly = monitor;

  if (monitor) {
    Serial.println("Monitor start: reads only, motor NOT started");
  } else {
    // Frequency and speed first, direction last (the direction write starts the motor)
    hbridge.setDriverPWMFreq(frequencyHz);
    hbridge.setDriverSpeed16Bits(dutyToSpeed16Bits(dutyPercent));
    hbridge.setDriverDirection(direction);

    Serial.printf("Start: duty %u %%, %u Hz, %s\n",
                  dutyPercent, frequencyHz, directionName(direction));
  }
  trialStartMs = millis();
  lastCurrentMs = trialStartMs;
  running = true;
}

// Reads the register selected by the r command (direction, firmware or ADC12).
// Returns false, after stopping the trial, on an I2C error or an unexpected value.
bool readOtherRegister(unsigned long elapsedMs) {
  uint8_t data[2] = {0, 0};
  uint8_t reg = 0;
  uint8_t length = 1;
  if (readTarget == READ_DIRECTION) {
    reg = HBRIDGE_CONFIG_REG;
  } else if (readTarget == READ_FIRMWARE) {
    reg = FIRMWARE_VERSION_REG;
  } else {
    reg = ADC12_REG;
    length = 2;
  }

  if (!readRegister(reg, data, length)) {
    Serial.printf("t=%lu ms  I2C error reading register 0x%02X\n", elapsedMs, reg);
    stopMotor("I2C error reading register");
    return false;
  }

  if (readTarget == READ_DIRECTION) {
    const uint8_t expected = monitorOnly ? HBRIDGE_STOP : static_cast<uint8_t>(direction);
    Serial.printf("t=%lu ms  direction=%u\n", elapsedMs, data[0]);
    if (data[0] != expected) {
      stopMotor("unexpected direction value");
      return false;
    }
  } else if (readTarget == READ_FIRMWARE) {
    Serial.printf("t=%lu ms  firmware=%u\n", elapsedMs, data[0]);
    if (data[0] != EXPECTED_FIRMWARE_VERSION) {
      stopMotor("unexpected firmware value");
      return false;
    }
  } else {
    const uint16_t adc = static_cast<uint16_t>(data[0] | (data[1] << 8));
    Serial.printf("t=%lu ms  adc12=%u\n", elapsedMs, adc);
  }
  readCount++;
  return true;
}

void updateTrial() {
  if (!running) return;

  const unsigned long now = millis();
  if ((now - trialStartMs) >= autoStopMs) {
    stopMotor("auto-stop");
    return;
  }

  if (readCurrent && readTarget != READ_CURRENT && (now - lastCurrentMs) >= readIntervalMs) {
    lastCurrentMs = now;
    if (!readOtherRegister(now - trialStartMs)) return;
  } else if (readCurrent && (now - lastCurrentMs) >= readIntervalMs) {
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
    readCount++;
    currentSamples++;
    currentSumMa += currentMa;
    if (currentLimitMa > 0 && currentMa >= static_cast<float>(currentLimitMa)) {
      Serial.printf("t=%lu ms  current=%.0f mA  LIMIT %u mA reached\n",
                    now - trialStartMs, currentMa, currentLimitMa);
      if (currentMa > currentMaxMa) currentMaxMa = currentMa;
      stopMotor("current limit reached");
      return;
    }
    if (currentMa > currentMaxMa) currentMaxMa = currentMa;
    Serial.printf("t=%lu ms  current=%.0f mA\n", now - trialStartMs, currentMa);

    // Detect a frozen reading (identical value several times in a row)
    if (currentSamples > 1 && currentMa == previousCurrentMa) {
      repeatedCurrentCount++;
    } else {
      repeatedCurrentCount = 0;
    }
    previousCurrentMa = currentMa;
    // Not in monitor mode: with the motor stopped the reading is constant by nature
    if (frozenCheck && !monitorOnly && repeatedCurrentCount >= FROZEN_CURRENT_SAMPLES - 1) {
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
        if (running && monitorOnly) {
          Serial.println("Monitor mode: the motor is not running, duty not applied");
        } else if (running) {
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
    case 'r':
      if (running) {
        Serial.println("Stop the motor before changing the register read");
      } else if (value >= 0 && value <= 3) {
        readTarget = static_cast<ReadTarget>(value);
        printSettings();
      } else {
        Serial.println("Use r0 (current), r1 (direction), r2 (firmware) or r3 (ADC12)");
      }
      break;
    case 'i':
      if (running) {
        Serial.println("Stop the motor before changing the read interval");
      } else if (value < static_cast<long>(READ_INTERVAL_MIN_MS) ||
                 value > static_cast<long>(READ_INTERVAL_MAX_MS)) {
        Serial.printf("Read interval must be %lu..%lu ms\n",
                      READ_INTERVAL_MIN_MS, READ_INTERVAL_MAX_MS);
      } else {
        readIntervalMs = static_cast<unsigned long>(value);
        printSettings();
      }
      break;
    case 's':
      if (running) {
        Serial.println("Stop the motor before changing the I2C clock");
      } else if (value == 50 || value == 100) {
        i2cClockKhz = static_cast<uint16_t>(value);
        Wire.setClock(static_cast<uint32_t>(i2cClockKhz) * 1000UL);
        printSettings();
      } else {
        Serial.println("Use s50 or s100 (I2C clock in kHz)");
      }
      break;
    case 'z':
      if (running) {
        Serial.println("Stop the motor before changing the frozen-current check");
      } else if (value == 0 || value == 1) {
        frozenCheck = (value == 1);
        Serial.printf("Frozen-current check %s\n", frozenCheck ? "ON" : "OFF");
      } else {
        Serial.println("Use z0 (check off) or z1 (check on)");
      }
      break;
    case 'l':
      if (running) {
        Serial.println("Stop the motor before changing the current limit");
      } else if (value < 0 || value > 4000) {
        Serial.println("Current limit must be 0..4000 mA (0 = off)");
      } else {
        currentLimitMa = static_cast<uint16_t>(value);
        if (currentLimitMa == 0) {
          Serial.println("Current limit OFF");
        } else {
          Serial.printf("Current limit %u mA\n", currentLimitMa);
        }
      }
      break;
    case 'm':
      if (running) {
        Serial.println("A trial is already running");
      } else if (!readCurrent) {
        Serial.println("Monitor needs reads on: use c1 first");
      } else {
        startMotor(true);
      }
      break;
    case '?':
      printSettings();
      break;
    default:
      Serial.println("Commands: d<1..100>  f<100..10000>  c<0|1>  t<1..10>  r<0..3>  "
                     "i<20..1000>  s<50|100>  z<0|1>  l<0..4000>  g  m  x  v  ?");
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
  Serial.println("PwmTestV3 ready. Commands: d<1..100>  f<100..10000>  c<0|1>  t<1..10>  "
                 "r<0..3>  i<20..1000>  s<50|100>  z<0|1>  l<0..4000>  g  m  x  v  ?");
  printSettings();
}

void loop() {
  updateSerialCommands();
  updateTrial();
  updateButton();
}
