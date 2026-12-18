#include <Arduino.h>
#include <ESP_I2S.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include "Speech.h"
#include "ZoneGeometry.h"

// DORHEA ESP32-S3 Super Mini, PA1616S GPS, MAX98357A and Adafruit RGB NeoPixel #1312.
constexpr int gpsReceive = 1;
constexpr int gpsTransmit = 2;
constexpr int pixelData = 4;
constexpr int audioClock = 5;
constexpr int audioWordSelect = 6;
constexpr int audioData = 7;
constexpr uint32_t gpsBaud = 9600;
constexpr uint32_t sampleRate = speechSampleRate;
constexpr uint32_t fixTimeoutMs = 3000;
constexpr uint32_t benchFlashMs = 5000;
constexpr int16_t chimePeak = 10500;
constexpr int16_t speechGain = 160;
constexpr float metresPerFoot = 0.3048f;
constexpr float alertRange = 1000.0f * metresPerFoot;
constexpr size_t zoneCount = sizeof(zones) / sizeof(zones[0]);

constexpr const SpeedLimitClip *findSpeedLimitClip(uint8_t mph) {
  for (const auto &clip : speedLimitClips) {
    if (clip.mph == mph) return &clip;
  }
  return nullptr;
}

constexpr bool allLimitsHaveSpeech() {
  for (const auto &zone : zones) {
    if (!findSpeedLimitClip(zone.speedLimit)) return false;
  }
  return true;
}

static_assert(allLimitsHaveSpeech(), "Run generate-speech.ps1 for the new zone speed limits.");

I2SClass speaker;
QueueHandle_t audioQueue;
bool audioReady;
bool fixValid;
uint32_t fixTime;
uint32_t gpsBytes;
uint32_t rmcCount;
uint32_t blinkStart;
bool zoneActive;
uint32_t benchFlashStart;
bool benchFlashing;
bool alerted[zoneCount];
char nmeaLine[128];
size_t lineLength;

void setRedPixel(bool on) {
  static bool previous = false;
  if (on == previous) return;
  previous = on;
  rgbLedWriteOrdered(pixelData, LED_COLOR_ORDER_GRB, on ? 100 : 0, 0, 0);
}

int hexDigit(char digit) {
  if (digit >= '0' && digit <= '9') return digit - '0';
  if (digit >= 'A' && digit <= 'F') return digit - 'A' + 10;
  if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
  return -1;
}

bool parseNumber(const char *field, double &value) {
  char *end;
  value = strtod(field, &end);
  return end != field && *end == '\0' && isfinite(value);
}

bool parseCoordinate(const char *field, const char *hemisphere, bool latitude, int32_t &result) {
  const char positive = latitude ? 'N' : 'E';
  const char negative = latitude ? 'S' : 'W';
  if ((hemisphere[0] != positive && hemisphere[0] != negative) || hemisphere[1] != '\0') {
    return false;
  }

  double raw;
  if (!parseNumber(field, raw) || raw < 0 || raw > 18000) return false;
  const int degrees = static_cast<int>(raw / 100);
  const double minutes = raw - degrees * 100;
  const double decimal = degrees + minutes / 60;
  if (minutes >= 60 || decimal > (latitude ? 90 : 180)) return false;
  result = static_cast<int32_t>(lround((hemisphere[0] == negative ? -decimal : decimal) * 1e7));
  return true;
}

void playTone(float frequency, uint32_t durationMs) {
  constexpr size_t blockFrames = 128;
  constexpr float twoPi = 6.283185307f;
  int16_t samples[blockFrames * 2];
  const uint32_t frames = durationMs * sampleRate / 1000;
  for (uint32_t start = 0; start < frames;) {
    const uint32_t length = min<uint32_t>(blockFrames, frames - start);
    for (uint32_t i = 0; i < length; ++i) {
      const uint32_t frame = start + i;
      const float envelope = fminf(1.0f, min(frame, frames - frame - 1) / 160.0f);
      const int16_t sample = chimePeak * envelope * sinf(twoPi * frequency * frame / sampleRate);
      samples[2 * i] = sample;
      samples[2 * i + 1] = sample;
    }
    const size_t bytes = length * 2 * sizeof(int16_t);
    if (speaker.write(reinterpret_cast<uint8_t *>(samples), bytes) != bytes) return;
    start += length;
  }
}

