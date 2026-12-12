#include "GoogleCloudSTT.h"
#include "mbedtls/base64.h"
#include <stdlib.h>

static const char* STT_ENDPOINT = "https://speech.googleapis.com/v1/speech:recognize?key=";

GoogleCloudSTT::GoogleCloudSTT(const char* apiKey) : _apiKey(apiKey) {}

GoogleCloudSTT::~GoogleCloudSTT() {
  endMic();
}

void GoogleCloudSTT::setLanguage(const String& languageCode) {
  _config.languageCode = languageCode;
}

void GoogleCloudSTT::setAudioEncoding(STTAudioEncoding encoding) {
  _config.audioEncoding = encoding;
}

void GoogleCloudSTT::setSampleRate(int sampleRateHertz) {
  _config.sampleRateHertz = sampleRateHertz;
}

void GoogleCloudSTT::setModel(const String& model) {
  _config.model = model;
}

void GoogleCloudSTT::setAutomaticPunctuation(bool enabled) {
  _config.enableAutomaticPunctuation = enabled;
}

String GoogleCloudSTT::getLastError() const {
  return _lastError;
}

void* GoogleCloudSTT::allocAudioMem(size_t bytes) const {
  if (psramFound()) {
    void* p = ps_malloc(bytes);
    if (p != nullptr) return p;
  }
  return malloc(bytes);
}

void* GoogleCloudSTT::reallocAudioMem(void* ptr, size_t bytes) const {
  if (psramFound()) {
    void* p = ps_realloc(ptr, bytes);
    if (p != nullptr) return p;
  }
  return realloc(ptr, bytes);
}

bool GoogleCloudSTT::beginMic(const MicPinConfig& micConfig) {
  endMic();
  _micConfig = micConfig;
  _lastError = "";

#if defined(ESP_PLATFORM) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0))
  i2s_chan_config_t chanCfg = I2S_CHANNEL_DEFAULT_CONFIG(
      (i2s_port_t)_micConfig.portNum, I2S_ROLE_MASTER);
  chanCfg.dma_desc_num = 6;
  chanCfg.dma_frame_num = 256;

  esp_err_t err = i2s_new_channel(&chanCfg, nullptr, &_rxHandle);
  if (err != ESP_OK) {
    _lastError = "i2s_new_channel failed: " + String(esp_err_to_name(err));
    return false;
  }

  if (_micConfig.micType == MicType::I2S_INMP441) {
    // INMP441 outputs 24-bit left-aligned data inside a 32-bit slot.
    // Reading 32-bit slots and shifting right by 16 preserves full 16-bit dynamic range.
    i2s_std_config_t stdCfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG((uint32_t)_config.sampleRateHertz),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = (gpio_num_t)_micConfig.sckOrClkPin,
            .ws = (gpio_num_t)_micConfig.wsOrDataPin,
            .dout = I2S_GPIO_UNUSED,
            .din = (gpio_num_t)_micConfig.sdPin,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    stdCfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT; // Matches L/R tied to GND

    err = i2s_channel_init_std_mode(_rxHandle, &stdCfg);
    if (err != ESP_OK) {
      _lastError = "i2s_channel_init_std_mode failed: " + String(esp_err_to_name(err));
      i2s_del_channel(_rxHandle);
      _rxHandle = nullptr;
      return false;
    }
  } else {
    // PDM RX mode decodes the PDM bitstream into 16-bit PCM samples
    i2s_pdm_rx_config_t pdmCfg = {
        .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG((uint32_t)_config.sampleRateHertz),
        .slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .clk = (gpio_num_t)_micConfig.sckOrClkPin,
            .din = (gpio_num_t)_micConfig.wsOrDataPin,
            .invert_flags = {
                .clk_inv = false,
            },
        },
    };
    pdmCfg.slot_cfg.slot_mask = I2S_PDM_SLOT_LEFT;

    err = i2s_channel_init_pdm_rx_mode(_rxHandle, &pdmCfg);
    if (err != ESP_OK) {
      _lastError = "i2s_channel_init_pdm_rx_mode failed: " + String(esp_err_to_name(err));
      i2s_del_channel(_rxHandle);
      _rxHandle = nullptr;
      return false;
    }
  }

  err = i2s_channel_enable(_rxHandle);
  if (err != ESP_OK) {
    _lastError = "i2s_channel_enable failed: " + String(esp_err_to_name(err));
    i2s_del_channel(_rxHandle);
    _rxHandle = nullptr;
    return false;
  }

  _micInitialized = true;
  return true;
