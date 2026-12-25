/* ============================================================================
 * SchoolBuzzer — show the school bus proximity on a MAX7219 32x8 LED matrix
 * Target: ESP32  |  Display: 4x MAX7219 (FC16) driven by MD_Parola
 *
 * Reverse-engineered from the "Btrack Parent" app (com.uffizio.btrackparent).
 * Backend: https://smartbus.uffizio.com/mobileservice  (HTTPS)
 *
 * Flow every loop:
 *   1. Ensure a valid JWT access token (login via doSchoolParentLogin).
 *      Access tokens live 30 min -> we re-login every 25 min (or on HTTP 401).
 *   2. POST getBusLiveTrackingData with "Authorization: Bearer <token>".
 *   3. Parse latitude/longitude -> haversine distance from your stop.
 *   4. Render distance / status on the 32x8 matrix.
 *
 * Libraries (install via Arduino Library Manager):
 *   - ArduinoJson (v7)        - MD_Parola + MD_MAX72XX
 *   - ESP32-A2DP (https://github.com/pschatzmann/ESP32-A2DP)
 * ==========================================================================*/

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <MD_Parola.h>
#include <MD_MAX72xx.h>
#include <SPI.h>
#include <time.h>
#include <math.h>
#include "secrets.h"               // your credentials (gitignored)
#include "BluetoothA2DPSource.h"   // streams a chime to a Bluetooth speaker

// ============================ USER CONFIG ==================================
// WiFi, Btrack account, stop coordinates and HERE key live in secrets.h
// (copy secrets.example.h to secrets.h).

// --- Behaviour ---
static const unsigned long POLL_MS      = 10000UL;             // poll every 10 s (matches the app)
static const unsigned long TOKEN_TTL_MS = 25UL * 60UL * 1000UL;// re-login every 25 min
static const double ARRIVED_KM  = 0.20;   // <= this -> "HERE" / flashing
static const long   STALE_SECS  = 600;    // fix older than this -> shown as stale

// --- Audio alert via a dedicated Bluetooth speaker (original ESP32 only) ---
static const char*  SPEAKER_BT_NAME = "T160"; // <-- your speaker's BT pairing name
static const bool   ALERT_ENABLE    = false;  // TEMP: off while debugging the display
static const double ALERT_KM        = 1.0;   // chime when the bus FIRST comes within this

// --- Drivable distance via HERE Routing API v8 (free Base plan: 250k routes/month) ---
// Get a free REST API key at https://platform.here.com
//   (sign in -> Access Manager -> Apps -> create an app -> create an API key)
static const bool   USE_ROAD_DISTANCE = true;
// The key itself goes in secrets.h as HERE_API_KEY.
static const double ROUTE_MIN_MOVE_M  = 150.0;   // recompute route only after bus moves this far
static const unsigned long ROUTE_MIN_INTERVAL_MS = 20000UL;  // min gap between routing calls

// --- MAX7219 wiring (VSPI): DIN->GPIO23, CLK->GPIO18, CS->GPIO5 ---
#define HARDWARE_TYPE MD_MAX72XX::FC16_HW
#define MAX_DEVICES   4
#define CS_PIN        5
// ===========================================================================

static const char* HOST     = "smartbus.uffizio.com";
static const String COMMON_Q =
  String("UserId=") + PARENT_ID + "&ProjectId=" + PROJECT_ID +
  "&PackageName=com.uffizio.btrackparent"
  "&devicetype=android&VersionInfo=2.80.0&AppType=SBparent";

MD_Parola disp = MD_Parola(HARDWARE_TYPE, CS_PIN, MAX_DEVICES);
MD_MAX72XX* mx = nullptr;      // raw driver, for the freshness column
unsigned long g_lastPoll = 0;  // time of last poll (drives the freshness bar)

String   g_token;              // "Bearer eyJ..."
unsigned long g_tokenAt = 0;
String   g_lastShown;          // avoid re-animating identical text
bool     g_flash = false;      // arrival-blink active?

