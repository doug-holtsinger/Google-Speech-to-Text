#ifndef GOOGLE_CLOUD_STT_H
#define GOOGLE_CLOUD_STT_H

#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>

#include <ESP_I2S.h>

enum class STTAudioEncoding {
  LINEAR16, // 16-bit signed little-endian PCM
  MULAW,    // 8-bit mu-law PCM
  FLAC      // FLAC audio
};

enum class MicType {
  I2S_INMP441, // Standard Philips I2S mic (e.g., INMP441)
  PDM          // Pulse-Density Modulation mic (e.g., MP34DT01 / onboard PDM)
};

struct MicPinConfig {
  MicType micType = MicType::I2S_INMP441;
  int sckOrClkPin = 8; // BCLK for INMP441; PDM_CLK for PDM mic
  int wsOrDataPin = 9; // LRCLK/WS for INMP441; PDM_DATA for PDM mic
  int sdPin = 18;       // SD/DOUT for INMP441; unused (-1) for PDM mic
  int portNum = 0;      // I2S controller index (0 or 1)
};

struct STTConfig {
  String languageCode = "en-US";
  STTAudioEncoding audioEncoding = STTAudioEncoding::LINEAR16;
  int sampleRateHertz = 16000;
  String model = "default";
  bool enableAutomaticPunctuation = true;
};

struct STTResult {
  String transcript;
  float confidence = 0.0f;
  int httpStatus = 0;
  bool success = false;
};

class GoogleCloudSTT {
public:
  explicit GoogleCloudSTT(const char* apiKey);
  ~GoogleCloudSTT();

  // Recognition Configuration
  void setLanguage(const String& languageCode);
  void setAudioEncoding(STTAudioEncoding encoding);
  void setSampleRate(int sampleRateHertz);
  void setModel(const String& model);
  void setAutomaticPunctuation(bool enabled);

  /**
   * Initializes I2S RX for an INMP441 or PDM microphone at _config.sampleRateHertz.
   * Call before recordPushToTalk() or recognizePushToTalk().
   */
  bool beginMic(const MicPinConfig& micConfig);

  // Tears down I2S RX resources
  void endMic();

  /**
   * Records 16-bit mono PCM while buttonPin reads buttonActiveState.
   * Caller must free *outAudioBuffer using free() when done.
   *
   * @param buttonPin         GPIO connected to push-to-talk button
   * @param buttonActiveState LOW for INPUT_PULLUP active-low button, HIGH otherwise
   * @param maxSeconds        Safety cap on recording duration (e.g., 10)
   * @param outAudioBuffer    Receives allocated int16_t PCM byte buffer
   * @param outBytes          Receives recorded byte length
   * @return                  true if at least one audio chunk was captured
   */
  bool recordPushToTalk(int buttonPin,
                        int buttonActiveState,
                        uint32_t maxSeconds,
                        uint8_t** outAudioBuffer,
                        size_t* outBytes);

  /**
   * Convenience wrapper: records while button is held, sends to Speech-to-Text,
   * and releases the temporary PCM buffer automatically.
   */
  STTResult recognizePushToTalk(int buttonPin,
                                int buttonActiveState = LOW,
                                uint32_t maxSeconds = 10);

  /**
   * Sends raw audio bytes to Google Cloud Speech-to-Text v1 speech:recognize.
   */
  STTResult recognize(const uint8_t* audioData, size_t audioLen);

  String getLastError() const;

private:
  String _apiKey;
  STTConfig _config;
  String _lastError;

  bool _micInitialized = false;
  MicPinConfig _micConfig;

#if defined(ESP_PLATFORM) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0))
  i2s_chan_handle_t _rxHandle = nullptr;
#endif

  void* allocAudioMem(size_t bytes) const;
  void* reallocAudioMem(void* ptr, size_t bytes) const;
  size_t readMicSamples16(int16_t* dstSamples, size_t maxSamples);

  String encodingToString(STTAudioEncoding encoding) const;
  String escapeJsonString(const String& input) const;
  bool encodeBase64(const uint8_t* data, size_t len, String& outBase64);
  String buildRequestPayload(const String& base64Audio) const;
  bool parseResponse(const String& jsonResponse, STTResult& result);
};

#endif // GOOGLE_CLOUD_STT_H
