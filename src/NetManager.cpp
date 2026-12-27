#include "NetManager.h"
#include "EnergyStore.h"  // elapsedMs()
#include "RtcClock.h"
#include "StaLink.h"
#include <esp_sntp.h>
#include <sys/time.h>
#include "dashboard_html.h"
#include <qrcode.h>       // ESP-IDF's QR encoder, already in the Arduino core
#include <WiFi.h>
#include <math.h>
#include <sdkconfig.h>
#include <time.h>
#ifdef BLYNK_AUTH_TOKEN
#include <BlynkSimpleEsp32.h>
#endif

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
    // Unescaped: only for strings that cannot hold '"' or '\', like a UPI link
    // (validated VPA, everything else percent-encoded).
    void str(const char *k, const char *v) { key(k); s += '"'; s += v; s += '"'; }
    void open(const char *k)             { key(k); s += '{'; }
    void close()                         { s += '}'; }
};

#ifdef BLYNK_AUTH_TOKEN
// Datastreams on blynk.cloud: V0 voltage, V1 current, V2 power, V3 energy
// (kWh), V4 running bill (Rs), V5 power factor, V6 frequency. A failed read
// sends nothing for that value rather than a fake 0.
void pushBlynk(const UiState &st) {
    const Reading &r = *st.reading;
    if (st.commsOk) Blynk.virtualWrite(V2, r.power_W);
    Blynk.virtualWrite(V3, st.totalWh / 1000.0);
    Blynk.virtualWrite(V4, st.cycleBill.total);
#if BLYNK_LIVE
    if (st.commsOk) {
        Blynk.virtualWrite(V0, r.voltage_V);
        Blynk.virtualWrite(V1, r.current_A);
        Blynk.virtualWrite(V5, r.powerFactor);
        Blynk.virtualWrite(V6, r.frequency_Hz);
    }
#endif
}
#endif

// esp_qrcode_generate() reports through a bare callback with no user pointer,
// so the text it builds goes here. Only set inside handleQr().
String *qrOut = nullptr;

void qrToText(esp_qrcode_handle_t qr) {
    const int n = esp_qrcode_get_size(qr);
    qrOut->reserve(n * (n + 1));
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) *qrOut += esp_qrcode_get_module(qr, x, y) ? '1' : '0';
        *qrOut += '\n';
    }
}

// Set from the SNTP task; tick() copies the fresh time into the RTC.
volatile bool ntpSynced = false;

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

    status_.rtcOk = rtcBegin(PIN_RTC_SDA, PIN_RTC_SCL);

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
    sntp_set_time_sync_notification_cb([](struct timeval *) { ntpSynced = true; });
    configTzTime(TZ_INFO, NTP_SERVER1, NTP_SERVER2);

    // The RTC sets the clock now; NTP corrects it whenever the internet is up.
    if (status_.rtcOk) {
        const timeval tv{(time_t)rtcRead(), 0};
        if ((uint32_t)tv.tv_sec >= EPOCH_VALID_AFTER) {
            settimeofday(&tv, nullptr);
            status_.epoch = tv.tv_sec;  // so the boot log and anything before tick() see it
        }
    }

    server_.on("/", HTTP_GET, [this]() {
        server_.send_P(200, "text/html", DASHBOARD_HTML);
    });
    server_.on("/api", HTTP_GET, [this]() { handleApi(); });
    server_.on("/qr", HTTP_GET, [this]() { handleQr(); });
    server_.onNotFound([this]() { server_.send(404, "text/plain", "not found"); });
    server_.begin();
#ifdef BLYNK_AUTH_TOKEN
    Blynk.config(BLYNK_AUTH_TOKEN);  // connects later, from tick(), once online
