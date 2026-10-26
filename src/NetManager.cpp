#include "NetManager.h"
#include "EnergyStore.h"  // elapsedMs()
#include "dashboard_html.h"
#include <WiFi.h>
#include <math.h>
#include <sdkconfig.h>
#include <time.h>

// WebServer is synchronous: handleClient() returns only once a response has
// been handed to the TCP stack. While it fits in the socket's send buffer that
// is immediate, ACKed or not. Past it, WiFiClient::write() waits for ACKs, up
// to 10 x 1 s, and a phone walking out of range mid-page would freeze loop()
// (and the buttons) for that long. So every response must fit: the page by
// this check, the ~650-byte /api JSON by construction. Headers get 512 bytes.
static_assert(sizeof(DASHBOARD_HTML) + 512 <= CONFIG_LWIP_TCP_SND_BUF_DEFAULT,
              "dashboard page no longer fits the TCP send buffer - see comment above");

namespace {

// Just enough JSON writer for one flat-ish object. Commas are placed by
// looking at the last character, so callers never track "first field".
struct Json {
    String s = "{";

    void key(const char *k) {
        const char last = s[s.length() - 1];
        if (last != '{') s += ',';
        s += '"';
        s += k;
        s += "\":";
    }
    // JSON has no NaN. An unknown reading is null, never 0 — the same rule the
    // CSV follows with empty fields.
    void num(const char *k, double v, unsigned dec) {
        key(k);
        if (isnan(v)) s += "null";
        else          s += String(v, dec);
    }
    void u32(const char *k, uint32_t v)  { key(k); s += String(v); }
    void flag(const char *k, bool v)     { key(k); s += v ? "true" : "false"; }
    void null(const char *k)             { key(k); s += "null"; }
    void open(const char *k)             { key(k); s += '{'; }
    void close()                         { s += '}'; }
};

void putBill(Json &j, const Bill &b) {
    j.num("kwh", b.units, 4);
    j.num("energy", b.energy, 2);
    j.num("fixed", b.fixed, 2);
    j.num("surcharge", b.surcharge, 2);
    j.num("tax", b.tax, 2);
    j.num("total", b.total, 2);
}

}  // namespace

bool NetManager::begin() {
    // The credentials live in secrets.h; don't let the core also copy them into
    // NVS on every boot. That is the partition the energy total lives in, and
    // this project counts its erase cycles.
    WiFi.persistent(false);

    const bool wantSta = WIFI_STA_SSID[0] != '\0';
    WiFi.mode(wantSta ? WIFI_AP_STA : WIFI_AP);
    const bool apOk = WiFi.softAP(WIFI_AP_SSID, WIFI_AP_PASSWORD);
    snprintf(status_.apIp, sizeof status_.apIp, "%s", WiFi.softAPIP().toString().c_str());

    if (wantSta) {
        WiFi.begin(WIFI_STA_SSID, WIFI_STA_PASSWORD);  // returns at once; tick() watches
        status_.sta = StaState::CONNECTING;
        staSinceMs_ = millis();
    }

    // Also sets TZ, so a bill date stored on an earlier boot prints in IST
    // even when this boot never reaches the internet.
    configTzTime(TZ_INFO, NTP_SERVER1, NTP_SERVER2);

    server_.on("/", HTTP_GET, [this]() {
        server_.send_P(200, "text/html", DASHBOARD_HTML);
    });
    server_.on("/api", HTTP_GET, [this]() { handleApi(); });
    server_.onNotFound([this]() { server_.send(404, "text/plain", "not found"); });
    server_.begin();
    return apOk;
}

void NetManager::tick(uint32_t now_ms, const UiState &st) {
    // ponytail: reading a request can block ~1 s per line on a stalled client
    // (WebServer's fixed Stream timeout). Move this onto its own task on core 0,
    // with a mutex-guarded copy of UiState, if that is ever seen in practice.
    st_ = &st;
    server_.handleClient();
    st_ = nullptr;

    const bool up = WiFi.status() == WL_CONNECTED;
    switch (status_.sta) {
        case StaState::CONNECTING:
            if (up) {
                status_.sta = StaState::CONNECTED;
                snprintf(status_.staIp, sizeof status_.staIp, "%s",
                         WiFi.localIP().toString().c_str());
            } else if (elapsedMs(now_ms, staSinceMs_) >= STA_GIVEUP_MS) {
                // ponytail: gives up until reboot; retry on a timer if the
                // router is expected to come and go.
                WiFi.disconnect();
                WiFi.mode(WIFI_AP);
                status_.sta = StaState::GAVE_UP;
            }
            break;
        case StaState::CONNECTED:
            if (!up) {
                // The core reconnects on its own; give it the same grace period.
                status_.sta     = StaState::CONNECTING;
                status_.staIp[0] = '\0';
                staSinceMs_     = now_ms;
            }
            break;
        default:
            break;
    }

    const uint32_t t = (uint32_t)time(nullptr);
    status_.epoch    = t >= EPOCH_VALID_AFTER ? t : 0;
}

void NetManager::handleApi() {
    if (!st_) {
        server_.send(503, "text/plain", "not ready");
        return;
    }
    const UiState &st = *st_;
    const Reading &r  = *st.reading;
    const bool     ok = st.commsOk;

    Json j;
    j.s.reserve(700);
    j.u32("uptime_s", millis() / 1000);
    j.flag("comms", ok);
    j.u32("fails", st.failCount);
    j.num("v", ok ? r.voltage_V : NAN, 1);
    j.num("i", ok ? r.current_A : NAN, 3);
    j.num("p", ok ? r.power_W : NAN, 1);
    j.num("pf", ok ? r.powerFactor : NAN, 2);
    j.num("f", ok ? r.frequency_Hz : NAN, 2);

    j.open("kwh");
    j.num("ours", st.totalWh / 1000.0, 4);
    j.num("pzem", ok ? r.energy_kWh : NAN, 3);
    j.num("session", st.sessionWh / 1000.0, 4);
    j.num("cycle", st.cycleWh / 1000.0, 4);
    j.close();

    j.open("bill");
    putBill(j, st.cycleBill);
    j.close();

    if (st.hasLastBill) {
        j.open("last_bill");
        putBill(j, st.lastBill);
        if (st.lastBillEpoch) j.u32("epoch", st.lastBillEpoch);
        else                  j.null("epoch");
        j.close();
    } else {
        j.null("last_bill");
    }

    if (status_.epoch) j.u32("clock", status_.epoch);
    else               j.null("clock");
    j.close();

    server_.sendHeader("Cache-Control", "no-store");
    server_.send(200, "application/json", j.s);
}
