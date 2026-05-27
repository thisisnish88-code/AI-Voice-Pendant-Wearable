#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <driver/i2s.h>

/* ================== CONFIGURATION ================== */
const char* ssid = "YOUR_WIFI_SSID";
const char* password = "YOUR_WIFI_PASSWORD";
const char* api_key = "YOUR_ASSEMBLYAI_API_KEY"; 

/* ================== PINS (VERIFIED) ================== */
#define I2S_SCK 5   
#define I2S_WS  6   
#define I2S_SD  43  

/* ================== AUDIO SETTINGS ================== */
#define SAMPLE_RATE 16000
#define RECORD_TIME 5       // 5 Seconds
#define WAV_HEADER_SIZE 44
#define BUFFER_SIZE 512

#define TOTAL_PCM_BYTES (SAMPLE_RATE * 2 * RECORD_TIME)
// SAFETY PADDING: Extra 1KB to be absolutely safe
#define TOTAL_FILE_SIZE (TOTAL_PCM_BYTES + WAV_HEADER_SIZE + 1024) 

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

/* ================== WAV HEADER ================== */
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
  delay(3000);

  Serial.println("\n=== AssemblyAI STT (Overflow Fixed) ===");

  WiFi.begin(ssid, password);
  Serial.print("Connecting WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\n✓ WiFi Connected");

  i2s_driver_install(I2S_NUM_0, &i2s_config, 0, NULL);
  i2s_set_pin(I2S_NUM_0, &pin_config);
  Serial.println("✓ I2S Ready");
}

void loop() {
  Serial.println("\n---------------------------------");
  Serial.println("PREPARING TO RECORD (Wait 3s)...");
  delay(3000);

  // 1. ALLOCATE MEMORY
  uint8_t* audio = (uint8_t*)ps_malloc(TOTAL_FILE_SIZE);
  if (audio == NULL) {
    audio = (uint8_t*)malloc(TOTAL_FILE_SIZE);
  }

  if (audio == NULL) {
    Serial.println("❌ CRITICAL ERROR: Not enough memory.");
    delay(5000);
    return;
  }
  
  // Clean memory
  memset(audio, 0, TOTAL_FILE_SIZE);

  writeWavHeader(audio, TOTAL_PCM_BYTES);

  // Clear I2S buffer
  size_t bytesRead = 0;
  i2s_read(I2S_NUM_0, (char*)audio + WAV_HEADER_SIZE, 1024, &bytesRead, portMAX_DELAY);

  // 2. RECORD WITH BOUNDS CHECKING
  Serial.println("🎤 RECORDING NOW... (Speak into mic)");
  
  size_t offset = 0;
  while (offset < TOTAL_PCM_BYTES) {
    // Calculate how much space is left
    size_t spaceLeft = TOTAL_PCM_BYTES - offset;
    
    // Only ask for what fits! (Max 512, or whatever is left)
    size_t bytesToRead = (spaceLeft < BUFFER_SIZE) ? spaceLeft : BUFFER_SIZE;

    i2s_read(
      I2S_NUM_0,
      audio + WAV_HEADER_SIZE + offset,
      bytesToRead, // <--- THIS WAS THE FIX
      &bytesRead,
      portMAX_DELAY
    );
    offset += bytesRead;
  }
  Serial.println("✓ Recording done. Uploading...");

  // 3. UPLOAD
  HTTPClient http;
  http.setTimeout(20000); 
  
  http.begin("https://api.assemblyai.com/v2/upload");
  http.addHeader("authorization", api_key);
  http.addHeader("Content-Type", "application/octet-stream");

  // Only upload the valid data
  int validSize = TOTAL_PCM_BYTES + WAV_HEADER_SIZE;
  int code = http.POST(audio, validSize);
  
  if (code != 200) {
    Serial.printf("❌ Upload failed. HTTP Code: %d\n", code);
    String err = http.getString();
    Serial.println(err);
    http.end();
    free(audio);
    delay(5000);
    return;
  }

  String response = http.getString();
  http.end();
  
  free(audio); 
  audio = NULL;

  StaticJsonDocument<512> doc;
  deserializeJson(doc, response);
  String upload_url = doc["upload_url"];

  if (upload_url.length() == 0) {
    Serial.println("❌ Failed to get upload URL");
    Serial.println(response);
    delay(5000);
    return;
  }

  // 4. TRANSCRIBE
  http.begin("https://api.assemblyai.com/v2/transcript");
  http.addHeader("authorization", api_key);
  http.addHeader("Content-Type", "application/json");
  String body = "{\"audio_url\":\"" + upload_url + "\"}";
  http.POST(body);
  
  response = http.getString();
  deserializeJson(doc, response);
  String id = doc["id"];
  http.end();

  // 5. POLL
  Serial.print("⏳ Transcribing ID: " + id);
  String status = "queued";
  String text = "";

  for (int i = 0; i < 40; i++) { 
    delay(2000);
    Serial.print(".");

    http.begin("https://api.assemblyai.com/v2/transcript/" + id);
    http.addHeader("authorization", api_key);
    http.GET();

    StaticJsonDocument<2048> res;
    deserializeJson(res, http.getString());
    status = res["status"].as<String>();
    
    if (status == "completed") {
      text = res["text"].as<String>();
      http.end();
      break;
    } else if (status == "error") {
      Serial.println("\n❌ Transcription error");
      http.end();
      break;
    }
    http.end();
  }

  Serial.println("\n");
  Serial.println("==============================");
  if (status == "completed") {
    Serial.println("📝 TEXT:");
    Serial.println(text);
  } else {
    Serial.println("⚠️ Transcription timed out or failed.");
  }
  Serial.println("==============================");

  delay(5000);
}