#endif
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
    switch (staNext(status_.sta, up, elapsedMs(now_ms, staSinceMs_))) {
        case StaAction::CONNECTED:
            status_.sta = StaState::CONNECTED;
            snprintf(status_.staIp, sizeof status_.staIp, "%s",
                     WiFi.localIP().toString().c_str());
            WiFi.setAutoReconnect(true);  // the core handles short dropouts
            Serial.println(F("# router connected"));
            break;
        case StaAction::LOST:
            // The core reconnects on its own; give it the same grace period.
            status_.sta      = StaState::CONNECTING;
            status_.staIp[0] = '\0';
            staSinceMs_      = now_ms;
            Serial.println(F("# router lost"));
            break;
        case StaAction::STOP:
            // Auto-reconnect off first, or the core goes on scanning back to
            // back. The mode stays AP+STA: an idle station does not disturb the
            // hotspot, and switching modes at every retry might.
            WiFi.setAutoReconnect(false);
            WiFi.disconnect();
            status_.sta = StaState::WAITING;
            Serial.println(F("# router not found - will retry"));
            break;
        case StaAction::RETRY:
            // Returns at once. With auto-reconnect off a missing router costs
            // one scan, not STA_GIVEUP_MS of them, so a phone on the hotspot
            // has the best chance of staying connected.
            WiFi.begin(WIFI_STA_SSID, WIFI_STA_PASSWORD);
            status_.sta = StaState::CONNECTING;
            staSinceMs_ = now_ms;
            Serial.println(F("# router: trying again"));
            break;
        case StaAction::NONE:
            break;
    }

    const uint32_t t = (uint32_t)time(nullptr);
    status_.epoch    = t >= EPOCH_VALID_AFTER ? t : 0;

    if (ntpSynced && status_.rtcOk && status_.epoch) {
        ntpSynced = false;
        rtcWrite(status_.epoch);
    }

#ifdef BLYNK_AUTH_TOKEN
    if (status_.sta == StaState::CONNECTED) {
        // ponytail: while the cloud is unreachable, Blynk.run() retries its
        // TCP connect inline and can stall loop() ~3 s per try. Move Blynk to
        // its own task on core 0 if that freezes the buttons in practice.
        Blynk.run();
        if (Blynk.connected() && (blynkLastMs_ == 0 || elapsedMs(now_ms, blynkLastMs_) >= BLYNK_PUSH_MS)) {
            blynkLastMs_ = now_ms | 1;  // never 0, so "0" keeps meaning "push now"
            pushBlynk(st);
        }
        if (Blynk.connected() != blynkUp_) {
            blynkUp_ = !blynkUp_;
            Serial.println(blynkUp_ ? F("# Blynk connected") : F("# Blynk disconnected"));
        }
    }
#endif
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
        char uri[200];
        if (billUpiUri(uri, sizeof uri, UPI_VPA, UPI_PAYEE_NAME, st.lastBill.total, st.lastBillEpoch))
            j.str("upi", uri);
        else
            j.null("upi");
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

// The last bill's payment QR as rows of '0'/'1', one row per line: the same
// link, version cap and error correction as the TFT's Pay page, so both show
// the same code. Worst case (version 10) is 57 x 58 = 3.3 KB, inside the TCP
// send buffer like every other response here.
void NetManager::handleQr() {
    String out;
    char   uri[200];
    if (st_ && st_->hasLastBill &&
        billUpiUri(uri, sizeof uri, UPI_VPA, UPI_PAYEE_NAME, st_->lastBill.total, st_->lastBillEpoch)) {
        esp_qrcode_config_t cfg = {};
        cfg.display_func       = qrToText;
        cfg.max_qrcode_version = 10;
        cfg.qrcode_ecc_level   = ESP_QRCODE_ECC_LOW;
        qrOut = &out;
        esp_qrcode_generate(&cfg, uri);
        qrOut = nullptr;
    }
    if (out.length() == 0) {
        server_.send(404, "text/plain", "no bill to pay");
        return;
    }
    server_.sendHeader("Cache-Control", "no-store");
    server_.send(200, "text/plain", out);
}
