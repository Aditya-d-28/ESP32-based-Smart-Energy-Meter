#include "RtcClock.h"
#include <Arduino.h>
#include <Wire.h>

namespace {
constexpr uint8_t ADDR       = 0x68;
constexpr uint8_t REG_TIME   = 0x00;
constexpr uint8_t REG_STATUS = 0x0F;
constexpr uint8_t OSF        = 0x80;   // oscillator stopped: the time is junk

bool readRegs(uint8_t reg, uint8_t *buf, uint8_t n) {
    Wire.beginTransmission(ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(ADDR, n) != n) return false;
    for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
    return true;
}
}  // namespace

bool rtcBegin(int sda, int scl) {
    Wire.begin(sda, scl);
    Wire.beginTransmission(ADDR);
    return Wire.endTransmission() == 0;
}

uint32_t rtcRead() {
    uint8_t status;
    uint8_t r[7];
    if (!readRegs(REG_STATUS, &status, 1) || (status & OSF)) return 0;
    if (!readRegs(REG_TIME, r, sizeof r)) return 0;
    return regsToEpoch(r);
}

void rtcWrite(uint32_t epoch) {
    uint8_t r[7];
    epochToRegs(epoch, r);
    Wire.beginTransmission(ADDR);
    Wire.write(REG_TIME);
    Wire.write(r, sizeof r);
    if (Wire.endTransmission() != 0) return;

    // Clear OSF only once a good time is in, so a failed write never makes
    // stale registers look valid.
    uint8_t status;
    if (!readRegs(REG_STATUS, &status, 1)) return;
    Wire.beginTransmission(ADDR);
    Wire.write(REG_STATUS);
    Wire.write((uint8_t)(status & ~OSF));
    Wire.endTransmission();
}
