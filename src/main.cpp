#include <Arduino.h>

#include "board.h"   // pin map and output polarity of the selected board
#include "config.h"  // user settings (defaults; override in config_local.h)

// Set by scripts/version.py at build time (see VERSIONING.md)
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "unknown"
#endif
#ifndef FIRMWARE_ENV
#define FIRMWARE_ENV "unknown"
#endif

// ============================================================================
// CONFIGURATION STRUCTURES
// ============================================================================

enum HandlebarConfig {
  CONFIG_A = 0,  // 5 pushbuttons
  CONFIG_B = 1,  // Harley/BMW
  CONFIG_C = 2,  // Japanese/European
  CONFIG_D = 3,  // Ducati
  CONFIG_E = 4   // 4 pushbuttons
};

enum TurnSignalMode {
  TURN_OFF = 0,
  TURN_DISTANCE = 1,  // 50m or 10s at >10km/h
  TURN_10S = 2,
  TURN_20S = 3,
  TURN_30S = 4
};

enum BrakeLightMode {
  BRAKE_CONTINUOUS = 0,
  BRAKE_FADE = 1,      // Fade in/out 3Hz
  BRAKE_FLASH_5HZ = 2,
  BRAKE_FLASH_8X = 3,  // 8x flash then continuous
  BRAKE_FLASH_2X = 4,  // 2x flash then continuous
  BRAKE_3S_FLASH = 5,  // 3s continuous then flash
  BRAKE_EMERGENCY = 6  // Emergency braking mode
};

// Contact type of an input (CFG_INPUT_* in config.h). Inputs switch to ground.
enum InputContact : uint8_t {
  CONTACT_NO = 0,         // normally open: closes (LOW) when active
  CONTACT_NC = 1,         // normally closed: opens (HIGH) when active
  CONTACT_NOT_FITTED = 2  // no switch on this bike: never active
};

// Input functions, read through functionActive()
enum InputFunction : uint8_t {
  IN_TURNL, IN_TURNR, IN_LIGHT, IN_START, IN_HORN, IN_BRAKE, IN_KILL, IN_STAND,
  IN_COUNT
};
const int INPUT_PINS[IN_COUNT] = {
  PIN_TURNL, PIN_TURNR, PIN_LIGHT, PIN_START, PIN_HORN, PIN_BRAKE, PIN_KILL, PIN_STAND
};
const char *const INPUT_NAMES[IN_COUNT] = {
  "TURNL", "TURNR", "LIGHT", "START", "HORN", "BRAKE", "KILL", "STAND"
};

struct Settings {
  HandlebarConfig handlebarConfig;
  uint8_t rearLightMode;      // Menu 2
  TurnSignalMode turnSignalMode;
  BrakeLightMode brakeLightMode;
  uint8_t alarmMode;          // Menu 5
  uint8_t positionLight;      // Menu 6 (0-9, brightness 0-50%)
  bool moWaveEnabled;         // Menu 7
  uint8_t lowBeamMode;        // Menu 8
  uint8_t aux1Mode;           // Menu 9
  uint8_t aux2Mode;           // Menu 10
  uint8_t parkingLightMode;   // Menu 12
  InputContact inputContact[IN_COUNT];  // per input function (#17)
};

// ============================================================================
// STATE VARIABLES
// ============================================================================

Settings settings = {
  .handlebarConfig = CONFIG_C,
  .rearLightMode = 0,
  .turnSignalMode = CFG_TURN_SIGNAL_MODE,
  .brakeLightMode = CFG_BRAKE_LIGHT_MODE,
  .alarmMode = 0,  // Alarm deactivated
  .positionLight = 0,
  .moWaveEnabled = false,
  .lowBeamMode = 0,  // Low beam on after engine start
  .aux1Mode = 0,
  .aux2Mode = 0,
  .parkingLightMode = 0,
  .inputContact = {
    CFG_INPUT_TURNL, CFG_INPUT_TURNR, CFG_INPUT_LIGHT, CFG_INPUT_START,
    CFG_INPUT_HORN, CFG_INPUT_BRAKE, CFG_INPUT_KILL, CFG_INPUT_STAND
  }
};
static_assert(CFG_INPUT_START != CONTACT_NC,
              "CFG_INPUT_START cannot be CONTACT_NC: a broken wire would crank the engine");
