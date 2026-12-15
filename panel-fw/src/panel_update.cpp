#include "panel_update.h"

#include <Arduino.h>
#include <Update.h>
#include <WebServer.h>
#include <esp_app_desc.h>
#include <esp_app_format.h>
#include <esp_ota_ops.h>
#include <esp_random.h>

#include "net.h"
#include "ui.h"

namespace {
constexpr uint16_t kPort = 8080;
constexpr uint32_t kSessionMs = 3 * 60 * 1000;
constexpr uint32_t kTransferMs = 2 * 60 * 1000;
constexpr char kKeyHeader[] = "X-Panel-Key";
constexpr char kSizeHeader[] = "X-Firmware-Size";
constexpr size_t kAppDescriptionOffset = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
constexpr size_t kAppHeaderSize = kAppDescriptionOffset + sizeof(esp_app_desc_t);

WebServer server(kPort);
bool visible_before = false;
bool listening = false;
bool restart_pending = false;
uint32_t opened_at = 0;
uint32_t restart_at = 0;
char password[17];

struct Upload {
  bool started;
  bool writing;
  bool complete;
  size_t expected;
  size_t written;
  uint32_t started_at;
  uint32_t last_draw;
  int percent;
  int status;
  const char *message;
};
Upload upload{};

constexpr char kPage[] PROGMEM = R"HTML(<!doctype html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Panel firmware update</title>
<style>
body{background:#171719;color:#e7ebef;font:1rem system-ui;max-width:32rem;margin:3rem auto;padding:0 1rem}
label{display:block;margin:1.25rem 0}
input{display:block;margin-top:.5rem;max-width:100%;font:inherit}
button{font:inherit;padding:.5rem 1rem}
progress{width:100%;height:1rem;margin-top:1.25rem}
</style>
<h1>Panel firmware update</h1>
<form id="update">
  <label>Temporary password <input id="password" type="password" required autocomplete="off"></label>
  <label>Panel firmware (.bin) <input id="firmware" type="file" accept=".bin" required></label>
  <button>Upload firmware</button>
</form>
<progress id="progress" max="100" value="0" hidden></progress>
<p id="status" role="status"></p>
<script>
const form = document.querySelector('#update');
const statusText = document.querySelector('#status');
const progress = document.querySelector('#progress');
const button = form.querySelector('button');
form.onsubmit = event => {
  event.preventDefault();
  const firmware = document.querySelector('#firmware').files[0];
  const password = document.querySelector('#password').value.trim().toLowerCase();
  const data = new FormData();
  data.append('firmware', firmware);
  const request = new XMLHttpRequest();
  request.open('POST', '/firmware');
  request.setRequestHeader('X-Panel-Key', password);
  request.setRequestHeader('X-Firmware-Size', firmware.size);
  button.disabled = true;
  progress.hidden = false;
  progress.value = 0;
  statusText.textContent = 'Uploading...';
  request.upload.onprogress = event => {
    if (event.lengthComputable) progress.value = event.loaded * 100 / event.total;
  };
  request.upload.onload = () => statusText.textContent = 'Verifying firmware...';
  request.onload = () => {
    statusText.textContent = request.responseText;
    button.disabled = request.status === 200;
  };
  request.onerror = () => {
    statusText.textContent = 'Connection interrupted. Check the panel before retrying.';
    button.disabled = false;
  };
  request.send(data);
};
</script>
</html>)HTML";

bool authorized() {
  const String candidate = server.header(kKeyHeader);
  if (candidate.length() != sizeof(password) - 1) return false;
  uint8_t difference = 0;
  for (size_t i = 0; i < sizeof(password) - 1; ++i)
    difference |= static_cast<uint8_t>(candidate[i] ^ password[i]);
  return difference == 0;
}

void fail_upload(int status, const char *message) {
  if (upload.status) return;
  if (upload.writing) Update.abort();
  upload.writing = false;
  upload.status = status;
  upload.message = message;
  update_screen_progress(-1, message, true);
}

bool is_app_image(const HTTPUpload &chunk) {
  if (chunk.currentSize < kAppHeaderSize) return false;
  esp_image_header_t header;
  esp_app_desc_t description;
  memcpy(&header, chunk.buf, sizeof(header));
  memcpy(&description, chunk.buf + kAppDescriptionOffset, sizeof(description));
  return header.magic == ESP_IMAGE_HEADER_MAGIC && header.chip_id == ESP_CHIP_ID_ESP32S3 &&
         description.magic_word == ESP_APP_DESC_MAGIC_WORD;
}

void upload_chunk() {
  HTTPUpload &chunk = server.upload();
  switch (chunk.status) {
    case UPLOAD_FILE_START: {
      if (upload.started) {
        fail_upload(400, "Select one firmware file");
        return;
      }
      upload.started = true;
      if (millis() - opened_at >= kSessionMs || !authorized()) {
        fail_upload(403, "Check the temporary password");
        return;
      }
      const String size_text = server.header(kSizeHeader);
      char *end;
      const unsigned long size = strtoul(size_text.c_str(), &end, 10);
      const esp_partition_t *slot = esp_ota_get_next_update_partition(nullptr);
      if (!slot || end == size_text.c_str() || *end != '\0' ||
          size < kAppHeaderSize || size > slot->size) {
        fail_upload(400, "Invalid firmware size");
        return;
      }
      if (!Update.begin(size, U_FLASH)) {
        fail_upload(500, "Could not start firmware update");
        return;
      }
      upload.writing = true;
      upload.expected = size;
      upload.started_at = upload.last_draw = millis();
      update_screen_progress(0, "Writing firmware", true);
      break;
    }
    case UPLOAD_FILE_WRITE: {
      if (!upload.writing) return;
      if (upload.written == 0 && !is_app_image(chunk)) {
        fail_upload(400, "Choose an ESP32-S3 app image");
        return;
      }
      const uint32_t now = millis();
      if (now - upload.started_at >= kTransferMs ||
          chunk.currentSize > upload.expected - upload.written ||
          Update.write(chunk.buf, chunk.currentSize) != chunk.currentSize) {
        fail_upload(400, "Firmware write failed");
        return;
      }
      upload.written += chunk.currentSize;
      const int percent = min(99u, static_cast<unsigned>(100 * upload.written / upload.expected));
      if (percent != upload.percent && now - upload.last_draw >= 120) {
        upload.percent = percent;
        upload.last_draw = now;
        update_screen_progress(percent, "Writing firmware", true);
      }
      break;
    }
    case UPLOAD_FILE_END:
      if (!upload.writing) return;
      if (upload.written != upload.expected) {
        fail_upload(400, "Firmware upload incomplete");
        return;
      }
      upload.complete = true;
      break;
    case UPLOAD_FILE_ABORTED:
      fail_upload(400, "Firmware upload interrupted");
      break;
  }
}

void finish_request() {
  if (!upload.status && !authorized())
    fail_upload(403, "Check the temporary password");
  if (!upload.status && !upload.complete)
    fail_upload(400, "Choose a panel firmware file");
  if (!upload.status) {
    update_screen_progress(99, "Verifying firmware", true);
    if (!Update.end()) fail_upload(400, "Firmware verification failed");
  }
  if (upload.status) {
    server.send(upload.status, "text/plain", upload.message);
  } else {
    upload.writing = false;
    update_screen_session("", "");
    update_screen_progress(100, "Restarting panel...", true);
    server.send(200, "text/plain", "Firmware verified. The panel is restarting.");
    restart_pending = true;
    restart_at = millis();
  }
  upload = {};
}

void stop_server() {
  if (!listening) return;
  if (upload.writing) Update.abort();
  upload = {};
  server.stop();
  listening = false;
  password[0] = '\0';
  update_screen_session("", "");
}

void start_server() {
  static bool routes_ready = false;
  if (!routes_ready) {
    const char *headers[] = {kKeyHeader, kSizeHeader};
    server.collectHeaders(headers, 2);
    server.on("/", HTTP_GET, [] {
      server.sendHeader("Cache-Control", "no-store");
      server.send_P(200, "text/html; charset=utf-8", kPage);
    });
    server.on("/firmware", HTTP_POST, finish_request, upload_chunk);
    routes_ready = true;
  }
  const unsigned first = esp_random();
  const unsigned second = esp_random();
  snprintf(password, sizeof(password), "%08x%08x", first, second);
  server.begin();
  listening = true;
  char address[40], code[32];
  snprintf(address, sizeof(address), "http://%s:%u", g_wifi_ip, kPort);
  snprintf(code, sizeof(code), "Password: %s", password);
  update_screen_session(address, code);
  update_screen_progress(-1, "Open this address on your PC");
}
}  // namespace

void panel_update_loop(bool visible) {
  if (restart_pending) {
    if (millis() - restart_at >= 700) ESP.restart();
    return;
  }

  if (visible && !visible_before) opened_at = millis();
  visible_before = visible;
  if (!visible) {
    stop_server();
    return;
  }
  if (millis() - opened_at >= kSessionMs) {
    stop_server();
    update_screen_progress(-1, "Session expired. Reopen this screen.");
    return;
  }
  if (!g_wifi_connected || !g_wifi_ip[0]) {
    stop_server();
    update_screen_progress(-1, "Connect to Wi-Fi first");
    return;
  }
  if (!listening) start_server();
  server.handleClient();
  if (upload.started) {
    fail_upload(400, "Firmware upload interrupted");
    upload = {};
  }
}
