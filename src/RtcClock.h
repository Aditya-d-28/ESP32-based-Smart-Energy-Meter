#pragma once
#include <stdint.h>

// =============================================================================
//  DS3231 real-time clock. Keeps the wall clock across power cuts and days
//  without internet, so bill dates stay right. NTP stays the master: the RTC
//  sets the clock at boot, and every NTP sync writes the correct time back.
//
//  The RTC holds UTC. IST is applied by TZ_INFO when a date is printed, the
//  same as for NTP time.
// =============================================================================

// Kept outside the ARDUINO guard on purpose: test/test_logic.cpp checks these.
// Days since 1970-01-01 for a civil date, and back (H. Hinnant's algorithms).
inline int32_t daysFromCivil(int32_t y, uint32_t m, uint32_t d) {
    y -= m <= 2;
    const int32_t  era = y / 400;                      // y >= 0 here: years 2000-2099
    const uint32_t yoe = (uint32_t)(y - era * 400);
    const uint32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

inline uint8_t toBcd(uint8_t v)   { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
inline uint8_t fromBcd(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }

// DS3231 registers 0x00-0x06 (sec, min, hour, weekday, date, month, year) to
// Unix seconds. 24-hour mode only, which is what rtcToRegs() writes.
inline uint32_t regsToEpoch(const uint8_t r[7]) {
    const uint32_t days = (uint32_t)daysFromCivil(2000 + fromBcd(r[6]),
                                                  fromBcd(r[5] & 0x1F),
                                                  fromBcd(r[4] & 0x3F));
    return days * 86400UL + fromBcd(r[2] & 0x3F) * 3600UL +
           fromBcd(r[1] & 0x7F) * 60UL + fromBcd(r[0] & 0x7F);
}

inline void epochToRegs(uint32_t t, uint8_t r[7]) {
    const uint32_t days = t / 86400UL;
    const uint32_t secs = t % 86400UL;
    const uint32_t z    = days + 719468;
    const uint32_t era  = z / 146097;
    const uint32_t doe  = z - era * 146097;
    const uint32_t yoe  = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const uint32_t doy  = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp   = (5 * doy + 2) / 153;
    const uint32_t d    = doy - (153 * mp + 2) / 5 + 1;
    const uint32_t m    = mp < 10 ? mp + 3 : mp - 9;
    const uint32_t y    = yoe + era * 400 + (m <= 2);

    r[0] = toBcd(secs % 60);
    r[1] = toBcd(secs / 60 % 60);
    r[2] = toBcd(secs / 3600);                   // bit 6 clear = 24-hour mode
    r[3] = (uint8_t)((days + 4) % 7 + 1);        // 1970-01-01 was a Thursday; 1 = Sunday
    r[4] = toBcd(d);
    r[5] = toBcd(m);
    r[6] = toBcd(y % 100);
}

#ifdef ARDUINO
// False if no DS3231 answers on the bus.
bool rtcBegin(int sda, int scl);

// Unix seconds, or 0 if the RTC is missing or lost its time (battery flat or
// never set).
uint32_t rtcRead();

void rtcWrite(uint32_t epoch);
#endif  // ARDUINO