void playSpeech(const int8_t *speech, uint32_t count) {
  constexpr size_t blockFrames = 128;
  int16_t samples[blockFrames * 2];
  for (uint32_t start = 0; start < count;) {
    const uint32_t length = min<uint32_t>(blockFrames, count - start);
    for (uint32_t i = 0; i < length; ++i) {
      const int16_t sample = speech[start + i] * speechGain;
      samples[2 * i] = sample;
      samples[2 * i + 1] = sample;
    }
    const size_t bytes = length * 2 * sizeof(int16_t);
    if (speaker.write(reinterpret_cast<uint8_t *>(samples), bytes) != bytes) return;
    start += length;
  }
}

void audioTask(void *) {
  uint8_t mph;
  for (;;) {
    if (xQueueReceive(audioQueue, &mph, portMAX_DELAY) != pdPASS) continue;
    playTone(1200, 120);
    playTone(1650, 170);
    playTone(0, 80);
    playSpeech(speedCameraAhead, sizeof(speedCameraAhead));
    if (const SpeedLimitClip *clip = findSpeedLimitClip(mph)) {
      playSpeech(clip->samples, clip->count);
      playTone(0, 80);
    }
  }
}

void checkZones(Coordinate position, double speedKnots, double course) {
  const LocalFrame frame(position);
  const bool movingWithCourse = speedKnots >= 2.0 && isfinite(course);
  const float radians = movingWithCourse ? course * (PI / 180.0f) : 0;
  const Offset heading = movingWithCourse ? Offset{sinf(radians), cosf(radians)} : Offset{0, 0};
  const float range = movingWithCourse ? alertRange : 0;
  bool approachingOrInside = false;
  int nearest = -1;
  float distance = INFINITY;
  for (size_t i = 0; i < zoneCount; ++i) {
    if (alerted[i] && !nearBounds(zones[i], frame, alertRange + 25.0f)) alerted[i] = false;
    const float entry = entryDistance(zones[i], frame, heading, range);
    if (!isfinite(entry)) continue;
    approachingOrInside = true;
    if (!alerted[i] && entry < distance) {
      distance = entry;
      nearest = static_cast<int>(i);
    }
  }

  if (nearest >= 0) {
    const uint8_t mph = zones[nearest].speedLimit;
    if (!audioReady || xQueueSend(audioQueue, &mph, 0) == pdPASS) {
      alerted[nearest] = true;
      Serial.printf("Zone %u, limit %u mph, entry %.0f ft ahead\n",
                    static_cast<unsigned>(zones[nearest].id),
                    static_cast<unsigned>(mph), distance / metresPerFoot);
    }
  }
  if (approachingOrInside && !zoneActive) blinkStart = millis();
  zoneActive = approachingOrInside;
}

void handleSentence(char *line) {
  char *checksum = strchr(line, '*');
  if (!checksum || strlen(checksum) != 3) return;
  const int high = hexDigit(checksum[1]);
  const int low = hexDigit(checksum[2]);
  if (high < 0 || low < 0) return;
  uint8_t value = 0;
  for (const char *c = line + 1; c < checksum; ++c) value ^= *c;
  if (value != ((high << 4) | low)) return;

  *checksum = '\0';
  char *field[9] = {line + 1};
  for (size_t i = 1; i < 9; ++i) {
    char *comma = strchr(field[i - 1], ',');
    if (!comma) return;
    *comma = '\0';
    field[i] = comma + 1;
  }
  if (strlen(field[0]) != 5 || strcmp(field[0] + 2, "RMC") != 0) return;
  char *courseEnd = strchr(field[8], ',');
  if (courseEnd) *courseEnd = '\0';
  ++rmcCount;

  Coordinate position;
  if (strcmp(field[2], "A") != 0 ||
      !parseCoordinate(field[3], field[4], true, position.latitude) ||
      !parseCoordinate(field[5], field[6], false, position.longitude)) {
    fixValid = false;
    zoneActive = false;
    return;
  }

  fixValid = true;
  fixTime = millis();
  double speed = 0;
  double course = NAN;
  if (!parseNumber(field[7], speed) || speed < 0) speed = 0;
  if (!parseNumber(field[8], course) || course < 0 || course > 360) course = NAN;
  checkZones(position, speed, course);
}

