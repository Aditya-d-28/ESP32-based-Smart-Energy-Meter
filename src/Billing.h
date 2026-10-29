#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

// =============================================================================
//  Billing — turns kWh into rupees, and a bill into a UPI payment link.
//
//  Pure maths, no Arduino types: test/test_logic.cpp checks every number here
//  on the host against a hand-computed bill.
// =============================================================================

struct TariffSlab {
    double uptoKWh;   // upper edge of this band; INFINITY for the last one
    double perKWh;    // Rs per kWh within the band
};

struct Tariff {
    const TariffSlab *slabs;
    size_t            slabCount;
    double            fixedPerKW;       // Rs per kW of sanctioned load, per bill
    double            surchargePerKWh;  // flat per-unit add-ons, Rs
    double            taxRate;          // fraction, levied on everything above
};

// -----------------------------------------------------------------------------
//  BESCOM LT-1 Domestic, FY2026-27 (1 Apr 2026 - 31 Mar 2027)
//
//  Energy and fixed charges: KERC Tariff Order 2025 (All ESCOMs), Annexure 9,
//  Tariff Schedule LT-1, p.534. That order merged domestic into LT-1 (it was
//  LT-2(a)) and collapsed the old slabs into one band.
//  Surcharges, both per unit on top of the energy charge:
//    0.35  pension & gratuity surcharge for FY2026-27 (KERC order 18-03-2025)
//    0.56  BESCOM FY25 true-up, May 2026 - Apr 2027 (KERC APR order 17-04-2026)
//  Tax: 9% Karnataka electricity tax on the charges payable (GoK Notification
//  No. 24, 19-07-2018), so it is taken on energy + fixed + surcharges.
//
//  Not modelled: the monthly fuel adjustment charge (it changes every month),
//  the Gruha Jyothi subsidy (depends on the household), arrears and interest.
//
//  When the tariff changes, add a new table and point TARIFF at it.
// -----------------------------------------------------------------------------
static const TariffSlab BESCOM_LT1_SLABS[] = {
    {INFINITY, 5.80},
};
static const Tariff BESCOM_LT1_FY2627 = {
    BESCOM_LT1_SLABS, sizeof BESCOM_LT1_SLABS / sizeof BESCOM_LT1_SLABS[0],
    150.0,         // Rs/kW/month
    0.35 + 0.56,   // P&G + true-up
    0.09,
};
static const Tariff &TARIFF = BESCOM_LT1_FY2627;

struct Bill {
    double units     = 0.0;   // kWh
    double energy    = 0.0;   // every amount below is Rs, rounded to the paisa
    double fixed     = 0.0;
    double surcharge = 0.0;
    double tax       = 0.0;
    double total     = 0.0;
};

static inline double roundPaise(double rupees) { return round(rupees * 100.0) / 100.0; }

// One bill for `kWh` consumed. Each line is rounded to the paisa before the
// total is taken, so the lines printed on the bill add up to its total.
static inline Bill computeBill(const Tariff &t, double kWh, double sanctionedKW) {
    // `!(x > 0)` so NaN also lands here: bill it as nothing consumed.
    if (!(kWh > 0.0)) kWh = 0.0;

    // Telescopic: each band is charged at its own rate.
    double energy = 0.0, from = 0.0;
    for (size_t i = 0; i < t.slabCount && kWh > from; i++) {
        const double to = kWh < t.slabs[i].uptoKWh ? kWh : t.slabs[i].uptoKWh;
        energy += (to - from) * t.slabs[i].perKWh;
        from = t.slabs[i].uptoKWh;
    }

    Bill b;
    b.units     = kWh;
    b.energy    = roundPaise(energy);
    b.fixed     = roundPaise(t.fixedPerKW * sanctionedKW);
    b.surcharge = roundPaise(kWh * t.surchargePerKWh);
    b.tax       = roundPaise((b.energy + b.fixed + b.surcharge) * t.taxRate);
    b.total     = roundPaise(b.energy + b.fixed + b.surcharge + b.tax);
    return b;
}

// -----------------------------------------------------------------------------
//  UPI deep link (NPCI "upi://pay"), the string a payment QR code carries.
// -----------------------------------------------------------------------------
namespace upi_detail {

struct Out {
    char  *p;
    size_t left;   // bytes remaining, including the terminator
    bool   ok;
};

inline void put(Out &o, char c) {
    if (o.left > 1) { *o.p++ = c; o.left--; }
    else            { o.ok = false; }
}

inline void raw(Out &o, const char *s) { while (*s) put(o, *s++); }

// Percent-encode everything but RFC 3986 unreserved characters, so a payee
// name like "R&D" cannot end its parameter early and inject another.
inline void enc(Out &o, const char *s) {
    static const char HEX_DIGITS[] = "0123456789ABCDEF";  // Arduino owns `HEX`
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        const bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                          c == '_' || c == '~';
        if (keep) { put(o, (char)c); continue; }
        put(o, '%');
        put(o, HEX_DIGITS[c >> 4]);
        put(o, HEX_DIGITS[c & 0x0F]);
    }
}

// A VPA is written unencoded (apps expect a literal '@'), so it must not
// contain anything that could break out of its parameter.
inline bool validVpa(const char *v) {
    bool at = false;
    if (!*v) return false;
    for (; *v; v++) {
        const char c = *v;
        if (c == '@') { at = true; continue; }
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        if (!ok) return false;
    }
    return at;
}

}  // namespace upi_detail

// Writes upi://pay?pa=..&pn=..&am=..&cu=INR&tn=.. into `buf`. Returns false,
// leaving nothing usable, if the VPA is missing or malformed or the link does
// not fit: a truncated link could carry the wrong amount.
static inline bool buildUpiUri(char *buf, size_t n, const char *vpa, const char *name,
                               double amount, const char *note) {
    if (n == 0) return false;
    buf[0] = '\0';
    if (!upi_detail::validVpa(vpa) || !(amount >= 0.0)) return false;

    char am[24];
    snprintf(am, sizeof am, "%.2f", amount);

    upi_detail::Out o = {buf, n, true};
    upi_detail::raw(o, "upi://pay?pa=");
    upi_detail::raw(o, vpa);
    upi_detail::raw(o, "&pn=");
    upi_detail::enc(o, name);
    upi_detail::raw(o, "&am=");
    upi_detail::raw(o, am);
    upi_detail::raw(o, "&cu=INR&tn=");
    upi_detail::enc(o, note);
    *o.p = '\0';
    if (!o.ok) buf[0] = '\0';
    return o.ok;
}

// The link a closed bill's QR carries, on the TFT and the dashboard alike. The
// note is the bill's local (IST) date, or just "Bill" if it closed before the
// clock was set. Kept short: every byte past ~106 pushes the QR up a version.
static inline bool billUpiUri(char *buf, size_t n, const char *vpa, const char *name,
                              double amount, uint32_t epoch) {
    char note[24] = "Bill";
    if (epoch) {
        const time_t t = (time_t)epoch;
        strftime(note + 4, sizeof note - 4, " %d-%m-%Y", localtime(&t));
    }
    return buildUpiUri(buf, n, vpa, name, amount, note);
}
