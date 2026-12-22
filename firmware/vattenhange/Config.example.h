#pragma once

constexpr char wifiName[] = "YOUR_2_4_GHZ_WIFI";
constexpr char wifiPassword[] = "YOUR_WIFI_PASSWORD";
constexpr char ingestUrl[] = "https://YOUR_PROJECT.vercel.app/api/water";
constexpr char deviceToken[] = "YOUR_DEVICE_TOKEN";
constexpr char rootCertificate[] = R"PEM(
-----BEGIN CERTIFICATE-----
REPLACE_WITH_YOUR_ROOT_CERTIFICATE_PEM
-----END CERTIFICATE-----
)PEM";

constexpr unsigned retrySeconds = 30 * 60;