// Defined up here so Arduino's auto-generated prototypes see the types.
struct BusInfo { bool ok=false; double lat=0, lon=0; String status, location; long long tsMs=0; };
struct ToneSeg { float freq; uint16_t ms; };   // one segment of an audio alert

// --------------------------- helpers --------------------------------------
static String urlEncode(const String& s) {
  String out; char buf[4];
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (isalnum((unsigned char)c) || c=='-'||c=='_'||c=='.'||c=='~') out += c;
    else { sprintf(buf, "%%%02X", (unsigned char)c); out += buf; }
  }
  return out;
}

static double haversineKm(double la1,double lo1,double la2,double lo2){
  const double R = 6371.0;
  double dLat = radians(la2-la1), dLon = radians(lo2-lo1);
  double a = sin(dLat/2)*sin(dLat/2) +
             cos(radians(la1))*cos(radians(la2))*sin(dLon/2)*sin(dLon/2);
  return R * 2 * atan2(sqrt(a), sqrt(1-a));
}

// Show static text only if it changed (prevents constant re-scroll).
// NOTE: MD_Parola stores the char* pointer (it does NOT copy), so the text must
// live in a persistent buffer for as long as it's displayed — hence g_msg.
static char g_msg[24];
static void show(const String& text, bool flash=false){
  disp.displayShutdown(false);      // make sure the panel is on
  g_flash = flash;                  // loop() does the actual blinking
  if (text == g_lastShown) return;  // don't restart animation for identical text
  g_lastShown = text;
  strncpy(g_msg, text.c_str(), sizeof(g_msg) - 1);
  g_msg[sizeof(g_msg) - 1] = '\0';
  disp.displayClear();
  disp.displayText(g_msg, PA_CENTER, 0, 0, PA_PRINT, PA_NO_EFFECT);
}

// ------------------------------ login -------------------------------------
bool login(){
  WiFiClientSecure client; client.setInsecure();     // skip cert check (hobby)
  HTTPClient http;
  http.begin(client, String("https://") + HOST + "/mobileservice?" + COMMON_Q);
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  http.addHeader("User-Agent", "okhttp/4.9.0");

  String body =
      String("method=doSchoolParentLogin")
    + "&ParentId="            + PARENT_ID
    + "&MobileNumber="        + MOBILE
    + "&ImeiNo="              + IMEI_NO
    + "&Password="            + urlEncode(PASSWORD)
    + "&VerificationPassword="+ VERIF_PASS
    + "&FcmKey=none&DeviceType=android&package=com.uffizio.btrackparent"
    + "&ProjectId="           + PROJECT_ID
    + "&VersionCode=2.80.0&Logout=false&login_id=0&registered_device_id=0"
    + "&device_model=ESP32&device=esp32&application_name=Btrack%20Parent"
    + "&is_user_need_to_register=true&max_reminder_distance_need_in_double=true"
    + "&max_reminder_distance=0.0&last_max_reminder_distance_cal_date=";

  int code = http.POST(body);
  if (code != 200) { Serial.printf("login HTTP %d, heap=%u\n", code, ESP.getFreeHeap()); http.end(); return false; }

  String resp = http.getString();
  http.end();

  // Parse only DATA.access_token to keep memory tiny.
  JsonDocument filter; filter["DATA"]["access_token"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, resp, DeserializationOption::Filter(filter))) return false;
  const char* tok = doc["DATA"]["access_token"];
  if (!tok) return false;
  g_token = tok; g_tokenAt = millis();
  Serial.println("login OK");
  return true;
}