#else
  _lastError = "I2S microphone support requires ESP-IDF 5.x (ESP32 Arduino core 3.x)";
  return false;
#endif
}

void GoogleCloudSTT::endMic() {
#if defined(ESP_PLATFORM) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0))
  if (_rxHandle != nullptr) {
    i2s_channel_disable(_rxHandle);
    i2s_del_channel(_rxHandle);
    _rxHandle = nullptr;
  }
#endif
  _micInitialized = false;
}

size_t GoogleCloudSTT::readMicSamples16(int16_t* dstSamples, size_t maxSamples) {
#if defined(ESP_PLATFORM) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0))
  if (!_micInitialized || _rxHandle == nullptr || dstSamples == nullptr || maxSamples == 0) {
    return 0;
  }

  if (_micConfig.micType == MicType::I2S_INMP441) {
    int32_t raw32[256];
    size_t chunk = min(maxSamples, (size_t)256);
    size_t bytesRead = 0;
    if (i2s_channel_read(_rxHandle, raw32, chunk * sizeof(int32_t), &bytesRead, pdMS_TO_TICKS(200)) != ESP_OK) {
      return 0;
    }
    size_t samplesGot = bytesRead / sizeof(int32_t);
    for (size_t i = 0; i < samplesGot; i++) {
      // Shift 24-bit MSB-aligned audio in 32-bit word down to signed 16-bit PCM
      dstSamples[i] = (int16_t)(raw32[i] >> 16);
    }
    return samplesGot;
  } else {
    size_t bytesRead = 0;
    if (i2s_channel_read(_rxHandle, dstSamples, maxSamples * sizeof(int16_t), &bytesRead, pdMS_TO_TICKS(200)) != ESP_OK) {
      return 0;
    }
    return bytesRead / sizeof(int16_t);
  }
#else
  (void)dstSamples;
  (void)maxSamples;
  return 0;
#endif
}

bool GoogleCloudSTT::recordPushToTalk(int buttonPin,
                                      int buttonActiveState,
                                      uint32_t maxSeconds,
                                      uint8_t** outAudioBuffer,
                                      size_t* outBytes) {
  *outAudioBuffer = nullptr;
  *outBytes = 0;
  _lastError = "";

  if (!_micInitialized) {
    _lastError = "Microphone not initialized; call beginMic() first";
    return false;
  }

  // Wait for button press (caller configures pinMode)
  while (digitalRead(buttonPin) != buttonActiveState) {
    delay(10);
  }
  delay(25); // Basic debounce
  if (digitalRead(buttonPin) != buttonActiveState) {
    _lastError = "Button bounce; no sustained press";
    return false;
  }

  const size_t bytesPerSample = sizeof(int16_t);
  const size_t maxBytes = (size_t)_config.sampleRateHertz * bytesPerSample * maxSeconds;
  const size_t growStep = (size_t)_config.sampleRateHertz * bytesPerSample * 2; // ~2s chunks

  size_t capacity = growStep;
  uint8_t* buf = (uint8_t*)allocAudioMem(capacity);
  if (buf == nullptr) {
    _lastError = "Failed to allocate initial recording buffer";
    return false;
  }

  size_t usedBytes = 0;
  int16_t chunkSamples[256];
  uint32_t startMs = millis();

  while (digitalRead(buttonPin) == buttonActiveState) {
    if ((millis() - startMs) >= (maxSeconds * 1000UL) || usedBytes >= maxBytes) {
      break;
    }

    size_t roomBytes = min(capacity - usedBytes, maxBytes - usedBytes);
    if (roomBytes < sizeof(int16_t)) {
      if (capacity >= maxBytes) break;
      size_t nextCap = min(capacity + growStep, maxBytes);
      uint8_t* grown = (uint8_t*)reallocAudioMem(buf, nextCap);
      if (grown == nullptr) {
        _lastError = "Out of memory while extending recording buffer";
        free(buf);
        return false;
      }
      buf = grown;
      capacity = nextCap;
      roomBytes = capacity - usedBytes;
    }

    size_t wantSamples = min((size_t)256, roomBytes / sizeof(int16_t));
    size_t gotSamples = readMicSamples16(chunkSamples, wantSamples);
    if (gotSamples > 0) {
      size_t gotBytes = gotSamples * sizeof(int16_t);
      memcpy(buf + usedBytes, chunkSamples, gotBytes);
      usedBytes += gotBytes;
    }
  }

  // Wait briefly for release debounce
  delay(25);

  if (usedBytes == 0) {
    free(buf);
    _lastError = "No audio samples recorded";
    return false;
  }

  *outAudioBuffer = buf;
  *outBytes = usedBytes;
  return true;
}