static_assert(CFG_DEBOUNCE_MS >= 0 && CFG_DEBOUNCE_MS <= 500, "CFG_DEBOUNCE_MS must be 0..500");

// State flags
bool ignitionOn = false;
bool engineRunning = false;
bool lowBeamOn = false;
bool highBeamOn = false;
bool leftTurnOn = false;
bool rightTurnOn = false;
bool hazardLightsOn = false;
bool hazardFromEmergencyBrake = false;  // hazards switched on by BRAKE_EMERGENCY, not by the rider
unsigned long lastEmergencyBrakeTime = 0;
bool brakePressed = false;
bool hornPressed = false;
bool startPressed = false;
bool killActive = false;
bool killSwitchActive = false;  // kill switch position, follows the switch
bool softKillActive = false;    // double-click kill on the start button
bool standDown = false;  // Side stand down: blocks the starter (handleStand)

// Timing variables
unsigned long leftTurnStartTime = 0;
unsigned long rightTurnStartTime = 0;
unsigned long brakePressTime = 0;
unsigned long lastBrakeFlash = 0;
bool brakeFlashState = false;
unsigned long hornPressTime = 0;
unsigned long startPressTime = 0;
bool inSetupMode = false;
unsigned long setupEnterTime = 0;

// Flasher timing (1.5Hz = ~667ms period)
const unsigned long FLASHER_PERIOD = 667;
unsigned long lastFlasherToggle = 0;
bool flasherState = false;

// Button debounce: an input only changes state once its raw level has been
// unchanged for DEBOUNCE_DELAY ms (see debouncedLevel). State is kept per GPIO.
struct DebouncedInput {
  bool seen;                       // pin has been read at least once
  int rawLevel;                    // last raw level read
  int stableLevel;                 // debounced level returned to the handlers
  unsigned long lastDebounceTime;  // millis() of the last raw level change
};
DebouncedInput debouncedInputs[SOC_GPIO_PIN_COUNT] = {};
const unsigned long DEBOUNCE_DELAY = CFG_DEBOUNCE_MS;

// ============================================================================
// HELPER FUNCTIONS
// ============================================================================

// Pins that are PIN_NC (no channel on this board) are skipped by all helpers.
const uint8_t OUTPUT_ON_LEVEL  = BOARD_OUTPUT_ACTIVE_LOW ? LOW : HIGH;
const uint8_t OUTPUT_OFF_LEVEL = BOARD_OUTPUT_ACTIVE_LOW ? HIGH : LOW;

inline void outputOn(int pin) {
  if (pin == PIN_NC) return;
  digitalWrite(pin, OUTPUT_ON_LEVEL);  // Outputs switch +12V
}

inline void outputOff(int pin) {
  if (pin == PIN_NC) return;
  digitalWrite(pin, OUTPUT_OFF_LEVEL);
}

// Debounced level of a pin. The first read of a pin returns its real level
// (setup() reads the horn once for setup-mode entry before loop() runs).
// fastLevel (if not -1) is accepted at the first read; only leaving it is
// debounced.
inline int debouncedLevel(int pin, int fastLevel = -1) {
  int level = digitalRead(pin);
  if (pin >= 0 && pin < SOC_GPIO_PIN_COUNT) {
    DebouncedInput &in = debouncedInputs[pin];
    unsigned long now = millis();
    if (!in.seen) {
      in.seen = true;
      in.rawLevel = level;
      in.stableLevel = level;
      in.lastDebounceTime = now;
    } else if (level != in.rawLevel) {
      in.rawLevel = level;  // changed (or bouncing): restart the timer
      in.lastDebounceTime = now;
    } else if (level != in.stableLevel && now - in.lastDebounceTime >= DEBOUNCE_DELAY) {
      in.stableLevel = level;  // unchanged for DEBOUNCE_DELAY ms: accept it
    }
    if (fastLevel != -1 && in.rawLevel == fastLevel) {
      in.stableLevel = fastLevel;
    }
    level = in.stableLevel;
  }
  return level;
}