// ------------------------- fetch bus location -----------------------------
BusInfo fetchBus(){
  BusInfo b;
  WiFiClientSecure client; client.setInsecure();
  HTTPClient http;
  http.begin(client, String("https://") + HOST +
             "/mobileservice?method=getBusLiveTrackingData&" + COMMON_Q);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", g_token);
  http.addHeader("User-Agent", "okhttp/4.9.0");

  String body = String("{\"project_id\":") + PROJECT_ID +
    ",\"time_zone\":\"Asia/Kolkata\",\"date_format\":\"dd-MM-yyyy\",\"time_format\":\"12\","
    "\"extra_filter\":{\"bus_id\":\"" + BUS_ID + "\",\"parent_id\":\"" + PARENT_ID +
    "\",\"student_id\":\"" + STUDENT_ID + "\"}}";

  int code = http.POST(body);
  if (code == 401) { g_token = ""; http.end(); return b; }   // token expired -> relogin
  if (code != 200) { Serial.printf("track HTTP %d\n", code); http.end(); return b; }

  String resp = http.getString();
  http.end();

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, resp);
  if (err) { Serial.printf("JSON parse FAILED: %s\n", err.c_str()); return b; }
  JsonArray data = doc["data"].as<JsonArray>();
  if (data.isNull() || data.size() == 0) { Serial.println("no data[] in response"); return b; }
  JsonObject v = data[0];
  b.lat      = v["latitude"]  | 0.0;
  b.lon      = v["longitude"] | 0.0;
  b.status   = (const char*)(v["vehicle_status"] | "");
  b.location = (const char*)(v["location"] | "");
  b.tsMs     = v["data_receive_millis_utc"] | 0LL;
  b.ok       = (b.lat != 0.0 || b.lon != 0.0);
  return b;
}

// ------------------------------ display -----------------------------------
bool          g_wasNear = false;   // for edge-triggering the audio alert
double        g_roadKm   = -1.0;   // last driving distance (km); <0 = unknown
double        g_routeLat = 0, g_routeLon = 0;  // bus position when we last routed
unsigned long g_routeAt  = 0;

// Driving distance (km) bus->home via HERE Routing API v8. Returns <0 on failure.
double roadDistanceKm(double blat, double blon, double hlat, double hlon){
  WiFiClientSecure client; client.setInsecure();
  HTTPClient http;
  char url[256];
  snprintf(url, sizeof url,
    "https://router.hereapi.com/v8/routes?transportMode=car"
    "&origin=%.6f,%.6f&destination=%.6f,%.6f&return=summary&apiKey=%s",
    blat, blon, hlat, hlon, HERE_API_KEY);      // HERE order is lat,lon
  if (!http.begin(client, url)) return -1.0;
  int code = http.GET();
  if (code != 200) { Serial.printf("HERE HTTP %d\n", code); http.end(); return -1.0; }
  String resp = http.getString();
  http.end();
  JsonDocument filter;
  filter["routes"][0]["sections"][0]["summary"]["length"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, resp, DeserializationOption::Filter(filter))) return -1.0;
  JsonArray sections = doc["routes"][0]["sections"].as<JsonArray>();
  if (sections.isNull() || sections.size() == 0) return -1.0;
  long meters = sections[0]["summary"]["length"] | -1;
  return meters < 0 ? -1.0 : meters / 1000.0;
}

