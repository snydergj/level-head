// Wi-Fi, the phone app's web server, and updates.
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFi.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_http_server.h>
#include <esp_https_ota.h>
#include <esp_random.h>
#include <esp_sntp.h>
#include <atomic>
#include "board.h"
#include "shared.h"
#include "web_page.h"

static Preferences wifiPrefs;
static httpd_handle_t server = nullptr;
static std::string homeSsid, homePass;  // guarded by appLock
static std::atomic<bool> joinNow{false}, restartSoon{false};
static uint32_t nextTry = 0, restartAt = 0;
static bool wasOnline = false;

enum UpState { UP_IDLE, UP_CHECKING, UP_CURRENT, UP_AVAILABLE, UP_INSTALLING, UP_FAILED };
static const char* kUpNames[] = {"idle", "checking", "current", "available", "installing", "failed"};
static struct {  // guarded by appLock
  UpState state = UP_IDLE;
  int progress = 0;
  std::string latest, file, error;
} up;

bool netReady() { return server != nullptr; }

// ---------- updates over the internet ----------

static void upFail(const char* why) {
  Lock l;
  up.state = UP_FAILED;
  up.error = why;
}

static esp_http_client_config_t httpsTo(const char* url) {
  esp_http_client_config_t c = {};
  c.url = url;
  c.crt_bundle_attach = esp_crt_bundle_attach;  // the server must prove who it is
  c.timeout_ms = 10000;
  c.keep_alive_enable = true;
  return c;
}

// "1.10.0" is newer than "1.9.2"
static bool newer(const char* a, const char* b) {
  int x[3] = {0}, y[3] = {0};
  sscanf(a, "%d.%d.%d", x, x + 1, x + 2);
  sscanf(b, "%d.%d.%d", y, y + 1, y + 2);
  for (int i = 0; i < 3; i++)
    if (x[i] != y[i]) return x[i] > y[i];
  return false;
}

static void checkTask(void*) {
  {
    esp_http_client_config_t cfg = httpsTo(UPDATE_BASE "latest.json");
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    char buf[512];
    int n = -1, code = 0;
    if (h && esp_http_client_open(h, 0) == ESP_OK) {
      esp_http_client_fetch_headers(h);
      code = esp_http_client_get_status_code(h);
      n = esp_http_client_read_response(h, buf, sizeof buf - 1);
    }
    if (h) esp_http_client_cleanup(h);
    JsonDocument d;
    if (n <= 0 || code != 200) {
      upFail("Could not reach the update server.");
    } else if (deserializeJson(d, buf, n) || !d["version"].is<const char*>() || !d["file"].is<const char*>()) {
      upFail("The update server sent something unexpected.");
    } else {
      Lock l;
      up.latest = d["version"].as<const char*>();
      up.file = d["file"].as<const char*>();
      up.state = newer(up.latest.c_str(), LH_VERSION) ? UP_AVAILABLE : UP_CURRENT;
    }
  }
  vTaskDelete(nullptr);
}

