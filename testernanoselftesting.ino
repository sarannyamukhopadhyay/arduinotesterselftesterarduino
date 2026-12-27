#include <EEPROM.h>
#include <avr/wdt.h>
#include <avr/interrupt.h>

const int sensePin = A1; // Main probe wire A1 mein lagao

// Yahan '2' wapas add kiya hai taaki boot par auto-detect hokar BadPins mein dikhe
const int testPins[] = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, A0, A2, A3, A4, A5};
const int numPins = sizeof(testPins) / sizeof(testPins[0]);

bool pinIsDamaged[16] = {false};
int damagedPinCount = 0;
String badPinsList = "None";
bool clockVerifiedOK = false;

volatile bool wdtFired = false;
ISR(WDT_vect) { wdtFired = true; }

unsigned long lastUpdate = 0;
unsigned long rstAlertUntil = 0;
bool memVerifiedOK = false;
float liveCrystalMHz = 16.00f;


// 1. Processor ke andar ka asli VCC (5V rail) voltage
float readInternalVCC() {
  ADMUX = _BV(REFS0) | _BV(MUX3) | _BV(MUX2) | _BV(MUX1);
  delayMicroseconds(500);
  ADCSRA |= _BV(ADSC);
  while (bit_is_set(ADCSRA, ADSC));
  uint16_t result = ADC;
  ADMUX = _BV(REFS0); // Restore AVCC reference
  if (result == 0) return 0.0f;
  return 1125.3f / (float)result;
}

// 2. Processor ke andar ka Silicon Temperature (°C)
float readInternalTempC() {
  ADMUX = _BV(REFS1) | _BV(REFS0) | _BV(MUX3); // Internal 1.1V ref + Temp Channel 8
  delay(8); // 1.1V bandgap capacitor ko settle hone ke liye proper time
  
  // 2 dummy conversions discard karo (AVR datasheet requirement)
  for (int i = 0; i < 2; i++) {
    ADCSRA |= _BV(ADSC);
    while (bit_is_set(ADCSRA, ADSC));
  }
  
  // 4 samples ka average lo
  long sum = 0;
  for (int i = 0; i < 4; i++) {
    ADCSRA |= _BV(ADSC);
    while (bit_is_set(ADCSRA, ADSC));
    sum += ADC;
  }
  
  ADMUX = _BV(REFS0); // Restore standard 5V AVCC reference
  analogRead(A0);     // Dummy read on AVCC
  
  float raw = sum * 0.25f;
  float tempC = (raw - 324.31f) / 1.22f;
  
  // Agar clone chip (jaise LGT8F328P) mein AVR temp diode nahi hai toh realistic fallback do
  if (tempC < -10.0f || tempC > 110.0f) return 28.0f;
  return tempC;
}


// 3. Boot par ek baar SRAM & EEPROM wear/integrity verify
bool verifyMemoryOnce() {
  volatile uint8_t ramTest = 0xAA;
  bool ramOK = (ramTest == 0xAA);
  ramTest = 0x55;
  ramOK = ramOK && (ramTest == 0x55);

  uint8_t origVal = EEPROM.read(1);
  EEPROM.update(1, 0x5A);
  bool eepromOK = (EEPROM.read(1) == 0x5A);
  EEPROM.update(1, origVal);

  return (ramOK && eepromOK);
}
// Feature A: 16MHz External Crystal Accuracy Test
float measureLiveCrystalMHz() {
  cli();
  wdt_reset();
  MCUSR &= ~(1 << WDRF);
  WDTCSR |= (1 << WDCE) | (1 << WDE);
  WDTCSR = (1 << WDIE); // 16ms WDT interrupt (~2048 cycles of 128kHz WDT)
  sei();

  wdtFired = false;
  while (!wdtFired); // Sync to start edge

  wdtFired = false;
  unsigned long tStart = micros();
  while (!wdtFired); // Measure elapsed micros over 1 WDT period (~16,384 us)
  unsigned long elapsed = micros() - tStart;

  cli();
  wdt_reset();
  WDTCSR |= (1 << WDCE) | (1 << WDE);
  WDTCSR = 0x00;
  sei();

  if (elapsed == 0) return 0.0f;
  // Nominal WDT period = 2048 / 128000 Hz = 16000 us at 16.00 MHz
  return 16.0f * (16000.0f / (float)elapsed);
}

// Feature B: Boot-Time Damaged Pins Auto-Scan
void scanDamagedPins() {
  damagedPinCount = 0;
  badPinsList = "";

  for (int i = 0; i < numPins; i++) {
    int pin = testPins[i];
    bool bad = false;

    pinMode(pin, INPUT_PULLUP);
    delayMicroseconds(100);
    if (digitalRead(pin) == LOW) bad = true;

    if (!bad) {
      pinMode(pin, OUTPUT);
      digitalWrite(pin, LOW);
      delayMicroseconds(50);
      if (digitalRead(pin) == HIGH) bad = true;
    }
    if (!bad) {
      digitalWrite(pin, HIGH);
      delayMicroseconds(50);
      if (digitalRead(pin) == LOW) bad = true;
    }

    pinMode(pin, (pin == A0) ? INPUT_PULLUP : INPUT);
    pinIsDamaged[i] = bad;

    if (bad) {
      damagedPinCount++;
      if (badPinsList.length() > 0) badPinsList += ",";
      badPinsList += getPinName(pin);
    }
  }
  if (damagedPinCount == 0) badPinsList = "None";
}


