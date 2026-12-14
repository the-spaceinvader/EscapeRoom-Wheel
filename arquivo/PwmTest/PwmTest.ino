/*
 * Project:     Wheel
 * Phase:       1 - PWM characterisation of the motor (bench test)
 * Hardware:    M5Stack AtomS3 Lite + Unit HBridge v1.1 (I2C, on the Grove port)
 *              + 12 V DC wiper motor (RIDEX 295W0002), motor loose on the bench
 * Author:      <author>
 * Date:        <date>
 *
 * Description: Finds the duty cycle and PWM frequency at which the motor turns
 *              slowly and reliably. Each trial runs the motor in the current
 *              direction for a set time (default DEFAULT_AUTO_STOP_MS, see
 *              the t command) and then stops it.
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
 *              trial stops by itself on an invalid (NaN) reading or when the
 *              reading stays frozen on the same value. At the end of
 *              each trial the mean and the maximum current are printed.
 *              The HBridge current reading saturates at about 4.1 A (assuming a
 *              3.3 V ADC reference) and is only an indication.
 *              STOP leaves the motor outputs open (coast), not braking.
 *              Temporary test sketch: not part of the final game firmware.
 */

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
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
  hbridge.setDriverDirection(HBRIDGE_STOP);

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
  hbridge.setDriverDirection(HBRIDGE_STOP);
  running = false;
  printTrialSummary(reason);

  // Confirm that the HBridge really stopped (0 = STOP)
  const uint8_t reported = hbridge.getDriverDirection();
  if (reported != HBRIDGE_STOP) {
    Serial.printf("WARNING: HBridge still reports direction=%u after STOP. "
                  "Cut the 12 V now.\n", reported);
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
    const float currentMa = hbridge.getMotorCurrent() * 1000.0f;  // library returns A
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
  Serial.println("PwmTest ready. Commands: d<1..100>  f<100..10000>  c<0|1>  t<1..10>  g  x  v  ?");
  printSettings();
}

void loop() {
  updateSerialCommands();
  updateTrial();
  updateButton();
}
