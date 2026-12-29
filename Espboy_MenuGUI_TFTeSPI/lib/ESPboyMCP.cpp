/*
ESPboyMCP class (optimized with shadow registers & fast 1-byte GPIOA read)
for www.ESPboy.com project by RomanS
https://hackaday.io/project/164830-espboy-games-iot-stem-for-education-fun
v1.1
*/

#ifndef ESPboy_MCP_cpp
#define ESPboy_MCP_cpp

#include "ESPboyMCP.h"

void ESPboyMCP::begin() {
  Wire.begin();
  Wire.setClock(400000L);

  _iodirA = 0xFF;
  _iodirB = 0xFF;
  _gppuA  = 0x00;
  _gppuB  = 0x00;
  _olatA  = 0x00;
  _olatB  = 0x00;

  // Ensure standard IOCON (BANK=0, SEQOP=0) across warm resets (OTA2 compatible)
  writeRegister(MCP23017address, 0x0A, 0x00);
  writeRegister(MCP23017address, 0x00, _iodirA);
  writeRegister(MCP23017address, 0x01, _iodirB);
  writeRegister(MCP23017address, 0x0C, _gppuA);
  writeRegister(MCP23017address, 0x0D, _gppuB);

  Wire.beginTransmission((uint8_t)MCP4725address);
  detectedDAC = (Wire.endTransmission() == 0);
}

bool ESPboyMCP::readyDAC() {
  yield();
  if (Wire.requestFrom((uint8_t)MCP4725address, (uint8_t)1) == 1) {
    return ((Wire.read() & 0x80U) != 0);
  }
  return true;
}

int8_t ESPboyMCP::writeDAC(uint16_t value, const bool eeprom) {
  if (!detectedDAC) return 0;
  if (eeprom && !readyDAC()) return -1;
  if (value > 4095U) value = 4095U;
  writeRegisterMode(MCP4725address, value, eeprom ? 0x60U : 0x40U);
  return 1;
}

uint8_t ESPboyMCP::writeRegisterMode(const uint8_t address, uint16_t value, uint8_t reg) {
  uint8_t h = (uint8_t)(value >> 4);
  uint8_t l = (uint8_t)((value & 0x0FU) << 4);
  Wire.beginTransmission(address);
  Wire.write(reg);
  Wire.write(h);
  Wire.write(l);
  return Wire.endTransmission();
}

uint8_t ESPboyMCP::readRegister(const uint8_t address, uint8_t addr) {
  Wire.beginTransmission(address);
  Wire.write(addr);
  Wire.endTransmission();
  if (Wire.requestFrom(address, (uint8_t)1) == 1) {
    return Wire.read();
  }
  return 0xFF;
}

void ESPboyMCP::writeRegister(const uint8_t address, uint8_t regAddr, uint8_t regValue) {
  Wire.beginTransmission(address);
  Wire.write(regAddr);
  Wire.write(regValue);
  Wire.endTransmission();
}

void ESPboyMCP::updateRegisterBit(const uint8_t address, uint8_t pin, uint8_t pValue, uint8_t portAaddr, uint8_t portBaddr) {
  uint8_t regAddr = (pin < 8U) ? portAaddr : portBaddr;
  uint8_t bit = pin & 7U;
  uint8_t regValue = readRegister(address, regAddr);
  bitWrite(regValue, bit, pValue);
  writeRegister(address, regAddr, regValue);
}

void ESPboyMCP::pinMode(uint8_t p, uint8_t d) {
  uint8_t bit = p & 7U;
  uint8_t isInput = (d == INPUT) ? 1U : 0U;
  if (p < 8U) {
    uint8_t next = _iodirA;
    bitWrite(next, bit, isInput);
    if (next != _iodirA) {
      _iodirA = next;
      writeRegister(MCP23017address, 0x00, _iodirA);
    }
  } else {
    uint8_t next = _iodirB;
    bitWrite(next, bit, isInput);
    if (next != _iodirB) {
      _iodirB = next;
      writeRegister(MCP23017address, 0x01, _iodirB);
    }
  }
}

void ESPboyMCP::pullUp(uint8_t p, uint8_t d) {
  uint8_t bit = p & 7U;
  uint8_t val = d ? 1U : 0U;
  if (p < 8U) {
    uint8_t next = _gppuA;
    bitWrite(next, bit, val);
    if (next != _gppuA) {
      _gppuA = next;
      writeRegister(MCP23017address, 0x0C, _gppuA);
    }
  } else {
    uint8_t next = _gppuB;
    bitWrite(next, bit, val);
    if (next != _gppuB) {
      _gppuB = next;
      writeRegister(MCP23017address, 0x0D, _gppuB);
    }
  }
}

void ESPboyMCP::digitalWrite(uint8_t pin, uint8_t d) {
  uint8_t bit = pin & 7U;
  uint8_t val = d ? 1U : 0U;
  if (pin < 8U) {
    bitWrite(_olatA, bit, val);
    writeRegister(MCP23017address, 0x12, _olatA);
  } else {
    bitWrite(_olatB, bit, val);
    writeRegister(MCP23017address, 0x13, _olatB);
  }
}

// Fast 1-byte keypad read (Port A only) single-byte Port A
uint8_t ESPboyMCP::readGPIOA() {
  Wire.beginTransmission((uint8_t)MCP23017address);
  Wire.write((uint8_t)0x12);
  if (Wire.endTransmission() != 0) {
    return 0xFF;
  }
  if (Wire.requestFrom((uint8_t)MCP23017address, (uint8_t)1) == 1) {
    return Wire.read();
  }
  return 0xFF;
}

uint16_t ESPboyMCP::readGPIOAB() {
  Wire.beginTransmission((uint8_t)MCP23017address);
  Wire.write((uint8_t)0x12);
  if (Wire.endTransmission() != 0) {
    return 0xFFFF;
  }
  if (Wire.requestFrom((uint8_t)MCP23017address, (uint8_t)2) == 2) {
    uint8_t a = Wire.read();
    uint16_t ba = Wire.read();
    return (uint16_t)((ba << 8) | a);
  }
  return 0xFFFF;
}

#endif
