#include <Arduino.h>

// ============================================================================
// PIN DEFINITIONS
// ============================================================================

// Inputs (12 total) - switch to ground
#define PIN_LOCK     46    // Ignition lock (connects to +12V)
#define PIN_TURNL    47    // Turn left
#define PIN_TURNR    48    // Turn right
#define PIN_LIGHT    21    // Light control
#define PIN_START    22    // Starter button
#define PIN_HORN     23    // Horn button
#define PIN_BRAKE    1     // Brake switch (front/rear parallel)
#define PIN_KILL     2     // Kill switch
#define PIN_STAND    3     // Side stand switch
#define PIN_AUX1     4     // Auxiliary input 1
#define PIN_AUX2     5     // Auxiliary input 2
#define PIN_SPEED    6     // Speed sensor (optional, on AUX2 when used)

// Outputs (10 total) - switch +12V, loads connected to ground
#define PIN_TURNL_OUT    9   // Left turn indicator
#define PIN_TURNR_OUT   10   // Right turn indicator
#define PIN_LIGHT_OUT   11   // Low beam
#define PIN_HIBEAM_OUT  12   // High beam
#define PIN_BRAKE_OUT   13   // Brake light
#define PIN_HORN_OUT    41   // Horn relay
#define PIN_START_OUT1  44   // Starter output 1 (2 wires for 30A)
#define PIN_START_OUT2  45   // Starter output 2
#define PIN_IGN_OUT     42   // Ignition system
#define PIN_AUX1_OUT    43   // Auxiliary output 1
#define PIN_AUX2_OUT    40   // Auxiliary output 2

// Status LED pins (if available)
#define LED_STATUS     2    // Built-in LED or status indicator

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
  BRAKE_FLASH_2X = 4,  // 2x flash then 1s continuous
  BRAKE_3S_FLASH = 5,  // 3s continuous then flash
  BRAKE_EMERGENCY = 6  // Emergency braking mode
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
  uint8_t standKillMode;      // Menu 11
  uint8_t parkingLightMode;   // Menu 12
};

// ============================================================================
// STATE VARIABLES
// ============================================================================

Settings settings = {
  .handlebarConfig = CONFIG_C,
  .rearLightMode = 0,
  .turnSignalMode = TURN_10S,
  .brakeLightMode = BRAKE_CONTINUOUS,
  .alarmMode = 0,  // Alarm deactivated
  .positionLight = 0,
  .moWaveEnabled = false,
  .lowBeamMode = 0,  // Low beam on after engine start
  .aux1Mode = 0,
  .aux2Mode = 0,
  .standKillMode = 0,
  .parkingLightMode = 0
};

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
// unchanged for DEBOUNCE_DELAY ms (see inputActive). State is kept per GPIO.
struct DebouncedInput {
  bool seen;                       // pin has been read at least once
  int rawLevel;                    // last raw level read
  int stableLevel;                 // debounced level returned to the handlers
  unsigned long lastDebounceTime;  // millis() of the last raw level change
};
DebouncedInput debouncedInputs[SOC_GPIO_PIN_COUNT] = {};
const unsigned long DEBOUNCE_DELAY = 50;

// ============================================================================
// HELPER FUNCTIONS
// ============================================================================

inline void outputOn(int pin) {
  digitalWrite(pin, HIGH);  // Outputs switch +12V
}

inline void outputOff(int pin) {
  digitalWrite(pin, LOW);
}

// Debounced input read. The first read of a pin returns its real level
// (setup() reads PIN_HORN once for setup-mode entry before loop() runs).
inline bool inputActive(int pin) {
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
    if (pin == PIN_BRAKE && in.rawLevel == LOW) {
      // Brake: switch the brake light on at the first read (no 50 ms delay,
      // ~1.5 m at 100 km/h); only the release is debounced.
      in.stableLevel = LOW;
    }
    level = in.stableLevel;
  }
  if (pin == PIN_LOCK) {
    return level == HIGH;  // LOCK connects to +12V
  }
  return level == LOW;  // All other inputs switch to ground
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
    pinMode(PIN_BRAKE_OUT, OUTPUT);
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
          pinMode(PIN_BRAKE_OUT, OUTPUT);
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
      ledcWrite(PIN_BRAKE_OUT, fullDuty - (fullDuty - minDuty) * dist / 167);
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
      // Repeating cycle while held: 2 flashes (200ms on / 200ms off), then 1s continuous
      unsigned long t = (millis() - brakePressTime) % 1800;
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
  bool lockState = inputActive(PIN_LOCK);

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

  bool leftState = inputActive(PIN_TURNL);
  bool rightState = inputActive(PIN_TURNR);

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

  bool lightState = inputActive(PIN_LIGHT);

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

  bool startState = inputActive(PIN_START);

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
  hornPressed = inputActive(PIN_HORN);
}

