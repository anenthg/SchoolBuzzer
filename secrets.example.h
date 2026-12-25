// Copy this file to secrets.h and fill in your own values.
// secrets.h is gitignored; never commit it.
#pragma once

// WiFi (2.4 GHz; the ESP32 does not support 5 GHz)
static const char* WIFI_SSID = "your-wifi-name";
static const char* WIFI_PASS = "your-wifi-password";

// Btrack Parent account (your own; see README)
static const char* MOBILE = "9999999999";  // registered mobile number
static const char* PASSWORD = "your-btrack-password";  // server-issued login password
static const char* VERIF_PASS = "9999999999";  // the value you type in the app
static const char* PARENT_ID = "000000";
static const char* STUDENT_ID = "000000";
static const char* BUS_ID = "000000";
static const char* PROJECT_ID = "0";  // identifies your school/operator
static const char* IMEI_NO = "esp32schoolbuzzer";  // any stable string

// Your bus stop (decimal degrees)
static const double HOME_LAT = 0.0;
static const double HOME_LON = 0.0;

// HERE Routing API key (https://platform.here.com); unused if USE_ROAD_DISTANCE is false
static const char* HERE_API_KEY = "your-here-api-key";