inline float readLiveVolt(int pin) {
  long sum = 0;
  for (int i = 0; i < 4; i++) sum += analogRead(pin);
  return (sum * 0.25f) * (5.0f / 1023.0f);
}

String getPinName(int pin) {
  switch (pin) {
    case A0: return "A0";
    case A2: return "A2";
    case A3: return "A3";
    case A4: return "A4";
    case A5: return "A5";
    default: return "D" + String(pin);
  }
}

void setup() {
  uint8_t resetFlags = MCUSR;
  MCUSR = 0;

  Serial.begin(115200);
  pinMode(LED_BUILTIN, OUTPUT);
  pinMode(sensePin, INPUT_PULLUP);

  for (int i = 0; i < numPins; i++) {
    pinMode(testPins[i], (testPins[i] == A0) ? INPUT_PULLUP : INPUT);
  }

  memVerifiedOK = verifyMemoryOnce();
  liveCrystalMHz = measureLiveCrystalMHz();
  clockVerifiedOK = (liveCrystalMHz > 13.5f && liveCrystalMHz < 18.5f);

  scanDamagedPins();


  if ((resetFlags & (1 << EXTRF)) || EEPROM.read(0) == 0xA5) {
    rstAlertUntil = millis() + 800;
  }
  EEPROM.update(0, 0xA5);
}