STTResult GoogleCloudSTT::recognizePushToTalk(int buttonPin,
                                              int buttonActiveState,
                                              uint32_t maxSeconds) {
  STTResult res;
  uint8_t* audioBuf = nullptr;
  size_t audioLen = 0;

  if (!recordPushToTalk(buttonPin, buttonActiveState, maxSeconds, &audioBuf, &audioLen)) {
    res.httpStatus = -10;
    return res;
  }

  res = recognize(audioBuf, audioLen);
  free(audioBuf);
  return res;
}

String GoogleCloudSTT::encodingToString(STTAudioEncoding encoding) const {
  switch (encoding) {
    case STTAudioEncoding::LINEAR16: return "LINEAR16";
    case STTAudioEncoding::MULAW:    return "MULAW";
    case STTAudioEncoding::FLAC:     return "FLAC";
    default:                         return "LINEAR16";
  }
}

String GoogleCloudSTT::escapeJsonString(const String& input) const {
  String escaped;
  escaped.reserve(input.length() + 16);
  for (size_t i = 0; i < input.length(); i++) {
    char c = input[i];
    switch (c) {
      case '\"': escaped += "\\\""; break;
      case '\\': escaped += "\\\\"; break;
      case '\b': escaped += "\\b";  break;
      case '\f': escaped += "\\f";  break;
      case '\n': escaped += "\\n";  break;
      case '\r': escaped += "\\r";  break;
      case '\t': escaped += "\\t";  break;
      default:   escaped += c;      break;
    }
  }
  return escaped;
}

bool GoogleCloudSTT::encodeBase64(const uint8_t* data, size_t len, String& outBase64) {
  size_t requiredLen = 0;
  mbedtls_base64_encode(nullptr, 0, &requiredLen, data, len);

  if (requiredLen == 0) {
    _lastError = "Base64 length calculation failed";
    return false;
  }

  char* b64Buf = (char*)allocAudioMem(requiredLen + 1);
  if (b64Buf == nullptr) {
    _lastError = "Out of memory allocating Base64 buffer (" + String(requiredLen) + " bytes)";
    return false;
  }

  size_t actualLen = 0;
  int ret = mbedtls_base64_encode((unsigned char*)b64Buf, requiredLen, &actualLen, data, len);
  if (ret != 0) {
    free(b64Buf);
    _lastError = "mbedtls_base64_encode failed with code " + String(ret);
    return false;
  }

  b64Buf[actualLen] = '\0';
  outBase64 = String(b64Buf);
  free(b64Buf);
  return true;
}