// Is an input function active? Takes the contact type from the settings.
// Never active when the switch is not fitted or the board has no channel.
inline bool functionActive(InputFunction f) {
  int pin = INPUT_PINS[f];
  InputContact contact = settings.inputContact[f];
  if (pin == PIN_NC || contact == CONTACT_NOT_FITTED) return false;
  int activeLevel = (contact == CONTACT_NC) ? HIGH : LOW;
  // Brake: switch the brake light on at the first read (no debounce delay,
  // 50 ms is ~1.5 m at 100 km/h); only the release is debounced.
  int fastLevel = (f == IN_BRAKE) ? activeLevel : -1;
  return debouncedLevel(pin, fastLevel) == activeLevel;
}

inline bool lockActive() {
#if BOARD_HAS_LOCK_INPUT
  return debouncedLevel(PIN_LOCK) == HIGH;  // LOCK connects to +12V
#else
  return true;  // board is powered through the key: running means key on
#endif
}

// Write the OFF level before switching the pin to output, so an output never
// glitches on at boot (on an active-low board pinMode alone would drive LOW =
// on). The second write covers cores that ignore writes to non-output pins.
inline void setupOutput(int pin) {
  if (pin == PIN_NC) return;
  digitalWrite(pin, OUTPUT_OFF_LEVEL);
  pinMode(pin, OUTPUT);
  digitalWrite(pin, OUTPUT_OFF_LEVEL);
}

inline void setupInput(int pin, uint8_t mode) {
  if (pin == PIN_NC) return;
  pinMode(pin, mode);
}

// Forward declarations
void calibrateOutputs();

// ============================================================================
// OUTPUT CONTROL FUNCTIONS
// ============================================================================

void updateTurnSignals() {
  if (hazardLightsOn) {
    // Hazard lights - both flash together
    if (millis() - lastFlasherToggle >= FLASHER_PERIOD) {
      flasherState = !flasherState;
      lastFlasherToggle = millis();
      outputOn(PIN_TURNL_OUT);
      outputOn(PIN_TURNR_OUT);
      if (!flasherState) {
        outputOff(PIN_TURNL_OUT);
        outputOff(PIN_TURNR_OUT);
      }
    }
  } else {
    // Normal turn signals
    if (leftTurnOn) {
      if (millis() - lastFlasherToggle >= FLASHER_PERIOD) {
        flasherState = !flasherState;
        lastFlasherToggle = millis();
      }
      outputOn(PIN_TURNL_OUT);
      if (!flasherState) {
        outputOff(PIN_TURNL_OUT);
      }
      outputOff(PIN_TURNR_OUT);
    } else if (rightTurnOn) {
      if (millis() - lastFlasherToggle >= FLASHER_PERIOD) {
        flasherState = !flasherState;
        lastFlasherToggle = millis();
      }
      outputOn(PIN_TURNR_OUT);
      if (!flasherState) {
        outputOff(PIN_TURNR_OUT);
      }
      outputOff(PIN_TURNL_OUT);
    } else {
      outputOff(PIN_TURNL_OUT);
      outputOff(PIN_TURNR_OUT);
    }
  }
}

void updateLights() {
  if (!ignitionOn) {
    outputOff(PIN_LIGHT_OUT);
    outputOff(PIN_HIBEAM_OUT);
    return;
  }

  // Low beam control
  if (lowBeamOn) {
    outputOn(PIN_LIGHT_OUT);
  } else {
    outputOff(PIN_LIGHT_OUT);
  }

  // High beam control
  if (highBeamOn) {
    outputOn(PIN_HIBEAM_OUT);
  } else {
    outputOff(PIN_HIBEAM_OUT);
  }
}