static void installTask(void*) {
  {
    std::string url = UPDATE_BASE;
    {
      Lock l;
      url += up.file;
      app.say("Updating. Keep it powered", 180000);
    }
    esp_http_client_config_t http = httpsTo(url.c_str());
    esp_https_ota_config_t cfg = {};
    cfg.http_config = &http;
    esp_https_ota_handle_t h = nullptr;
    esp_err_t e = esp_https_ota_begin(&cfg, &h);
    if (e == ESP_OK) {
      int total = esp_https_ota_get_image_size(h);
      while ((e = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        Lock l;
        up.progress = total > 0 ? 100LL * esp_https_ota_get_image_len_read(h) / total : 0;
      }
      if (e == ESP_OK && !esp_https_ota_is_complete_data_received(h)) e = ESP_FAIL;
      if (e == ESP_OK) e = esp_https_ota_finish(h);  // also checks the image's own checksum
      else esp_https_ota_abort(h);
    }
    if (e == ESP_OK) {
      Lock l;
      up.progress = 100;
      app.say("Updated. Restarting", 5000);
      restartSoon = true;
    } else {
      Serial.printf("update failed: %s\n", esp_err_to_name(e));
      upFail("The update failed. The old version is still installed.");
      Lock l;
      app.say("Update failed. Old version kept", 5000);
    }
  }
  vTaskDelete(nullptr);
}

static std::string upJson() {
  Lock l;
  JsonDocument d;
  d["version"] = LH_VERSION;
  d["latest"] = up.latest;
  d["state"] = kUpNames[up.state];
  d["progress"] = up.progress;
  d["error"] = up.error;
  std::string s;
  serializeJson(d, s);
  return s;
}

static lh::ApiReply upAction(const std::string& body) {
  JsonDocument d;
  if (deserializeJson(d, body)) return {400, "{\"error\":\"Invalid JSON\"}"};
  std::string a = d["action"] | "";
  if (WiFi.status() != WL_CONNECTED)
    return {409, "{\"error\":\"Connect the tool to your shop Wi-Fi first\"}"};
  bool install = a == "install";
  if (!install && a != "check") return {400, "{\"error\":\"Unknown action\"}"};
  {
    Lock l;
    if (up.state == UP_CHECKING || up.state == UP_INSTALLING) return {409, "{\"error\":\"Already busy\"}"};
    if (install && up.state != UP_AVAILABLE) return {409, "{\"error\":\"Check for an update first\"}"};
    up.state = install ? UP_INSTALLING : UP_CHECKING;
    up.progress = 0;
    up.error.clear();
  }
  if (xTaskCreate(install ? installTask : checkTask, "update", 10240, nullptr, 3, nullptr) != pdPASS)
    upFail("Not enough memory. Restart the tool and try again.");
  return {200, upJson()};
}

// ---------- web server ----------

static esp_err_t reply(httpd_req_t* r, const lh::ApiReply& a) {
  const char* st = a.status == 200 ? "200 OK" : a.status == 400 ? "400 Bad Request" : a.status == 403 ? "403 Forbidden"
                 : a.status == 404 ? "404 Not Found" : a.status == 409 ? "409 Conflict" : a.status == 413 ? "413 Too Large"
                 : a.status == 405 ? "405 Method Not Allowed" : "500 Internal Server Error";
  httpd_resp_set_status(r, st);
  httpd_resp_set_type(r, "application/json");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_send(r, a.body.data(), a.body.size());
}

static esp_err_t onPage(httpd_req_t* r) {
  sockaddr_in6 from = {};
  socklen_t len = sizeof from;
  uint8_t* ip = (uint8_t*)&from.sin6_addr + 12;  // the last four bytes hold the IPv4 address
  getpeername(httpd_req_to_sockfd(r), (sockaddr*)&from, &len);
  Serial.printf("app page asked for by %u.%u.%u.%u\n", ip[0], ip[1], ip[2], ip[3]);
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
  httpd_resp_set_hdr(r, "Cache-Control", "no-cache");
  esp_err_t e = httpd_resp_send(r, (const char*)kPage, sizeof kPage);
  Serial.printf("app page %s\n", e == ESP_OK ? "sent" : "did not get through");
  return e;
}

static std::string wifiJson() {
  Lock l;
  JsonDocument d;
  d["ssid"] = homeSsid;
  d["ip"] = app.net.staIp;
  std::string s;
  serializeJson(d, s);
  return s;
}

static lh::ApiReply setWifi(const std::string& body) {
  JsonDocument d;
  if (deserializeJson(d, body)) return {400, "{\"error\":\"Invalid JSON\"}"};
  std::string ssid = d["ssid"] | "", pass = d["pass"] | "";
  if (ssid.size() > 32 || pass.size() > 63 || (!pass.empty() && pass.size() < 8))
    return {400, "{\"error\":\"Check the network name and password\"}"};
  {
    Lock l;
    homeSsid = ssid;
    homePass = ssid.empty() ? "" : pass;
    wifiPrefs.putString("ssid", homeSsid.c_str());
    wifiPrefs.putString("pass", homePass.c_str());
  }
  joinNow = true;
  return {200, "{}"};
}

// Browsers will not let another website send this header to us, so a page you
// happen to visit cannot control the tool.
static bool fromOurPage(httpd_req_t* r) { return httpd_req_get_hdr_value_len(r, "X-Level-Head") > 0; }

static esp_err_t onApi(httpd_req_t* r) {
  bool post = r->method == HTTP_POST;
  std::string path(r->uri, strcspn(r->uri, "?")), body;
  if (post) {
    if (!fromOurPage(r)) return reply(r, {403, "{\"error\":\"Not allowed\"}"});
    if (r->content_len > 2048) return reply(r, {413, "{\"error\":\"Too large\"}"});
    body.resize(r->content_len);
    for (size_t got = 0; got < body.size();) {
      int n = httpd_req_recv(r, &body[got], body.size() - got);
      if (n <= 0) return ESP_FAIL;
      got += n;
    }
  }
  if (path == "/api/wifi") return reply(r, post ? setWifi(body) : lh::ApiReply{200, wifiJson()});
  if (path == "/api/update") return reply(r, post ? upAction(body) : lh::ApiReply{200, upJson()});
  lh::ApiReply a;
  {
    Lock l;
    a = app.handleApi(post ? "POST" : "GET", path, body);
  }
  return reply(r, a);
}

static esp_err_t onUpload(httpd_req_t* r) {
  if (!fromOurPage(r)) return reply(r, {403, "{\"error\":\"Not allowed\"}"});
  {
    Lock l;
    if (up.state == UP_INSTALLING) return reply(r, {409, "{\"error\":\"Already busy\"}"});
    up.state = UP_INSTALLING;
    up.latest = "from file";
    app.say("Updating. Keep it powered", 180000);
  }
  static uint8_t buf[4096];
  size_t left = r->content_len;
  bool ok = left > 100000 && Update.begin(left);
  int stalls = 0;
  while (ok && left) {
    int n = httpd_req_recv(r, (char*)buf, left < sizeof buf ? left : sizeof buf);
    if (n == HTTPD_SOCK_ERR_TIMEOUT && ++stalls < 4) continue;
    if (n <= 0 || Update.write(buf, n) != (size_t)n) ok = false;
    else left -= n, stalls = 0;
  }
  ok = ok && Update.end();
  if (!ok) {
    Serial.printf("update from file failed: %s\n", Update.errorString());
    Update.abort();
    upFail("That file did not install. The old version is still there.");
    Lock l;
    app.say("Update failed. Old version kept", 5000);
  }
  reply(r, ok ? lh::ApiReply{200, "{}"}
              : lh::ApiReply{400, "{\"error\":\"That file did not install. The old version is still there\"}"});
  if (!ok) return ESP_FAIL;  // drop the connection, part of the file may still be coming
  restartSoon = true;
  return ESP_OK;
}

static void startServer() {
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.uri_match_fn = httpd_uri_match_wildcard;
  c.lru_purge_enable = true;  // phones leave idle connections behind
  c.stack_size = 10240;
  if (httpd_start(&server, &c) != ESP_OK) {
    server = nullptr;
    Serial.println("web server did not start");
    return;
  }
  Serial.println("web server running");
  auto on = [](const char* uri, httpd_method_t m, esp_err_t (*f)(httpd_req_t*)) {
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = m;
    u.handler = f;
    httpd_register_uri_handler(server, &u);
  };
  on("/", HTTP_GET, onPage);
  on("/api/update/file", HTTP_POST, onUpload);
  on("/api/*", HTTP_GET, onApi);
  on("/api/*", HTTP_POST, onApi);
}

// ---------- Wi-Fi ----------

// Says on the serial log how far a phone gets. Never prints a password or the shop network's name.
static void onWifi(arduino_event_id_t id, arduino_event_info_t i) {
  if (id == ARDUINO_EVENT_WIFI_AP_STACONNECTED) {
    Serial.printf("device ..%02x joined the tool's Wi-Fi\n", i.wifi_ap_staconnected.mac[5]);
  } else if (id == ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED) {
    Serial.printf("device was given address " IPSTR "\n", IP2STR(&i.wifi_ap_staipassigned.ip));
  } else if (id == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) {
    Serial.printf("device ..%02x left the tool's Wi-Fi, reason %d\n", i.wifi_ap_stadisconnected.mac[5],
                  (int)i.wifi_ap_stadisconnected.reason);
  } else if (id == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
    Serial.printf("on the shop Wi-Fi at " IPSTR ", channel %d\n", IP2STR(&i.got_ip.ip_info.ip), (int)WiFi.channel());
  } else if (id == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    Serial.printf("not on the shop Wi-Fi, reason %d\n", (int)i.wifi_sta_disconnected.reason);
  }
}

void netBegin() {
  wifiPrefs.begin("lh-wifi");
  String pass = wifiPrefs.getString("appass", "");
  WiFi.persistent(false);
  WiFi.onEvent(onWifi);
  WiFi.setSleep(false);  // the radio must stay awake for phones on the tool's own Wi-Fi
  WiFi.mode(WIFI_AP_STA);
  WiFi.setAutoReconnect(false);  // constant retries would keep knocking phones off the tool's own Wi-Fi
  if (pass.length() < 8) {
    // Made once per tool. No letters or digits that look alike.
    static const char set[] = "abcdefghjkmnpqrstuvwxyz23456789";
    pass = "";
    for (int i = 0; i < 10; i++) pass += set[esp_random() % (sizeof set - 1)];
    wifiPrefs.putString("appass", pass);
  }
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char ssid[24];
  snprintf(ssid, sizeof ssid, "LevelHead-%02X%02X", mac[4], mac[5]);
  if (!WiFi.softAP(ssid, pass)) Serial.println("Wi-Fi: could not start the tool's own network");
  {
    Lock l;
    homeSsid = wifiPrefs.getString("ssid", "").c_str();
    homePass = wifiPrefs.getString("pass", "").c_str();
    app.net.ssid = ssid;
    app.net.pass = pass.c_str();
    app.net.apIp = WiFi.softAPIP().toString().c_str();
  }
  Serial.printf("tool's Wi-Fi %s at %s, shop Wi-Fi %s\n", ssid, WiFi.softAPIP().toString().c_str(),
                homeSsid.empty() ? "not set" : "set");
  joinNow = true;
  startServer();
  if (MDNS.begin("levelhead")) MDNS.addService("http", "tcp", 80);
}

void netLoop() {
  uint32_t now = millis();
  if (restartSoon) {
    if (!restartAt) restartAt = now + 1500;
    if ((int32_t)(now - restartAt) >= 0) ESP.restart();
  }
  bool online = WiFi.status() == WL_CONNECTED;
  if (online != wasOnline) {
    wasOnline = online;
    Lock l;
    app.net.staIp = online ? WiFi.localIP().toString().c_str() : "";
    if (online) configTime(0, 0, "pool.ntp.org");
    nextTry = now + 15000;
  }
  static int phones = 0;
  int n = WiFi.softAPgetStationNum();
  if (n != phones) {
    Lock l;
    app.net.phones = n;
    if (n > phones) app.phoneJoined();
  }
  phones = n;
  static bool clockSet = false;
  if (online && !clockSet && sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) {
    clockSet = true;
    Lock l;
    app.setClock(time(nullptr));
  }
  bool asked = joinNow.exchange(false);
  if (asked || (!online && (int32_t)(now - nextTry) >= 0)) {
    // Looking for a network interrupts phones on the tool's own Wi-Fi, so hold off while one is there.
    nextTry = now + 60000;
    std::string s, p;
    {
      Lock l;
      s = homeSsid, p = homePass;
    }
    if (asked) WiFi.disconnect();
    if (!s.empty() && (asked || WiFi.softAPgetStationNum() == 0)) WiFi.begin(s.c_str(), p.empty() ? nullptr : p.c_str());
  }
}