String GoogleCloudSTT::buildRequestPayload(const String& base64Audio) const {
  String json = "{";
  json += "\"config\":{";
  json += "\"encoding\":\"" + encodingToString(_config.audioEncoding) + "\",";
  json += "\"sampleRateHertz\":" + String(_config.sampleRateHertz) + ",";
  json += "\"languageCode\":\"" + escapeJsonString(_config.languageCode) + "\",";
  json += "\"enableAutomaticPunctuation\":" + String(_config.enableAutomaticPunctuation ? "true" : "false");
  if (_config.model.length() > 0 && _config.model != "default") {
    json += ",\"model\":\"" + escapeJsonString(_config.model) + "\"";
  }
  json += "},";
  json += "\"audio\":{";
  json += "\"content\":\"" + base64Audio + "\"";
  json += "}}";
  return json;
}

bool GoogleCloudSTT::parseResponse(const String& jsonResponse, STTResult& result) {
  const String transcriptKey = "\"transcript\":";
  int keyPos = jsonResponse.indexOf(transcriptKey);
  if (keyPos < 0) {
    result.transcript = "";
    result.confidence = 0.0f;
    result.success = true;
    return true;
  }

  int startQuote = jsonResponse.indexOf('\"', keyPos + transcriptKey.length());
  if (startQuote < 0) {
    _lastError = "Malformed transcript field in response";
    return false;
  }

  String parsed;
  bool escaping = false;
  int i = startQuote + 1;
  while (i < (int)jsonResponse.length()) {
    char c = jsonResponse[i];
    if (escaping) {
      switch (c) {
        case '\"': parsed += '\"'; break;
        case '\\': parsed += '\\'; break;
        case 'n':  parsed += '\n'; break;
        case 'r':  parsed += '\r'; break;
        case 't':  parsed += '\t'; break;
        default:   parsed += c;    break;
      }
      escaping = false;
    } else if (c == '\\') {
      escaping = true;
    } else if (c == '\"') {
      break;
    } else {
      parsed += c;
    }
    i++;
  }

  result.transcript = parsed;
  result.success = true;

  const String confKey = "\"confidence\":";
  int confPos = jsonResponse.indexOf(confKey, i);
  if (confPos >= 0) {
    int numStart = confPos + confKey.length();
    while (numStart < (int)jsonResponse.length() && (jsonResponse[numStart] == ' ' || jsonResponse[numStart] == ':')) {
      numStart++;
    }
    result.confidence = jsonResponse.substring(numStart).toFloat();
  }

  return true;
}

STTResult GoogleCloudSTT::recognize(const uint8_t* audioData, size_t audioLen) {
  STTResult result;
  _lastError = "";

  if (_apiKey.isEmpty()) {
    _lastError = "API key is empty";
    result.httpStatus = -1;
    return result;
  }

  if (audioData == nullptr || audioLen == 0) {
    _lastError = "Audio buffer is empty";
    result.httpStatus = -2;
    return result;
  }

  String base64Audio;
  if (!encodeBase64(audioData, audioLen, base64Audio)) {
    result.httpStatus = -3;
    return result;
  }

  String payload = buildRequestPayload(base64Audio);
  base64Audio = "";

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String url = String(STT_ENDPOINT) + _apiKey;

  if (!http.begin(client, url)) {
    _lastError = "Failed to initialize HTTPS connection";
    result.httpStatus = -4;
    return result;
  }

  http.addHeader("Content-Type", "application/json");
  http.setTimeout(15000);

  int httpCode = http.POST(payload);
  result.httpStatus = httpCode;

  if (httpCode != HTTP_CODE_OK) {
    _lastError = "HTTP " + String(httpCode) + ": " + http.getString();
    http.end();
    return result;
  }

  String response = http.getString();
  http.end();

  if (!parseResponse(response, result)) {
    result.success = false;
    result.httpStatus = -5;
  }

  return result;
}
