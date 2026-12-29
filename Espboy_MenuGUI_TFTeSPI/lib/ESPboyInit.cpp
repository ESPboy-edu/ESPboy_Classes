/*
ESPboy_Init class (v2 based on ESPboyMCP, fast single-byte GPIOA polling)
for www.ESPboy.com project by RomanS
https://hackaday.io/project/164830-espboy-games-iot-stem-for-education-fun
v1.1
*/

#ifndef ESPboy_Init_cpp
#define ESPboy_Init_cpp

#include "ESPboyInit.h"

ESPboyInit::ESPboyInit() {}

void ESPboyInit::begin(const char *appName) {
  WiFi.mode(WIFI_OFF);

  // MCP23017 + MCP4725 init (starts at 400kHz I2C for safe DAC initialization)
  mcp.begin();
  delay(50);
  for (uint8_t i = 0; i < 8; i++) {
    mcp.pinMode(i, INPUT);
    mcp.pullUp(i, HIGH);
  }

  mcp.writeDAC(0, false);

  myLED.begin(&this->mcp);
  myLED.setRGB(0, 0, 0);

  pinMode(SOUNDPIN, OUTPUT);

  mcp.pinMode(CSTFTPIN, OUTPUT);
  mcp.digitalWrite(CSTFTPIN, LOW);
  tft.begin();
  tft.setSwapBytes(true);
  delay(50);
  tft.fillScreen(TFT_BLACK);

  tft.drawXBitmap(30, 24, ESPboyLogo, 68, 64, TFT_YELLOW);
  tft.setTextSize(1);
  tft.setTextColor(TFT_YELLOW);
  tft.drawString(appName, (128 - (strlen(appName) * 6)) / 2, 102);

  for (uint16_t bcklt = 300; bcklt < 2500; bcklt += 45) {
    mcp.writeDAC(bcklt, false);
    delay(10);
  }

  delay(600);

  mcp.writeDAC(4095, true);
  tft.fillScreen(TFT_BLACK);
  Wire.setClock(400000L);
}

void ESPboyInit::playTone(uint16_t frq, uint16_t dur) { tone(SOUNDPIN, frq, dur); }
void ESPboyInit::playTone(uint16_t frq) { tone(SOUNDPIN, frq); }
void ESPboyInit::noPlayTone() { noTone(SOUNDPIN); }

uint8_t ESPboyInit::getKeys() {
  return (uint8_t)(~mcp.readGPIOA());
}

#endif
