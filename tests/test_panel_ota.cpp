#include <array>
#include <cstring>
#include <string>

#include <Arduino.h>
#include <Update.h>
#include <WebServer.h>
#include <esp_app_desc.h>
#include <esp_app_format.h>

#include "framework.h"
#include "../panel-fw/src/panel_update.h"
#include "../panel-fw/src/ui.h"

bool g_wifi_connected = false;
char g_wifi_ip[16] = "192.0.2.10";

namespace {
std::string session_code;
int screen_progress = -1;

constexpr size_t kDescriptionOffset = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
using App = std::array<uint8_t, 640>;

App app_image(uint16_t chip = ESP_CHIP_ID_ESP32S3) {
  App image{};
  esp_image_header_t header{};
  header.magic = ESP_IMAGE_HEADER_MAGIC;
  header.chip_id = chip;
  esp_app_desc_t description{};
  description.magic_word = ESP_APP_DESC_MAGIC_WORD;
  std::memcpy(image.data(), &header, sizeof(header));
  std::memcpy(image.data() + kDescriptionOffset, &description, sizeof(description));
  return image;
}

void chunk(WebServer &server, HTTPUploadStatus status, const uint8_t *data = nullptr,
           size_t size = 0) {
  server.packet.status = status;
  server.packet.currentSize = size;
  if (data) std::memcpy(server.packet.buf, data, size);
  server.receive_chunk();
}

int post(const std::string &key, const std::string &size, const App &image,
         size_t bytes, HTTPUploadStatus last = UPLOAD_FILE_END) {
  auto &server = *WebServer::instance;
  server.response = 0;
  server.headers = {{"X-Panel-Key", key}, {"X-Firmware-Size", size}};
  server.next_client = [&] {
    chunk(server, UPLOAD_FILE_START);
    if (bytes) chunk(server, UPLOAD_FILE_WRITE, image.data(), bytes);
    chunk(server, last);
    server.finish_request();
  };
  panel_update_loop(true);
  return server.response;
}
}  // namespace

void update_screen_session(const char *, const char *code) { session_code = code; }
void update_screen_progress(int percent, const char *, bool) { screen_progress = percent; }

TEST(panel_ota_checks_session_and_image_and_only_reboots_after_verification) {
  auto &server = *WebServer::instance;
  panel_update_loop(true);
  CHECK(!server.listening);
  g_wifi_connected = true;
  panel_update_loop(true);
  CHECK(server.listening);
  constexpr size_t kCodeOffset = sizeof("Password: ") - 1;
  constexpr size_t kLabelSize = kCodeOffset + 16;
  CHECK_EQ(session_code.size(), kLabelSize);
  if (session_code.size() != kLabelSize) return;
  const std::string first_key = session_code.substr(kCodeOffset);
  ota_test_now = 180000;
  panel_update_loop(true);
  CHECK(!server.listening);
  CHECK(session_code.empty());
  panel_update_loop(true);
  CHECK(!server.listening);
  panel_update_loop(false);
  panel_update_loop(true);
  CHECK(server.listening);
  CHECK(server.receive_chunk && server.finish_request);
  CHECK_EQ(session_code.size(), kLabelSize);
  if (!server.receive_chunk || !server.finish_request || session_code.size() != kLabelSize) return;
  const std::string key = session_code.substr(kCodeOffset);
  CHECK(key != first_key);

  const auto image = app_image();
  const auto size = std::to_string(image.size());
  CHECK_EQ(post(first_key, size, image, 0), 403);
  CHECK_EQ(post(key, size + "x", image, 0), 400);
  CHECK_EQ(post(key, "6553601", image, 0), 400);
  CHECK_EQ(Update.begins, 0);
  CHECK_EQ(ESP.restarts, 0);

  CHECK_EQ(post(key, size, app_image(0), image.size()), 400);
  CHECK_EQ(Update.written, 0);
  CHECK_EQ(Update.aborts, 1);
  CHECK_EQ(post(key, size, image, image.size() - 1), 400);
  CHECK_EQ(post(key, size, image, 0, UPLOAD_FILE_ABORTED), 400);
  CHECK_EQ(Update.aborts, 3);
  CHECK_EQ(Update.ends, 0);

  Update.verify = false;
  CHECK_EQ(post(key, size, image, image.size()), 400);
  CHECK_EQ(Update.ends, 1);
  ota_test_now += 700;
  panel_update_loop(true);
  CHECK_EQ(ESP.restarts, 0);

  Update.verify = true;
  CHECK_EQ(post(key, size, image, image.size()), 200);
  CHECK_EQ(Update.ends, 2);
  CHECK_EQ(screen_progress, 100);
  CHECK(session_code.empty());
  CHECK_EQ(ESP.restarts, 0);
  ota_test_now += 699;
  panel_update_loop(true);
  CHECK_EQ(ESP.restarts, 0);
  ++ota_test_now;
  panel_update_loop(true);
  CHECK_EQ(ESP.restarts, 1);
}