// BRAKE_FADE drives the brake output with LEDC PWM; all other modes use digitalWrite
static bool brakePwmActive = false;
static bool brakePwmFailed = false;  // ledcAttach failed once: fade falls back to steady

void updateBrakeLight() {
  // Leave PWM before any digital write to the brake output (also when released)
  if (brakePwmActive && !(brakePressed && settings.brakeLightMode == BRAKE_FADE)) {
    ledcDetach(PIN_BRAKE_OUT);
    setupOutput(PIN_BRAKE_OUT);  // off level first: no glitch on active-low boards
    brakePwmActive = false;
  }

  if (!brakePressed) {
    outputOff(PIN_BRAKE_OUT);
    brakeFlashState = false;
    return;
  }

  switch (settings.brakeLightMode) {
    case BRAKE_CONTINUOUS:
      outputOn(PIN_BRAKE_OUT);
      break;

    case BRAKE_FADE: {
      // Fade in/out with 3Hz (333ms period) via PWM: starts at full brightness,
      // dims to a minimum (never fully dark while braking) and back up
      if (!brakePwmActive && !brakePwmFailed) {
        brakePwmActive = ledcAttach(PIN_BRAKE_OUT, 1000, 8);
        if (!brakePwmActive) {
          brakePwmFailed = true;
          setupOutput(PIN_BRAKE_OUT);  // off level first: no glitch on active-low boards
        }
      }
      if (!brakePwmActive) {
        outputOn(PIN_BRAKE_OUT);
        break;
      }
      const uint32_t fullDuty = 256;  // 8-bit LEDC: 256 = 100%
      const uint32_t minDuty = 32;    // ~12%
      unsigned long phase = (millis() - brakePressTime) % 333;
      unsigned long dist = (phase < 167) ? phase : 333 - phase;  // 0..166
      uint32_t duty = fullDuty - (fullDuty - minDuty) * dist / 167;
      // On an active-low board the output is on while the pin is LOW
      ledcWrite(PIN_BRAKE_OUT, BOARD_OUTPUT_ACTIVE_LOW ? fullDuty - duty : duty);
      break;
    }

    case BRAKE_FLASH_5HZ:
      // Flash with 5Hz (200ms period)
      if (millis() - lastBrakeFlash >= 200) {
        brakeFlashState = !brakeFlashState;
        lastBrakeFlash = millis();
      }
      if (brakeFlashState) {
        outputOn(PIN_BRAKE_OUT);
      } else {
        outputOff(PIN_BRAKE_OUT);
      }
      break;

    case BRAKE_FLASH_8X:
      // 8 flashes then continuous
      // Simplified - flash for 1.6s (8 * 200ms) then continuous
      if (millis() - brakePressTime < 1600) {
        if (millis() - lastBrakeFlash >= 200) {
          brakeFlashState = !brakeFlashState;
          lastBrakeFlash = millis();
        }
        if (brakeFlashState) {
          outputOn(PIN_BRAKE_OUT);
        } else {
          outputOff(PIN_BRAKE_OUT);
        }
      } else {
        outputOn(PIN_BRAKE_OUT);
      }
      break;

    case BRAKE_FLASH_2X: {
      // 2 flashes (200ms on / 200ms off) on press, then steady while held
      unsigned long t = millis() - brakePressTime;
      if (t < 800 && (t / 200) % 2 == 1) {
        outputOff(PIN_BRAKE_OUT);
      } else {
        outputOn(PIN_BRAKE_OUT);
      }
      break;
    }

    case BRAKE_3S_FLASH: {
      // 3s continuous, then flash with 5Hz (200ms on / 200ms off) while held
      unsigned long t = millis() - brakePressTime;
      if (t >= 3000 && ((t - 3000) / 200) % 2 == 0) {
        outputOff(PIN_BRAKE_OUT);
      } else {
        outputOn(PIN_BRAKE_OUT);
      }
      break;
    }

    case BRAKE_EMERGENCY:
      // Emergency braking - flash 5Hz + hazard lights
      // These hazards end 3 s after emergency braking stops (handleTurnSignals);
      // hazards the rider switched on are left alone.
      if (!hazardLightsOn) {
        hazardLightsOn = true;
        hazardFromEmergencyBrake = true;
      }
      lastEmergencyBrakeTime = millis();
      if (millis() - lastBrakeFlash >= 200) {
        brakeFlashState = !brakeFlashState;
        lastBrakeFlash = millis();
      }
      if (brakeFlashState) {
        outputOn(PIN_BRAKE_OUT);
      } else {
        outputOff(PIN_BRAKE_OUT);
      }
      break;

    default:
      outputOn(PIN_BRAKE_OUT);
      break;
  }
}

