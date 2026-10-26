#pragma once
// =============================================================================
//  Copy this file to secrets.h (same folder) and fill it in. secrets.h is
//  gitignored, so real passwords never reach the repo. Until it exists, this
//  example is what gets built, and the meter says so on Serial at boot.
// =============================================================================
#define SECRETS_ARE_EXAMPLE 1

// The meter's own hotspot. Always on, so the dashboard works anywhere, with or
// without a router. WPA2 needs 8 to 63 characters.
#define WIFI_AP_SSID      "SmartMeter"
#define WIFI_AP_PASSWORD  "smartmeter"

// A router or phone hotspot to join as well. Leave the SSID empty to skip it.
// One with internet access is what sets the clock, and so the bill dates.
#define WIFI_STA_SSID     ""
#define WIFI_STA_PASSWORD ""

// Who the bill QR pays, e.g. "yourname@okaxis". Empty disables the QR.
#define UPI_VPA           ""
#define UPI_PAYEE_NAME    ""