void handleBrake() {
  bool brakeState = inputActive(PIN_BRAKE);
  
  if (brakeState && !brakePressed) {
    brakePressTime = millis();
    lastBrakeFlash = millis();
  }
  
  brakePressed = brakeState;
}

void handleKill() {
  bool killState = inputActive(PIN_KILL);
  
  if (settings.standKillMode % 3 == 0) {
    // KILL N/O (normally open): kill while the input is active
    killSwitchActive = killState;
  } else if (settings.standKillMode % 3 == 1) {
    // KILL N/C (normally closed): kill while the input is open
    killSwitchActive = !killState;
  } else {
    // No kill switch
    killSwitchActive = false;
  }
  killActive = killSwitchActive || softKillActive;
  
  if (killActive) {
    engineRunning = false;
  }
}

void handleStand() {
  // Side stand switch, mode = standKillMode / 3 (the % 3 part is the kill switch):
  // 0 = not used, 1 = N/O (closes to ground when the stand is down),
  // 2 = N/C (opens when the stand is down; a broken wire also reads as down).
  // There is no gear/neutral input, so a down stand only blocks the starter;
  // it never cuts a running engine (e.g. warming up on the stand).
  bool standState = inputActive(PIN_STAND);
  uint8_t standMode = settings.standKillMode / 3;

  if (standMode == 1) {
    standDown = standState;
  } else if (standMode == 2) {
    standDown = !standState;
  } else {
    standDown = false;
  }
}

// ============================================================================
// SETUP MODE
// ============================================================================

void enterSetupMode() {
  if (inputActive(PIN_HORN) && !ignitionOn) {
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
  Serial.println("mo.unit emulator starting...");

  // Configure input pins
  pinMode(PIN_LOCK, INPUT_PULLDOWN);
  pinMode(PIN_TURNL, INPUT_PULLUP);
  pinMode(PIN_TURNR, INPUT_PULLUP);
  pinMode(PIN_LIGHT, INPUT_PULLUP);
  pinMode(PIN_START, INPUT_PULLUP);
  pinMode(PIN_HORN, INPUT_PULLUP);
  pinMode(PIN_BRAKE, INPUT_PULLUP);
  pinMode(PIN_KILL, INPUT_PULLUP);
  pinMode(PIN_STAND, INPUT_PULLUP);
  pinMode(PIN_AUX1, INPUT_PULLUP);
  pinMode(PIN_AUX2, INPUT_PULLUP);
  pinMode(PIN_SPEED, INPUT_PULLUP);

  // Configure output pins
  pinMode(PIN_TURNL_OUT, OUTPUT);
  pinMode(PIN_TURNR_OUT, OUTPUT);
  pinMode(PIN_LIGHT_OUT, OUTPUT);
  pinMode(PIN_HIBEAM_OUT, OUTPUT);
  pinMode(PIN_BRAKE_OUT, OUTPUT);
  pinMode(PIN_HORN_OUT, OUTPUT);
  pinMode(PIN_START_OUT1, OUTPUT);
  pinMode(PIN_START_OUT2, OUTPUT);
  pinMode(PIN_IGN_OUT, OUTPUT);
  pinMode(PIN_AUX1_OUT, OUTPUT);
  pinMode(PIN_AUX2_OUT, OUTPUT);
  pinMode(LED_STATUS, OUTPUT);

  // Initialize all outputs to OFF
  outputOff(PIN_TURNL_OUT);
  outputOff(PIN_TURNR_OUT);
  outputOff(PIN_LIGHT_OUT);
  outputOff(PIN_HIBEAM_OUT);
  outputOff(PIN_BRAKE_OUT);
  outputOff(PIN_HORN_OUT);
  outputOff(PIN_START_OUT1);
  outputOff(PIN_START_OUT2);
  outputOff(PIN_IGN_OUT);
  outputOff(PIN_AUX1_OUT);
  outputOff(PIN_AUX2_OUT);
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
  if (inputActive(PIN_HORN)) {
    enterSetupMode();
  }

  Serial.println("mo.unit ready.");
}

// ============================================================================
// MAIN LOOP
// ============================================================================

void loop() {
  // Handle setup mode exit
  if (inSetupMode && inputActive(PIN_HORN) && millis() - setupEnterTime > 2000) {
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
    if (inputActive(PIN_HORN) && millis() - setupEnterTime > 2000) {
      exitSetupMode();
    }
  }

  delay(10);  // Small delay to prevent excessive CPU usage
}