void render(const BusInfo& b){
  double straightKm = haversineKm(HOME_LAT, HOME_LON, b.lat, b.lon);

  // Refresh drivable distance only when the bus has moved enough (protects the free server).
  if (USE_ROAD_DISTANCE) {
    double movedM = haversineKm(g_routeLat, g_routeLon, b.lat, b.lon) * 1000.0;
    bool need = (g_roadKm < 0) ||
                (movedM > ROUTE_MIN_MOVE_M && millis() - g_routeAt > ROUTE_MIN_INTERVAL_MS);
    if (need) {
      double rk = roadDistanceKm(b.lat, b.lon, HOME_LAT, HOME_LON);
      if (rk >= 0) {
        g_roadKm = rk; g_routeLat = b.lat; g_routeLon = b.lon; g_routeAt = millis();
        Serial.printf("road=%.2fkm (straight=%.2f)\n", rk, straightKm);
      }
    }
  }
  double dispKm = (USE_ROAD_DISTANCE && g_roadKm >= 0) ? g_roadKm : straightKm;

  // audio alert: chime once when the bus first comes within ALERT_KM (drivable)
  bool near = (dispKm <= ALERT_KM);
  if (ALERT_ENABLE && near && !g_wasNear) triggerChime();
  g_wasNear = near;

  // staleness from the bus GPS timestamp
  bool stale = false;
  time_t now = time(nullptr);
  if (now > 1700000000 && b.tsMs > 0)
    stale = (now - (time_t)(b.tsMs/1000)) > STALE_SECS;

  // arrival uses physical (straight-line) proximity, not road distance
  if (straightKm <= ARRIVED_KM) { Serial.println("-> HERE"); show("HERE", true); return; }

  // Unit case tells the source: lowercase = computed road distance, UPPERCASE = straight-line fallback.
  bool usedRoad = (USE_ROAD_DISTANCE && g_roadKm >= 0);
  const char* uKm = usedRoad ? "km" : "KM";
  const char* uM  = usedRoad ? "m"  : "M";

  char txt[16];
  if (dispKm < 1.0)       snprintf(txt, sizeof txt, "%d%s",  (int)lround(dispKm * 1000), uM); // meters when close
  else if (dispKm < 10.0) snprintf(txt, sizeof txt, "%.1f%s", dispKm, uKm);
  else                    snprintf(txt, sizeof txt, "%d%s", (int)lround(dispKm), uKm);

  disp.setIntensity(stale ? 1 : 6);         // dim when the fix is old
  Serial.printf("disp=%.2fkm stale=%d -> show \"%s\"\n", dispKm, stale, txt);
  show(String(txt) + (stale ? "?" : ""));
}

// ------------------------------ audio (A2DP) ------------------------------
BluetoothA2DPSource a2dp;

static const int SAMPLE_RATE = 44100;   // A2DP fixed PCM rate

// A sound is a list of tone segments (freq 0 == silent gap). ToneSeg is declared up top.
static const ToneSeg SEQ_CHIME[] = {{988,120},{0,80},{1319,120},{0,80},{1760,140}}; // arrival: 3 rising beeps
static const ToneSeg SEQ_TICK[]  = {{1568,45}};                                     // refresh: 1 short blip

volatile const ToneSeg* g_seq   = nullptr;  // current sound (null = silence keep-alive)
volatile int      g_seqLen   = 0;
volatile int      g_seqIdx   = 0;
volatile uint32_t g_segFrame = 0;
volatile int16_t  g_amp      = 9000;
static   float    g_phase    = 0.0f;

static void playSeq(const ToneSeg* seq, int len, int16_t amp){
  g_seqIdx = 0; g_segFrame = 0; g_phase = 0.0f; g_amp = amp;
  g_seqLen = len; g_seq = seq;                // set the pointer last
}
static void triggerChime(){ playSeq(SEQ_CHIME, sizeof(SEQ_CHIME)/sizeof(SEQ_CHIME[0]), 9000); }
static void triggerTick (){ playSeq(SEQ_TICK,  sizeof(SEQ_TICK)/sizeof(SEQ_TICK[0]),  3500); } // softer

