/*
ESPboy LED class (v2 for ESPboyMCP, integer-only IRAM WS2812 timing)
for www.ESPboy.com project by RomanS
*/

#ifndef ESPboy_LED_cpp
#define ESPboy_LED_cpp

#include "ESPboyLED.h"

void ESPboyLED::begin(ESPboyMCP *mcpGUI) {
  mcp = mcpGUI;
  pinMode(LEDPIN, OUTPUT);
  mcp->pinMode(LEDLOCK, OUTPUT);
  LEDflagOnOff = 1;
  LEDr = 0;
  LEDg = 0;
  LEDb = 0;
  delay(50);
  ledset(0, 0, 0);
}

void ESPboyLED::off() {
  LEDflagOnOff = 0;
  ledset(0, 0, 0);
}

void ESPboyLED::on() {
  LEDflagOnOff = 1;
  ledset(LEDr, LEDg, LEDb);
}

uint8_t ESPboyLED::getState() { return LEDflagOnOff; }

void ESPboyLED::setRGB(uint8_t red, uint8_t green, uint8_t blue) {
  LEDr = red;
  LEDg = green;
  LEDb = blue;
  if (LEDflagOnOff) ledset(LEDr, LEDg, LEDb);
}

void ESPboyLED::setR(uint8_t red) {
  LEDr = red;
  if (LEDflagOnOff) ledset(LEDr, LEDg, LEDb);
}

void ESPboyLED::setG(uint8_t green) {
  LEDg = green;
  if (LEDflagOnOff) ledset(LEDr, LEDg, LEDb);
}

void ESPboyLED::setB(uint8_t blue) {
  LEDb = blue;
  if (LEDflagOnOff) ledset(LEDr, LEDg, LEDb);
}

uint32_t ESPboyLED::getRGB() {
  return (((uint32_t)LEDb << 16) + ((uint32_t)LEDg << 8) + ((uint32_t)LEDr));
}

uint8_t ESPboyLED::getR() { return LEDr; }
uint8_t ESPboyLED::getG() { return LEDg; }
uint8_t ESPboyLED::getB() { return LEDb; }

// Pure integer cycle counts (avoids soft-float double calls inside ICACHE_RAM_ATTR!)
#define WS_T0H  (26U * (F_CPU / 80000000UL))
#define WS_T1H  (WS_T0H * 2U)
#define WS_TTOT ((WS_T0H * 25U) / 8U)

void ICACHE_RAM_ATTR ESPboyLED::ledset(uint8_t rled, uint8_t gled, uint8_t bled) {
  static uint8_t rstore = 0xFF, gstore = 0xFF, bstore = 0xFF;
  static const uint32_t pinMask = (1UL << LEDPIN);

  if (rled == rstore && gled == gstore && bled == bstore) return;

  rstore = rled;
  gstore = gled;
  bstore = bled;

  GPIO_REG_WRITE(GPIO_OUT_W1TC_ADDRESS, pinMask);
  mcp->digitalWrite(LEDLOCK, HIGH);

  uint32_t pixel = ((uint32_t)gled << 16) | ((uint32_t)rled << 8) | (uint32_t)bled;
  uint32_t mask = 0x800000UL;
  uint32_t c, startTime = ESP.getCycleCount() - WS_TTOT;

  os_intr_lock();
  for (uint32_t i = 0; i < 24U; i++) {
    uint32_t t = (pixel & mask) ? WS_T1H : WS_T0H;
    while (((c = ESP.getCycleCount()) - startTime) < WS_TTOT);
    GPIO_REG_WRITE(GPIO_OUT_W1TS_ADDRESS, pinMask);
    startTime = c;
    while (((c = ESP.getCycleCount()) - startTime) < t);
    GPIO_REG_WRITE(GPIO_OUT_W1TC_ADDRESS, pinMask);
    mask >>= 1;
  }
  while ((ESP.getCycleCount() - startTime) < WS_TTOT);
  os_intr_unlock();

  GPIO_REG_WRITE(GPIO_OUT_W1TS_ADDRESS, pinMask);
  mcp->digitalWrite(LEDLOCK, LOW);
}

#endif