void updateHorn() {
  if (hornPressed && ignitionOn) {
    outputOn(PIN_HORN_OUT);
  } else {
    outputOff(PIN_HORN_OUT);
  }
}

void updateStarter() {
  // There is no engine sensor (RPM, charge voltage, oil pressure), so the
  // engine is assumed running once the button is released after a press of
  // at least MIN_CRANK_MS with the starter on. Shorter taps (e.g. the
  // double-click kill) do not count.
  const unsigned long MIN_CRANK_MS = 500;
  static bool cranked = false;

  // While the engine is believed running, a start press first waits for the
  // double-click window, so the first tap of a double-click kill never turns
  // the starter of a running engine. A stopped engine cranks at once. To be
  // replaced by real engine detection (#15).
  const unsigned long RUNNING_START_DELAY_MS = 500;

  if (startPressed && ignitionOn && !killActive && !standDown) {
    unsigned long held = millis() - startPressTime;
    unsigned long crankDelay = engineRunning ? RUNNING_START_DELAY_MS : 0;
    if (held < crankDelay) {
      outputOff(PIN_START_OUT1);
      outputOff(PIN_START_OUT2);
    } else if (held - crankDelay < 5000) {
      // Starter can run for max 5 seconds
      outputOn(PIN_START_OUT1);
      outputOn(PIN_START_OUT2);
      if (held - crankDelay >= MIN_CRANK_MS) {
        cranked = true;
      }
    } else {
      outputOff(PIN_START_OUT1);
      outputOff(PIN_START_OUT2);
    }
  } else {
    outputOff(PIN_START_OUT1);
    outputOff(PIN_START_OUT2);
    if (startPressed) {
      cranked = false;  // Held but blocked (ignition off / kill / stand down): no start
    } else if (cranked) {
      cranked = false;
      if (ignitionOn && !killActive) {
        engineRunning = true;
        lowBeamOn = true;  // Low beam on after engine start (default)
        Serial.println("Engine START");
      }
    }
  }
}

void updateIgnition() {
  if (ignitionOn && !killActive) {
    outputOn(PIN_IGN_OUT);
  } else {
    outputOff(PIN_IGN_OUT);
  }
}

void updateAuxOutputs() {
  // AUX1 - simplified: active with ignition
  if (settings.aux1Mode == 0 && ignitionOn) {
    outputOn(PIN_AUX1_OUT);
  } else {
    outputOff(PIN_AUX1_OUT);
  }

  // AUX2 - simplified: active with ignition
  if (settings.aux2Mode == 0 && ignitionOn) {
    outputOn(PIN_AUX2_OUT);
  } else {
    outputOff(PIN_AUX2_OUT);
  }
}

// ============================================================================
// INPUT HANDLING
// ============================================================================

void handleLock() {
  static bool lastLockState = false;
  bool lockState = lockActive();

  if (lockState != lastLockState) {
    lastLockState = lockState;
    if (lockState) {
      // Cold start: initialize system
      ignitionOn = true;
      Serial.println("Ignition ON");
    } else {
      ignitionOn = false;
      engineRunning = false;
      softKillActive = false;
      killActive = killSwitchActive;
      Serial.println("Ignition OFF");
    }
  }
}