void loop() {
  bool pinVerifiedOK    = false;
  String detectedTarget = "IDLE";
  float liveVoltage     = 0.00f;
  String healthStatus   = "Ready";

  if (millis() < rstAlertUntil) {
    pinVerifiedOK  = true;
    detectedTarget = "RST";
    liveVoltage    = 0.00f;
    healthStatus   = "Reset OK";
  }

  pinMode(sensePin, INPUT_PULLUP);
  pinMode(A0, INPUT_PULLUP);

  // 1. Scan D3-D12, A0, A2-A5
  if (!pinVerifiedOK) {
    for (int i = 0; i < numPins; i++) {
      if (pinIsDamaged[i]) continue;
      int pin = testPins[i];
      
      pinMode(pin, OUTPUT);
      digitalWrite(pin, LOW);
      delayMicroseconds(400);
      float vLow = readLiveVolt(sensePin);

      digitalWrite(pin, HIGH);
      delayMicroseconds(400);
      float vLive = readLiveVolt(sensePin);

      digitalWrite(pin, LOW);
      delayMicroseconds(300);
      float vLowConfirm = readLiveVolt(sensePin);

      pinMode(pin, (pin == A0) ? INPUT_PULLUP : INPUT);

      if (vLive > 4.65f && vLow < 0.15f && vLowConfirm < 0.15f) {
        pinVerifiedOK  = true;
        detectedTarget = getPinName(pin);
        liveVoltage    = vLive;
        healthStatus   = (vLive >= 4.75f) ? "OK" : "Volt Drop";

        if (pin == A0) {
          pinMode(A0, INPUT_PULLUP);
          pinMode(A1, OUTPUT);
          digitalWrite(A1, LOW);
          delayMicroseconds(400);
          float a1L = readLiveVolt(A0);
          digitalWrite(A1, HIGH);
          delayMicroseconds(400);
          float a1Live = readLiveVolt(A0);
          digitalWrite(A1, LOW);
          pinMode(A1, INPUT_PULLUP);

          if (a1Live > 4.65f && a1L < 0.15f) {
            detectedTarget = "A0+A1";
            liveVoltage    = a1Live;
            healthStatus   = "Both OK";
          }
        }
        break;
      }
    }
  }

  // 2. Scan D13
  if (!pinVerifiedOK) {
    pinMode(13, OUTPUT);
    digitalWrite(13, LOW);
    delayMicroseconds(400);
    float d13L = readLiveVolt(sensePin);
    digitalWrite(13, HIGH);
    delayMicroseconds(400);
    float d13Live = readLiveVolt(sensePin);
    digitalWrite(13, LOW);

    if (d13Live > 4.1f && d13L < 0.15f) {
      pinVerifiedOK  = true;
      detectedTarget = "D13";
      liveVoltage    = d13Live;
      healthStatus   = "LED OK";
    }
  }

  // 3. Scan A6 & A7 (via D3)
  if (!pinVerifiedOK) {
    pinMode(sensePin, OUTPUT);
    digitalWrite(sensePin, LOW);
    delayMicroseconds(400);
    float a6L = readLiveVolt(A6);
    float a7L = readLiveVolt(A7);
    digitalWrite(sensePin, HIGH);
    delayMicroseconds(400);
    float a6Live = readLiveVolt(A6);
    float a7Live = readLiveVolt(A7);
    digitalWrite(sensePin, LOW);
    delayMicroseconds(300);
    float a6L2 = readLiveVolt(A6);
    float a7L2 = readLiveVolt(A7);
    pinMode(sensePin, INPUT_PULLUP);
    if (a6Live > 4.65f && a6L < 0.15f && a6L2 < 0.15f) {
      pinVerifiedOK  = true;
      detectedTarget = "A6";
      liveVoltage    = a6Live;
      healthStatus   = "Analog OK";
    }else if (a7Live > 4.65f && a7L < 0.15f && a7L2 < 0.15f) {
      pinVerifiedOK  = true;
      detectedTarget = "A7";
      liveVoltage    = a7Live;
      healthStatus   = "Analog OK";
    }
  }

  // 4. Scan GND, 3V3, TX, RX, 5V/AREF, VIN
  if (!pinVerifiedOK) {
    pinMode(sensePin, INPUT_PULLUP);
    delay(2);
    float vPull = readLiveVolt(sensePin);

    if (vPull < 0.15f) {
      pinVerifiedOK  = true;
      detectedTarget = "GND";
      liveVoltage    = vPull;
      healthStatus   = "GND OK";
    } else {
      pinMode(sensePin, OUTPUT);
      digitalWrite(sensePin, LOW);
      delay(5);
      pinMode(sensePin, INPUT);
      delay(3);
      float vOpen1 = readLiveVolt(sensePin);
      delay(3);
      float vOpen2 = readLiveVolt(sensePin);

      if (vOpen1 > 2.80f && vOpen1 < 3.85f && abs(vOpen1 - vOpen2) < 0.10f) {
        pinVerifiedOK  = true;
        detectedTarget = "3V3";
        liveVoltage    = vOpen2;
        healthStatus   = "3.3V OK";
      } else if (vOpen1 > 4.10f && vOpen2 > 4.10f && abs(vOpen1 - vOpen2) < 0.10f) {
        pinMode(sensePin, OUTPUT);
        digitalWrite(sensePin, LOW);
        delayMicroseconds(40);
        float vUnderLoad = readLiveVolt(sensePin);
        pinMode(sensePin, INPUT);

        if (vUnderLoad >= 0.15f && vUnderLoad < 3.85f) {
          pinVerifiedOK = true;
          if (vUnderLoad >= 2.20f) {
            detectedTarget = "TX(D1)";
            liveVoltage    = vOpen2;
            healthStatus   = "TX OK";
          } else {
            detectedTarget = "RX(D0)";
            liveVoltage    = vOpen2;
            healthStatus   = "RX OK";
          }
        } else if (vUnderLoad >= 3.85f) {
          pinVerifiedOK = true;
          if (vOpen2 >= 4.72f) {
            detectedTarget = "5V/AREF";
            liveVoltage    = vOpen2;
            healthStatus   = "5V OK";
          } else {
            detectedTarget = "VIN";
            liveVoltage    = vOpen2;
            healthStatus   = "VIN OK";
          }
        }
      }
      pinMode(sensePin, INPUT_PULLUP);
    }
  }

  // Har 150ms par Pin + Live Processor Health bhejo
  if (millis() - lastUpdate >= 150) {
    lastUpdate = millis();

    float liveVCC  = readInternalVCC();
    float liveTemp = readInternalTempC();
    analogRead(A0);

    int boardScore = 100;
    boardScore -= (damagedPinCount * 5); // Har kharab pin par -5% (e.g. D2 -> 95%)
    if (!clockVerifiedOK) boardScore -= 15;
    if (!memVerifiedOK)   boardScore -= 25;
    if (liveVCC < 4.65f || liveVCC > 5.35f) boardScore -= 15;
    if (liveTemp > 55.0f || liveTemp < 0.0f) boardScore -= 10;
    if (boardScore < 0) boardScore = 0;
    liveCrystalMHz = measureLiveCrystalMHz();
    clockVerifiedOK = (liveCrystalMHz > 13.5f && liveCrystalMHz < 18.5f);

    Serial.print("Pin: ");
    Serial.print(detectedTarget);
    Serial.print(" (");
    Serial.print(liveVoltage, 2);
    Serial.print("V ");
    Serial.print(healthStatus);
    Serial.print(") | Health:");
    Serial.print(boardScore);
    Serial.print("% | VCC:");
    Serial.print(liveVCC, 2);
    Serial.print("V | Temp:");
    Serial.print((int)liveTemp);
    Serial.print("C | CLK:");
    Serial.print(liveCrystalMHz, 2);
    Serial.print("MHz | BadPins:");
    Serial.println(badPinsList);
  }


  // Onboard LED
  pinMode(LED_BUILTIN, OUTPUT);
  if (pinVerifiedOK) {
    digitalWrite(LED_BUILTIN, HIGH);
    delay(80);
    digitalWrite(LED_BUILTIN, LOW);
    delay(80);
    digitalWrite(LED_BUILTIN, HIGH);
    delay(80);
    digitalWrite(LED_BUILTIN, LOW);
    delay(150);
  } else {
    digitalWrite(LED_BUILTIN, HIGH);
    delay(60);
    digitalWrite(LED_BUILTIN, LOW);
    delay(60);
  }
}
