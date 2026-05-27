#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <driver/i2s.h>

/* ================== CONFIGURATION ================== */
const char* ssid = "YOUR_WIFI_SSID";
const char* password = "YOUR_WIFI_PASSWORD";
const char* api_key = "YOUR_ASSEMBLYAI_API_KEY"; 

/* ================== PINS ================== */
#define I2S_SCK 5   
#define I2S_WS  6   
#define I2S_SD  43  
#define TOUCH_PIN 4   // D3 (GPIO 4)

/* ================== SETTINGS ================== */
#define SAMPLE_RATE 16000

// ⚠️ LIMIT: 7 Seconds is ~224KB. This is the absolute max for standard RAM.
#define MAX_RECORD_SECONDS 5  

#define WAV_HEADER_SIZE 44
#define BUFFER_SIZE 512

// Calculate exact file size needed for 7 seconds
#define MAX_FILE_SIZE ((SAMPLE_RATE * 2 * MAX_RECORD_SECONDS) + WAV_HEADER_SIZE + 1024)

/* ================== I2S CONFIG ================== */
i2s_config_t i2s_config = {
  .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
  .sample_rate = SAMPLE_RATE,
  .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
  .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT, 
  .communication_format = I2S_COMM_FORMAT_STAND_I2S,
  .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
  .dma_buf_count = 8,
  .dma_buf_len = BUFFER_SIZE,
  .use_apll = false,
  .tx_desc_auto_clear = false,
  .fixed_mclk = 0
};

i2s_pin_config_t pin_config = {
  .bck_io_num = I2S_SCK,
  .ws_io_num = I2S_WS,
  .data_out_num = -1,
  .data_in_num = I2S_SD
};

void writeWavHeader(uint8_t* buffer, int pcmSize) {
  int fileSize = pcmSize + WAV_HEADER_SIZE - 8;
  int byteRate = SAMPLE_RATE * 2;
  memcpy(buffer, "RIFF", 4);
  *(uint32_t*)(buffer + 4) = fileSize;
  memcpy(buffer + 8, "WAVEfmt ", 8);
  *(uint32_t*)(buffer + 16) = 16;
  *(uint16_t*)(buffer + 20) = 1;
  *(uint16_t*)(buffer + 22) = 1;
  *(uint32_t*)(buffer + 24) = SAMPLE_RATE;
  *(uint32_t*)(buffer + 28) = byteRate;
  *(uint16_t*)(buffer + 32) = 2;   
  *(uint16_t*)(buffer + 34) = 16;  
  memcpy(buffer + 36, "data", 4);
  *(uint32_t*)(buffer + 40) = pcmSize;
}

void setup() {
  Serial.begin(115200);
  pinMode(TOUCH_PIN, INPUT); 
  
  delay(3000);
  Serial.println("\n=== TOUCH PENDANT (7s Auto-Stop) ===");

  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500); Serial.print(".");
  }
  Serial.println("\n✓ WiFi Connected");

  i2s_driver_install(I2S_NUM_0, &i2s_config, 0, NULL);
  i2s_set_pin(I2S_NUM_0, &pin_config);
  Serial.println("✓ Ready. Tap/Hold D3.");
}

void loop() {
  // 1. WAIT FOR TOUCH (Active HIGH)
  // We read LOW when NOT touching.
  if (digitalRead(TOUCH_PIN) == LOW) {
    delay(50); 
    return; 
  }

  // 2. TOUCH STARTED
  Serial.println("\n👆 Touch Started! Allocating RAM...");
  
  uint8_t* audio = (uint8_t*)malloc(MAX_FILE_SIZE);
  
  if (audio == NULL) {
    Serial.println("❌ Not enough RAM for 7s! Try 5s.");
    // Wait for release so we don't loop errors
    while(digitalRead(TOUCH_PIN) == HIGH) delay(10); 
    return;
  }
  
  memset(audio, 0, MAX_FILE_SIZE);
  
  // Clear Mic Buffer
  size_t bytesRead;
  i2s_read(I2S_NUM_0, (char*)audio + WAV_HEADER_SIZE, 1024, &bytesRead, portMAX_DELAY);

  Serial.println("🎤 RECORDING... (Max 7s)");
  int currentSize = 0;
  int maxDataSize = MAX_FILE_SIZE - WAV_HEADER_SIZE - 1024; 
  
  // 3. RECORDING LOOP
  // Logic: Keep recording IF:
  //    a) Finger is still on the sensor (HIGH)
  //    AND
  //    b) We haven't filled the 7-second buffer yet
  while (digitalRead(TOUCH_PIN) == HIGH && currentSize < maxDataSize) {
    i2s_read(
      I2S_NUM_0, 
      audio + WAV_HEADER_SIZE + currentSize, 
      BUFFER_SIZE, 
      &bytesRead, 
      portMAX_DELAY
    );
    currentSize += bytesRead;
  }
  
  // 4. STOP REASON CHECK
  if (currentSize >= maxDataSize) {
    Serial.println("🛑 Limit Reached (7s). Auto-Stopping.");
    // If we stopped because of time limit, wait for user to release finger
    // so we don't accidentally start a new recording immediately.
    while(digitalRead(TOUCH_PIN) == HIGH) { delay(50); }
  } else {
    Serial.println("✓ Finger Released. Stopping.");
  }

  // 5. UPLOAD
  Serial.print("Uploading ");
  Serial.print(currentSize);
  Serial.println(" bytes...");
  
  writeWavHeader(audio, currentSize);

  HTTPClient http;
  http.setTimeout(20000); 
  http.begin("https://api.assemblyai.com/v2/upload");
  http.addHeader("authorization", api_key);
  http.addHeader("Content-Type", "application/octet-stream");

  // Only send the exact amount recorded (currentSize + header)
  int code = http.POST(audio, currentSize + WAV_HEADER_SIZE);
  
  if (code != 200) {
    Serial.printf("❌ Upload failed: %d\n", code);
    http.end(); free(audio); return;
  }
  
  String response = http.getString();
  http.end();
  free(audio); // Free RAM immediately

  StaticJsonDocument<512> doc;
  deserializeJson(doc, response);
  String upload_url = doc["upload_url"];
  
  if (!upload_url) { Serial.println("❌ No URL"); return; }

  // 6. TRANSCRIBE
  http.begin("https://api.assemblyai.com/v2/transcript");
  http.addHeader("authorization", api_key);
  http.addHeader("Content-Type", "application/json");
  http.POST("{\"audio_url\":\"" + upload_url + "\"}");
  
  response = http.getString();
  deserializeJson(doc, response);
  String id = doc["id"];
  http.end();

  // 7. POLL
  Serial.print("⏳ Processing ID: " + id);
  for (int i = 0; i < 40; i++) { 
    delay(1000); Serial.print(".");
    http.begin("https://api.assemblyai.com/v2/transcript/" + id);
    http.addHeader("authorization", api_key);
    http.GET();
    deserializeJson(doc, http.getString());
    String status = doc["status"];
    http.end();

    if (status == "completed") {
      Serial.println("\n\n📝 RESULT: " + doc["text"].as<String>() + "\n");
      break;
    } else if (status == "error") {
      Serial.println("\n❌ Error"); break;
    }
  }
  
  Serial.println("Ready.");
}
