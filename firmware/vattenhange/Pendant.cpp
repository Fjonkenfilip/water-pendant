#include <Arduino.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <esp_random.h>
#include <esp_sleep.h>
#include <esp_sntp.h>
#include <time.h>
#include "Config.h"

namespace {
constexpr int addPin = D0;
constexpr int undoPin = D1;
constexpr int ledPin = D3;
constexpr uint64_t wakePins = (1ULL << addPin) | (1ULL << undoPin);
constexpr time_t earliestTime = 1704067200;  // 2024-01-01 UTC.
constexpr unsigned clockSyncSeconds = 6 * 60 * 60;
constexpr size_t queueCapacity = 96;
constexpr size_t batchCapacity = 32;
using Uuid = std::array<uint8_t, 16>;
constexpr Uuid noTarget{};

struct Event {
  Uuid id;
  Uuid target;
  int64_t recordedAt;
};

struct Queue {
  size_t count;
  Uuid undoTarget;
  Event events[queueCapacity];
};

enum class Sync { idle, running, accepted, failed };
enum class Feedback { none, added, undone, error };

struct Button {
  int pin;
  bool raw = false;
  bool pressed = false;
  uint32_t changedAt = 0;

  bool update(uint32_t now) {
    const bool down = digitalRead(pin) == LOW;
    if (down != raw) {
      raw = down;
      changedAt = now;
    }
    if (raw == pressed || now - changedAt < 30) return false;
    pressed = raw;
    return pressed;
  }

  bool active() const { return raw || pressed; }
};

Preferences storage;
Queue queue{};
Queue updatedQueue{};
bool storageReady = false;
bool buttonWakeReady = false;
Event batch[batchCapacity];
size_t batchCount = 0;
std::atomic<Sync> syncState{Sync::idle};
RTC_DATA_ATTR time_t nextAttempt = 0;
RTC_DATA_ATTR bool coolingDown = false;
Button addButton{addPin};
Button undoButton{undoPin};
bool undoHandled = false;
uint32_t undoStarted = 0;
Feedback feedback = Feedback::none;
uint32_t feedbackStarted = 0;

void show(Feedback signal) {
  feedback = signal;
  feedbackStarted = millis();
}

void updateLed(uint32_t now) {
  const uint32_t elapsed = now - feedbackStarted;
  bool lit = false;
  switch (feedback) {
    case Feedback::none: break;
    case Feedback::added:
      lit = elapsed < 120;
      if (!lit) feedback = Feedback::none;
      break;
    case Feedback::undone:
      lit = elapsed < 100 || (elapsed >= 200 && elapsed < 300);
      if (elapsed >= 300) feedback = Feedback::none;
      break;
    case Feedback::error:
      lit = elapsed < 750;
      if (!lit) feedback = Feedback::none;
      break;
  }
  digitalWrite(ledPin, lit ? HIGH : LOW);
}

Uuid makeEventId() {
  Uuid bytes;
  esp_fill_random(bytes.data(), bytes.size());
  bytes[6] = (bytes[6] & 15) | 64;
  bytes[8] = (bytes[8] & 63) | 128;
  return bytes;
}

void printId(const Uuid& bytes, char (&id)[37]) {
  snprintf(id, sizeof(id),
    "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
    bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
    bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
}

size_t queueBytes(const Queue& value) {
  return offsetof(Queue, events) + value.count * sizeof(Event);
}

bool commitQueue() {
  const size_t bytes = queueBytes(updatedQueue);
  if (storage.putBytes("queue_v1", &updatedQueue, bytes) != bytes) {
    Serial.println("Kunde inte spara kön");
    return false;
  }
  queue = updatedQueue;
  return true;
}

void record(bool undo) {
  // Reserve one place for an undo even if the offline queue fills up.
  const size_t limit = undo ? queueCapacity : queueCapacity - 1;
  if (!storageReady || queue.count >= limit || (undo && queue.undoTarget == noTarget)) {
    show(Feedback::error);
    return;
  }

  updatedQueue = queue;
  Event& event = updatedQueue.events[updatedQueue.count++];
  event.id = makeEventId();
  const time_t now = time(nullptr);
  event.recordedAt = now >= earliestTime ? now : 0;
  if (undo) {
    event.target = queue.undoTarget;
    updatedQueue.undoTarget = noTarget;
  } else {
    event.target = noTarget;
    updatedQueue.undoTarget = event.id;
  }
  const bool saved = commitQueue();
  show(saved ? (undo ? Feedback::undone : Feedback::added) : Feedback::error);
  if (saved) {
    if (!coolingDown) nextAttempt = 0;
    Serial.printf("Sparad %s (%u i kön)\n", undo ? "ångring" : "liter", unsigned(queue.count));
  }
}

bool connectAndSend() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(wifiName, wifiPassword);
  const uint32_t wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 7000) delay(25);
  if (WiFi.status() != WL_CONNECTED) return false;

  configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
  const uint32_t clockStart = millis();
  const uint32_t clockTimeout = time(nullptr) < earliestTime ? 5000 : 1000;
  while (sntp_get_sync_status() != SNTP_SYNC_STATUS_COMPLETED
      && millis() - clockStart < clockTimeout) delay(25);
  if (time(nullptr) < earliestTime) return false;
  Serial.println("Klockan är inställd");
  if (batchCount == 0) return true;

  String payload = "[";
  payload.reserve(batchCount * 134 + 2);
  for (size_t i = 0; i < batchCount; ++i) {
    if (i) payload += ',';
    const Event& event = batch[i];
    char id[37];
    printId(event.id, id);
    char target[40] = "null";
    char timestamp[24] = "null";
    if (event.target != noTarget) {
      char targetId[37];
      printId(event.target, targetId);
      snprintf(target, sizeof(target), "\"%s\"", targetId);
    }
    if (event.recordedAt) snprintf(timestamp, sizeof(timestamp), "%lld", (long long)event.recordedAt);
    char entry[160];
    snprintf(entry, sizeof(entry), "{\"id\":\"%s\",\"target_id\":%s,\"recorded_at\":%s}",
      id, target, timestamp);
    payload += entry;
  }
  payload += ']';

  WiFiClientSecure client;
  client.setCACert(rootCertificate);
  client.setHandshakeTimeout(4);
  HTTPClient http;
  http.setConnectTimeout(4000);
  http.setTimeout(4000);
  if (!http.begin(client, ingestUrl)) return false;
  http.addHeader("Authorization", String("Bearer ") + deviceToken);
  http.addHeader("Content-Type", "application/json");
  const int status = http.POST(payload);
  const String expected = String("{\"received\":") + unsigned(batchCount) + "}";
  const bool accepted = status == 200 && http.getString() == expected;
  http.end();
  Serial.printf("Vercel HTTP %d\n", status);
  return accepted;
}

void syncTask(void*) {
  const bool accepted = connectAndSend();
  WiFi.mode(WIFI_OFF);
  syncState.store(accepted ? Sync::accepted : Sync::failed);
  vTaskDelete(nullptr);
}

void startSync() {
  batchCount = min(queue.count, batchCapacity);
  memcpy(batch, queue.events, batchCount * sizeof(Event));
  syncState.store(Sync::running);
  if (xTaskCreate(syncTask, "sync", 12 * 1024, nullptr, 1, nullptr) != pdPASS) {
    syncState.store(Sync::failed);
  }
}

void finishSync(Sync result) {
  bool accepted = result == Sync::accepted;
  if (accepted && batchCount) {
    updatedQueue = queue;
    updatedQueue.count -= batchCount;
    memmove(updatedQueue.events, updatedQueue.events + batchCount, updatedQueue.count * sizeof(Event));
    accepted = commitQueue();
  }
  coolingDown = !accepted;
  nextAttempt = time(nullptr) + (accepted ? (queue.count ? 0 : clockSyncSeconds) : retrySeconds);
  syncState.store(Sync::idle);
}
}  // namespace

void setup() {
  Serial.begin(115200);
  pinMode(addPin, INPUT);
  pinMode(undoPin, INPUT);
  pinMode(ledPin, OUTPUT);
  const uint64_t woke = esp_sleep_get_ext1_wakeup_status();
  WiFi.persistent(false);
  storageReady = storage.begin("vatten", false);
  if (storageReady && storage.isKey("queue_v1")) {
    const size_t bytes = storage.getBytesLength("queue_v1");
    storageReady = bytes >= offsetof(Queue, events) && bytes <= sizeof(queue)
      && storage.getBytes("queue_v1", &queue, bytes) == bytes
      && queue.count <= queueCapacity && bytes == queueBytes(queue);
  }
  if (!storageReady) show(Feedback::error);
  if (woke & (1ULL << addPin)) {
    addButton.raw = addButton.pressed = true;
    record(false);
  }
  buttonWakeReady = esp_sleep_enable_ext1_wakeup_io(wakePins, ESP_EXT1_WAKEUP_ANY_LOW) == ESP_OK;
  if (!buttonWakeReady) Serial.println("Knappväckning kunde inte aktiveras");
}

void loop() {
  const uint32_t now = millis();
  if (addButton.update(now)) record(false);
  if (undoButton.update(now)) {
    undoStarted = now;
    undoHandled = false;
  }
  if (undoButton.raw && undoButton.pressed && !undoHandled && now - undoStarted >= 700) {
    undoHandled = true;
    record(true);
  }
  updateLed(millis());

  const Sync result = syncState.load();
  if (result == Sync::accepted || result == Sync::failed) finishSync(result);
  const time_t wallTime = time(nullptr);
  if (storageReady && syncState.load() == Sync::idle) {
    if (wallTime >= nextAttempt) {
      startSync();
    } else if (buttonWakeReady && !addButton.active() && !undoButton.active() && feedback == Feedback::none
        && millis() >= 200 && digitalRead(addPin) == HIGH && digitalRead(undoPin) == HIGH) {
      esp_sleep_enable_timer_wakeup(uint64_t(nextAttempt - wallTime) * 1000000ULL);
      esp_deep_sleep_start();
    }
  }
  delay(5);
}