void readGps() {
  while (Serial1.available()) {
    const char c = Serial1.read();
    ++gpsBytes;
    if (c == '$') {
      nmeaLine[0] = c;
      lineLength = 1;
    } else if (lineLength && (c == '\r' || c == '\n')) {
      nmeaLine[lineLength] = '\0';
      handleSentence(nmeaLine);
      lineLength = 0;
    } else if (lineLength && lineLength < sizeof(nmeaLine) - 1) {
      nmeaLine[lineLength++] = c;
    } else {
      lineLength = 0;
    }
  }
}

void setup() {
  rgbLedWriteOrdered(pixelData, LED_COLOR_ORDER_GRB, 0, 0, 0);
  Serial.begin(115200);
  Serial1.setRxBufferSize(1024);
  Serial1.begin(gpsBaud, SERIAL_8N1, gpsReceive, gpsTransmit);
  speaker.setPins(audioClock, audioWordSelect, audioData);
  audioReady = speaker.begin(I2S_MODE_STD, sampleRate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  if (audioReady) {
    audioQueue = xQueueCreate(4, sizeof(uint8_t));
    audioReady = audioQueue && xTaskCreate(audioTask, "Pace audio", 4096, nullptr, 1, nullptr) == pdPASS;
  }
}

void loop() {
  readGps();
  const uint32_t now = millis();
  if (fixValid && now - fixTime > fixTimeoutMs) {
    fixValid = false;
    zoneActive = false;
  }

  if (benchFlashing && now - benchFlashStart >= benchFlashMs) benchFlashing = false;
  const uint32_t flashStart = benchFlashing ? benchFlashStart : blinkStart;
  setRedPixel((zoneActive || benchFlashing) && (now - flashStart) % 500 < 250);

  while (Serial.available()) {
    const int command = Serial.read();
    if (command == 't') {
      benchFlashStart = millis();
      benchFlashing = true;
      Serial.println("Bench LED: flashing red for 5 seconds");
      const uint8_t demoSpeed = zones[0].speedLimit;
      if (audioReady && xQueueSend(audioQueue, &demoSpeed, 0) == pdPASS) {
        Serial.printf("Bench audio: double chime, Speed camera ahead, speed limit %u mph\n",
                      static_cast<unsigned>(demoSpeed));
      } else {
        Serial.println("Bench audio unavailable or busy");
      }
    }
    if (command == 's') {
      Serial.printf("Pace: %u zones | GPS bytes=%lu | RMC=%lu | fix=%s | zone=%s | I2S=%s | LED test=%s\n",
                    static_cast<unsigned>(zoneCount), static_cast<unsigned long>(gpsBytes),
                    static_cast<unsigned long>(rmcCount),
                    fixValid ? "ready" : "waiting", zoneActive ? "active" : "clear",
                    audioReady ? "ready" : "failed", benchFlashing ? "running" : "idle");
    }
    if (command == 'r') {
      // Check both sides of the threshold and a stationary fix inside zone 1.
      const LocalFrame approach({341005000, -1182073300});
      const LocalFrame tooFar({341005000, -1182073600});
      const LocalFrame inside({341005000, -1182037000});
      const float toward = entryDistance(zones[0], approach, {1, 0}, alertRange);
      const bool farMiss = !isfinite(entryDistance(zones[0], tooFar, {1, 0}, alertRange));
      const bool awayMiss = !isfinite(entryDistance(zones[0], approach, {-1, 0}, alertRange));
      const bool insideHit = entryDistance(zones[0], inside, {0, 0}, 0) == 0;
      const bool passed = zones[0].id == 1 && toward / metresPerFoot > 990 &&
                          toward <= alertRange && farMiss && awayMiss && insideHit;
      Serial.printf("Figueroa replay: %s | entry %.0f ft | beyond threshold %s | heading away %s | inside %s\n",
                    passed ? "PASS" : "FAIL", toward / metresPerFoot,
                    farMiss ? "miss" : "hit", awayMiss ? "miss" : "hit", insideHit ? "hit" : "miss");
    }
  }
  delay(2);
}
