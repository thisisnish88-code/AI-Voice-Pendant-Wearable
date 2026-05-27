#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <driver/i2s.h>
#include <WiFiClientSecure.h>

/* ================== CONFIGURATION ================== */
const char* ssid = "YOUR_WIFI_SSID";
const char* password = "YOUR_WIFI_PASSWORD";
const char* api_key = "YOUR_ASSEMBLYAI_API_KEY"; 

/* ================== PINS ================== */
#define I2S_SCK 5    
#define I2S_WS  6    
#define I2S_SD  43   
#define TOUCH_PIN 4  

/* ================== SETTINGS ================== */
// 🔴 FIX 1: LOWER SAMPLE RATE (8kHz)
// This reduces bandwidth by 50%. Fixes the "17s became 4s" data loss issue.
#define SAMPLE_RATE 8000  
#define BUFFER_LEN 512 

/* ================== I2S CONFIG ================== */
i2s_config_t i2s_config = {
  .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
  .sample_rate = SAMPLE_RATE,
  .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
  .channel_format = I2S_CHANNEL_FMT_ALL_LEFT, 
  .communication_format = I2S_COMM_FORMAT_STAND_I2S,
  .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
  .dma_buf_count = 8,
  .dma_buf_len = BUFFER_LEN,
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

void sendWavHeader(WiFiClientSecure &client) {
  uint32_t totalDataLen = 100000000; 
  uint32_t fileSize = totalDataLen + 36;
  uint32_t byteRate = SAMPLE_RATE * 16 * 1 / 8;
  uint8_t header[44];
  memcpy(header, "RIFF", 4);
  *(uint32_t*)(header + 4) = fileSize;
  memcpy(header + 8, "WAVEfmt ", 8);
  *(uint32_t*)(header + 16) = 16; 
  *(uint16_t*)(header + 20) = 1;  
  *(uint16_t*)(header + 22) = 1; 
  *(uint32_t*)(header + 24) = SAMPLE_RATE;
  *(uint32_t*)(header + 28) = byteRate;
  *(uint16_t*)(header + 32) = 2;  
  *(uint16_t*)(header + 34) = 16; 
  memcpy(header + 36, "data", 4);
  *(uint32_t*)(header + 40) = totalDataLen;
  client.printf("%X\r\n", 44);
  client.write(header, 44);
  client.print("\r\n");
}

void setup() {
  Serial.begin(115200);
  pinMode(TOUCH_PIN, INPUT);

  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.println("\n✓ WiFi Connected");

  i2s_driver_install(I2S_NUM_0, &i2s_config, 0, NULL);
  i2s_set_pin(I2S_NUM_0, &pin_config);
  
  Serial.println("✓ Ready. TAP D3 to Start/Stop.");
}

void loop() {
  // 1. WAIT FOR TAP (START)
  if (digitalRead(TOUCH_PIN) == LOW) { delay(50); return; }
  while(digitalRead(TOUCH_PIN) == HIGH) delay(50); // Wait for lift
  
  Serial.println("\n🔴 RECORDING (8kHz Mode)...");
  
  WiFiClientSecure client;
  client.setInsecure(); 
  client.setTimeout(15000); 
  
  if (!client.connect("api.assemblyai.com", 443)) {
    Serial.println("❌ Connect Failed");
    return;
  }

  client.println("POST /v2/upload HTTP/1.1");
  client.println("Host: api.assemblyai.com");
  client.println("Authorization: " + String(api_key));
  client.println("Content-Type: application/octet-stream");
  client.println("Transfer-Encoding: chunked"); 
  client.println(); 

  sendWavHeader(client);

  uint8_t i2s_buffer[BUFFER_LEN];
  size_t bytesRead;
  i2s_read(I2S_NUM_0, i2s_buffer, BUFFER_LEN, &bytesRead, 100); 

  unsigned long startTime = millis();
  
  // 2. RECORDING LOOP
  while (true) {
    // Check for TAP TO STOP
    if (digitalRead(TOUCH_PIN) == HIGH) {
       delay(200); 
       Serial.println("🛑 STOP COMMAND RECEIVED");
       break; 
    }

    if ((millis() - startTime) % 1000 < 20) {
      Serial.print("Rec: ");
      Serial.print((millis() - startTime)/1000);
      Serial.println("s");
    }

    i2s_read(I2S_NUM_0, i2s_buffer, BUFFER_LEN, &bytesRead, portMAX_DELAY);
    
    if (bytesRead > 0) {
      
      // 🔴 FIX 2: SUPER GAIN BOOST (32x)
      // Multiply by 32 (<< 5) to make even whisper-quiet mics loud.
      int16_t* samples = (int16_t*)i2s_buffer;
      for (int i=0; i < bytesRead/2; i++) {
         samples[i] = samples[i] << 5; 
      }

      if (client.connected()) {
        client.printf("%X\r\n", bytesRead);
        client.write(i2s_buffer, bytesRead);
        client.print("\r\n");
      } else {
        Serial.println("⚠️ WiFi Drop");
        break;
      }
    }
  }

  // 3. FINISH
  client.print("0\r\n\r\n"); 
  Serial.println("✅ Upload Finished.");

  while (client.connected()) {
    String line = client.readStringUntil('\n');
    if (line == "\r") break; 
  }
  String response = client.readString();
  client.stop();

  StaticJsonDocument<512> doc;
  deserializeJson(doc, response);
  String upload_url = doc["upload_url"];

  if (!upload_url || upload_url == "null") { Serial.println("❌ Fail: " + response); return; }

  // 4. GET TEXT
  HTTPClient http;
  http.begin("https://api.assemblyai.com/v2/transcript");
  http.addHeader("authorization", api_key);
  http.addHeader("Content-Type", "application/json");
  http.POST("{\"audio_url\":\"" + upload_url + "\"}");
  
  response = http.getString();
  deserializeJson(doc, response);
  String id = doc["id"];
  http.end();

  Serial.print("⏳ ID: " + id);

  for(int i=0; i<60; i++) { 
    delay(1000);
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
      Serial.println("\n❌ AI Error"); break;
    }
    Serial.print(".");
  }

  while(digitalRead(TOUCH_PIN) == HIGH) delay(50);
}