void handleTurnSignals() {
  static bool lastLeftState = false;
  static bool lastRightState = false;
  static unsigned long leftPressTime = 0;
  static unsigned long rightPressTime = 0;

  bool leftState = functionActive(IN_TURNL);
  bool rightState = functionActive(IN_TURNR);

  static bool hazardGestureDone = false;

  // Record every press edge (lastLeftState/lastRightState are from the previous loop)
  if (leftState && !lastLeftState) leftPressTime = millis();
  if (rightState && !lastRightState) rightPressTime = millis();

  // Both buttons held for 2 s toggles the hazard lights, once per hold.
  // The hold starts at the later of the two presses.
  if (leftState && rightState) {
    unsigned long pressDuration = millis() - (leftPressTime > rightPressTime ? leftPressTime : rightPressTime);
    if (!hazardGestureDone && pressDuration >= 2000) {
      hazardGestureDone = true;
      hazardLightsOn = !hazardLightsOn;
      hazardFromEmergencyBrake = false;
      leftTurnOn = false;
      rightTurnOn = false;
      Serial.println(hazardLightsOn ? "Hazard lights ON" : "Hazard lights OFF");
    }
  } else {
    hazardGestureDone = false;
  }

  // Hazards switched on by emergency braking end 3 s after it stops
  if (hazardFromEmergencyBrake && millis() - lastEmergencyBrakeTime >= 3000) {
    hazardLightsOn = false;
    hazardFromEmergencyBrake = false;
    Serial.println("Emergency hazard lights OFF");
  }

  // Left turn signal
  if (leftState && !rightState && !hazardLightsOn) {
    if (!lastLeftState) {
      leftTurnOn = !leftTurnOn;  // Toggle
      rightTurnOn = false;
      leftTurnStartTime = millis();
      Serial.println("Left turn toggled");
    }
  }
  lastLeftState = leftState;

  // Right turn signal
  if (rightState && !leftState && !hazardLightsOn) {
    if (!lastRightState) {
      rightTurnOn = !rightTurnOn;  // Toggle
      leftTurnOn = false;
      rightTurnStartTime = millis();
      Serial.println("Right turn toggled");
    }
  }
  lastRightState = rightState;

  // Auto-turn-off based on time/distance
  // TURN_DISTANCE (50m or 10s) falls back to the 10s default: there is no
  // speed input yet (PIN_SPEED is not read), so distance cannot be measured
  if (leftTurnOn && settings.turnSignalMode != TURN_OFF) {
    unsigned long duration = millis() - leftTurnStartTime;
    unsigned long timeout = 10000;  // Default 10s
    if (settings.turnSignalMode == TURN_20S) timeout = 20000;
    if (settings.turnSignalMode == TURN_30S) timeout = 30000;
    
    if (duration >= timeout) {
      leftTurnOn = false;
      Serial.println("Left turn auto-off");
    }
  }

  if (rightTurnOn && settings.turnSignalMode != TURN_OFF) {
    unsigned long duration = millis() - rightTurnStartTime;
    unsigned long timeout = 10000;  // Default 10s
    if (settings.turnSignalMode == TURN_20S) timeout = 20000;
    if (settings.turnSignalMode == TURN_30S) timeout = 30000;
    
    if (duration >= timeout) {
      rightTurnOn = false;
      Serial.println("Right turn auto-off");
    }
  }
}

void handleLight() {
  static bool lastLightState = false;
  static unsigned long lightPressTime = 0;

  bool lightState = functionActive(IN_LIGHT);

  if (lightState != lastLightState) {
    lastLightState = lightState;
    if (lightState) {
      lightPressTime = millis();
    } else {
      unsigned long pressDuration = millis() - lightPressTime;
      
      if (pressDuration < 500) {
        // Brief press: toggle high/low beam or flash high beam
        if (lowBeamOn) {
          highBeamOn = !highBeamOn;
        } else {
          lowBeamOn = true;
        }
        Serial.println("Light toggle");
      } else if (pressDuration >= 2000) {
        // Long press (2s): light off
        lowBeamOn = false;
        highBeamOn = false;
        Serial.println("Lights OFF");
      }
    }
  }
}

