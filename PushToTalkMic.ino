#include <WiFi.h>
#include <GoogleCloudSTT.h>

const char* WIFI_SSID     = "WIFI_SSID_GOES_HERE";
const char* WIFI_PASSWORD = "WIFI_PASSWORD_GOES_HERE";
const char* GCP_API_KEY   = "API_KEY_GOES_HERE";

const int PTT_BUTTON_PIN = 0; // Active-LOW push-to-talk button (e.g., BOOT button or GPIO to GND)

GoogleCloudSTT stt(GCP_API_KEY);

void setup() {
  Serial.begin(115200);
  delay(500);
  pinMode(PTT_BUTTON_PIN, INPUT_PULLUP);

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nConnected.");

  stt.setLanguage("en-US");
  stt.setAudioEncoding(STTAudioEncoding::LINEAR16);
  stt.setSampleRate(16000);
  stt.setAutomaticPunctuation(true);

  // Default is INMP441
  MicPinConfig micCfg;
  // Option A: INMP441 I2S microphone (VDD -> 3.3V, GND -> GND, L/R -> GND)
  //micCfg.micType = MicType::I2S_INMP441;
  //micCfg.sckOrClkPin = 14; // BCLK / SCK
  //micCfg.wsOrDataPin = 15; // LRCLK / WS
  //micCfg.sdPin = 32;       // SD / DOUT
  //micCfg.portNum = 0;

  // Option B: PDM microphone (uncomment and set CLK/DATA pins)
  // micCfg.micType = MicType::PDM;
  // micCfg.sckOrClkPin = 42; // PDM CLK
  // micCfg.wsOrDataPin = 41; // PDM DATA
  // micCfg.sdPin = -1;

  if (!stt.beginMic(micCfg)) {
    Serial.printf("Mic init failed: %s\n", stt.getLastError().c_str());
    while (true) delay(1000);
  }

  Serial.println("Hold the push-to-talk button to speak (up to 10s)...");
}

void loop() {
  if (digitalRead(PTT_BUTTON_PIN) == LOW) {
    Serial.println("Recording...");
    STTResult res = stt.recognizePushToTalk(PTT_BUTTON_PIN, LOW, 10);
    Serial.println("Done recording. Recognizing...");

    if (res.success) {
      Serial.printf("Transcript: \"%s\" (confidence: %.2f)\n",
                    res.transcript.c_str(), res.confidence);
    } else {
      Serial.printf("Error (%d): %s\n", res.httpStatus, stt.getLastError().c_str());
    }

    Serial.println("Ready for next push-to-talk.");
  }
  delay(20);
}