// Runs in the Bluetooth task: fill 16-bit stereo PCM. No active sound = silence (keep-alive).
int32_t provide_audio(uint8_t* data, int32_t len){
  int16_t* out = (int16_t*)data;
  int frames = len / 4;                       // 4 bytes/frame (L+R, 16-bit)
  for (int i = 0; i < frames; i++){
    int16_t s = 0;
    const ToneSeg* seq = (const ToneSeg*)g_seq;
    if (seq && g_seqIdx < g_seqLen){
      float    freq      = seq[g_seqIdx].freq;
      uint32_t segFrames = (uint32_t)seq[g_seqIdx].ms * SAMPLE_RATE / 1000;
      if (freq > 0.0f){
        g_phase += 2.0f * (float)M_PI * freq / SAMPLE_RATE;
        if (g_phase > 2.0f * (float)M_PI) g_phase -= 2.0f * (float)M_PI;
        s = (int16_t)(g_amp * sinf(g_phase));
      }
      if (++g_segFrame >= segFrames){ g_segFrame = 0; if (++g_seqIdx >= g_seqLen) g_seq = nullptr; }
    }
    *out++ = s;   // left
    *out++ = s;   // right
  }
  return len;
}

// Freshness gauge on the rightmost column: full just after a poll, draining to
// one pixel just before the next. Bottom-anchored; flip to (r < lit) if inverted.
void drawFreshnessBar(){
  if (!mx) return;
  static unsigned long last = 0;
  if (millis() - last < 120) return;          // throttle redraws (~8/s)
  last = millis();
  const uint16_t col = MAX_DEVICES * 8 - 1;   // column 31
  float remaining = 1.0f - (float)(millis() - g_lastPoll) / (float)POLL_MS;
  if (remaining < 0) remaining = 0; else if (remaining > 1) remaining = 1;
  int lit = 1 + (int)lroundf(remaining * 7.0f);   // 8 (just polled) -> 1 (about to poll)
  mx->control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  for (int r = 0; r < 8; r++) mx->setPoint(r, col, (r >= 8 - lit));
  mx->control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
}

// ------------------------------- setup/loop -------------------------------
void connectWiFi(){
  if (WiFi.status() == WL_CONNECTED) return;
  show("WIFI");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis()-t0 < 20000) { delay(250); disp.displayAnimate(); }
}

void setup(){
  Serial.begin(115200);
  disp.begin();
  disp.setIntensity(6);
  mx = disp.getGraphicObject();   // raw driver for the freshness column
  disp.displayClear();
  show("BUS..");

  // WiFi + first login FIRST, so the TLS handshake runs on a clean radio.
  connectWiFi();
  configTime(0, 0, "pool.ntp.org", "time.google.com");   // UTC, for staleness
  Serial.printf("heap before login: %u\n", ESP.getFreeHeap());
  login();

  // Start Bluetooth AFTER login (BT stack is heavy; scanning starves WiFi).
  if (ALERT_ENABLE) {
    show("BT");
    Serial.printf("heap before A2DP: %u\n", ESP.getFreeHeap());
    a2dp.set_data_callback(provide_audio);
    a2dp.set_auto_reconnect(true);
    a2dp.start(SPEAKER_BT_NAME);              // connects to the speaker asynchronously
    Serial.printf("heap after  A2DP: %u\n", ESP.getFreeHeap());
  }
}

void loop(){
  disp.displayAnimate();

  // manual arrival blink (MD_Parola has no blink effect)
  if (g_flash) {
    static unsigned long tb = 0; static bool on = true;
    if (millis() - tb > 400) { tb = millis(); on = !on; disp.displayShutdown(!on); }
  }

  drawFreshnessBar();          // rightmost column drains over the poll interval

  connectWiFi();
  if (WiFi.status() != WL_CONNECTED) return;

  if (g_token == "" || millis() - g_tokenAt > TOKEN_TTL_MS) {
    if (!login()) { show("AUTH"); delay(5000); return; }
  }

  if (g_lastPoll == 0 || millis() - g_lastPoll >= POLL_MS) {
    g_lastPoll = millis();
    BusInfo b = fetchBus();
    if (b.ok) {
      if (ALERT_ENABLE) triggerTick();   // short blip whenever fresh data arrives
      render(b);                         // arrival chime (if crossing) overrides the blip
    }
    else if (g_token=="")   { /* will re-login next loop */ }
    else                 show("NOBUS");
  }
}