void handleStart() {
  static bool lastStartState = false;
  static unsigned long lastStartPress = 0;
  static int doubleClickCount = 0;

  bool startState = functionActive(IN_START);

  if (startState && !lastStartState) {
    unsigned long timeSinceLastPress = millis() - lastStartPress;
    
    if (timeSinceLastPress < 500) {
      // Double click detected
      doubleClickCount++;
      if (doubleClickCount == 2) {
        // Engine kill
        engineRunning = false;
        softKillActive = true;
        killActive = true;
        Serial.println("Engine KILL");
        doubleClickCount = 0;
      }
    } else {
      doubleClickCount = 1;
      // Deliberate new start press: clear the double-click kill
      softKillActive = false;
      killActive = killSwitchActive;
    }
    
    lastStartPress = millis();
    startPressed = true;
    startPressTime = millis();
  }

  if (!startState) {
    startPressed = false;
  }

  lastStartState = startState;
}

void handleHorn() {
  // Setup mode entry (horn held at ignition on) is checked in setup().
  hornPressed = functionActive(IN_HORN);
}

void handleBrake() {
  bool brakeState = functionActive(IN_BRAKE);
  
  if (brakeState && !brakePressed) {
    brakePressTime = millis();
    lastBrakeFlash = millis();
  }
  
  brakePressed = brakeState;
}

void handleKill() {
  // Kill switch position (N/O, N/C or not fitted: see CFG_INPUT_KILL)
  killSwitchActive = functionActive(IN_KILL);
  killActive = killSwitchActive || softKillActive;
  
  if (killActive) {
    engineRunning = false;
  }
}

void handleStand() {
  // Side stand switch (N/O, N/C or not fitted: see CFG_INPUT_STAND). With
  // N/C a broken wire also reads as down. There is no gear/neutral input, so
  // a down stand only blocks the starter; it never cuts a running engine
  // (e.g. warming up on the stand). Engine cut modes: #18.
  standDown = functionActive(IN_STAND);
}

// ============================================================================
// SETUP MODE
// ============================================================================

void enterSetupMode() {
  if (functionActive(IN_HORN) && !ignitionOn) {
    // Hold horn while switching ignition on
    // This is detected in setup()
    inSetupMode = true;
    setupEnterTime = millis();
    Serial.println("Entering SETUP mode");
    // Flash indicators briefly
    for (int i = 0; i < 3; i++) {
      outputOn(PIN_TURNL_OUT);
      outputOn(PIN_TURNR_OUT);
      delay(200);
      outputOff(PIN_TURNL_OUT);
      outputOff(PIN_TURNR_OUT);
      delay(200);
    }
  }
}

void exitSetupMode() {
  if (inSetupMode) {
    inSetupMode = false;
    Serial.println("Exiting SETUP mode - calibration starting");
    // Calibration sequence
    calibrateOutputs();
  }
}

void calibrateOutputs() {
  Serial.println("Calibration started");
  // Calibrate each output by switching on briefly
  outputOn(PIN_TURNL_OUT);
  delay(500);
  outputOff(PIN_TURNL_OUT);
  
  outputOn(PIN_TURNR_OUT);
  delay(500);
  outputOff(PIN_TURNR_OUT);
  
  outputOn(PIN_LIGHT_OUT);
  delay(500);
  outputOff(PIN_LIGHT_OUT);
  
  outputOn(PIN_HIBEAM_OUT);
  delay(500);
  outputOff(PIN_HIBEAM_OUT);
  
  outputOn(PIN_BRAKE_OUT);
  delay(500);
  outputOff(PIN_BRAKE_OUT);
  
  outputOn(PIN_AUX1_OUT);
  delay(500);
  outputOff(PIN_AUX1_OUT);
  
  Serial.println("Calibration completed");
}

// ============================================================================
// ARDUINO SETUP
// ============================================================================

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.printf("moto32 firmware %s (%s)\n", FIRMWARE_VERSION, FIRMWARE_ENV);

  // Input configuration (config.h / config_local.h), for checking on the bench
  static const char *const CONTACT_NAMES[] = {"N/O", "N/C", "not fitted"};
  for (int f = 0; f < IN_COUNT; f++) {
    Serial.printf("Input %-5s: %s%s\n", INPUT_NAMES[f], CONTACT_NAMES[settings.inputContact[f]],
                  INPUT_PINS[f] == PIN_NC ? " (no channel on this board)" : "");
  }

  // Configure input pins (PIN_NC entries are skipped)
#if BOARD_HAS_LOCK_INPUT
  setupInput(PIN_LOCK, INPUT_PULLDOWN);
#endif
  setupInput(PIN_TURNL, INPUT_PULLUP);
  setupInput(PIN_TURNR, INPUT_PULLUP);
  setupInput(PIN_LIGHT, INPUT_PULLUP);
  setupInput(PIN_START, INPUT_PULLUP);
  setupInput(PIN_HORN, INPUT_PULLUP);
  setupInput(PIN_BRAKE, INPUT_PULLUP);
  setupInput(PIN_KILL, INPUT_PULLUP);
  setupInput(PIN_STAND, INPUT_PULLUP);
  setupInput(PIN_AUX1, INPUT_PULLUP);
  setupInput(PIN_AUX2, INPUT_PULLUP);
  setupInput(PIN_SPEED, INPUT_PULLUP);

  // Configure output pins, all OFF
  setupOutput(PIN_TURNL_OUT);
  setupOutput(PIN_TURNR_OUT);
  setupOutput(PIN_LIGHT_OUT);
  setupOutput(PIN_HIBEAM_OUT);
  setupOutput(PIN_BRAKE_OUT);
  setupOutput(PIN_HORN_OUT);
  setupOutput(PIN_START_OUT1);
  setupOutput(PIN_START_OUT2);
  setupOutput(PIN_IGN_OUT);
  setupOutput(PIN_AUX1_OUT);
  setupOutput(PIN_AUX2_OUT);
  pinMode(LED_STATUS, OUTPUT);
  digitalWrite(LED_STATUS, LOW);

  // Cold start initialization - LED test sequence
  Serial.println("Cold start - LED test");
  for (int i = 0; i < 3; i++) {
    digitalWrite(LED_STATUS, HIGH);
    delay(200);
    digitalWrite(LED_STATUS, LOW);
    delay(200);
  }

  // Check for setup mode entry
  if (functionActive(IN_HORN)) {
    enterSetupMode();
  }

  Serial.println("mo.unit ready.");
}

// ============================================================================
// MAIN LOOP
// ============================================================================

void loop() {
  // Handle setup mode exit
  if (inSetupMode && functionActive(IN_HORN) && millis() - setupEnterTime > 2000) {
    // Hold horn for 2s to exit setup
    exitSetupMode();
    delay(500);
    return;
  }

  if (!inSetupMode) {
    // Read inputs
    handleLock();
    handleTurnSignals();
    handleLight();
    handleStart();
    handleHorn();
    handleBrake();
    handleKill();
    handleStand();

    // Update outputs
    updateIgnition();
    updateTurnSignals();
    updateLights();
    updateBrakeLight();
    updateHorn();
    updateStarter();
    updateAuxOutputs();

    // Status LED blinks when ignition is on
    if (ignitionOn && (millis() % 1000 < 100)) {
      digitalWrite(LED_STATUS, HIGH);
    } else {
      digitalWrite(LED_STATUS, LOW);
    }
  } else {
    // Setup mode - simplified, just wait for exit
    if (functionActive(IN_HORN) && millis() - setupEnterTime > 2000) {
      exitSetupMode();
    }
  }

  delay(10);  // Small delay to prevent excessive CPU usage
}
