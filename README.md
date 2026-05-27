# 🎙️ Wearable AI Voice Pendant — ESP32-S3 Cellular-Frictionless Vocal Interface

An ultra-compact, wearable hardware interface designed to capture fleeting spoken thoughts, ideas, and reminders, converting them into structured database logs without ever pulling out a smartphone. 

This repository houses the complete embedded firmware suite for a wearable vocal pendant engineered around the **Seeed Studio XIAO ESP32-S3** and an **I2S MEMS Microphone**. The flagship implementation bypasses typical microcontroller RAM limits by streaming digital audio live to the cloud over a secure, chunked TCP socket connection.

---

## 🏛️ System Architecture

The following block diagram outlines the low-latency speech-to-text capture pipeline:

```mermaid
graph LR
    User([🗣️ Speak]) --> |Acoustic Wave| Mic[🎙️ INMP441 I2S Mic]
    Mic --> |16-bit Mono PCM| ESP32[🧠 ESP32-S3 Microcontroller]
    ESP32 --> |"Real-time Bit-Shift (<< 5)"| DSP["🔊 Gain DSP (32x Boost)"]
    DSP --> |"HTTP POST (Transfer-Encoding: chunked)"| Cloud["🌐 AssemblyAI API"]
    Cloud --> |"Asynchronous Polling"| Output["📝 Output Transcript"]
```

---

## 🛠️ Hardware Specification

*   **Microcontroller:** Seeed Studio XIAO ESP32-S3 (Dual-core XTensa LX7 @ 240MHz, onboard Wi-Fi).
*   **Sensor Inputs:** 
    *   **I2S MEMS Microphone:** INMP441 (Pins: SCK/BCK -> GPIO 5, WS -> GPIO 6, SD -> GPIO 43).
    *   **Tactile Wake-up Input:** Capacitive touch button on pin D3 (GPIO 4) to toggle recording.
*   **Power Subsystem:** Ultra-low-profile LiPo battery with onboard battery charging management.
*   **Enclosure:** Custom snap-fit wearable mechanical shell designed in CAD and 3D printed.

---

## 🧠 Core Engineering Challenges & Solutions

### 1. Dynamic RAM Exhaustion vs. Infinite Streaming (The Heap Constraint)
*   **The Problem:** Storing raw CD-quality audio (16kHz, 16-bit Mono PCM) in standard SRAM consumes **32KB of heap per second**. A standard micro-controller runs out of contiguous allocatable memory after only 5–7 seconds, throwing fatal out-of-memory (OOM) panic codes.
*   **The Solution:** Designed a dynamic, socket-level chunked stream pipeline. By abandoning high-level HTTP client libraries, the firmware constructs custom raw TCP headers containing `Transfer-Encoding: chunked`. Digital audio is read from the I2S DMA buffers in small 512-byte blocks and flushed instantly over the network socket. This keeps memory usage flat at **< 2KB**, enabling indefinite recording durations.

### 2. Quiet MEMS Microphones (Vocal Audibility)
*   **The Problem:** Small INMP441 MEMS microphones possess excellent frequency responses but are notoriously quiet in wearable form factors, leading to poor transcription accuracy on low-volume speech.
*   **The Solution:** Developed a real-time Digital Signal Processing (DSP) gain stage in the I2S capture loop. Because the samples are captured in 16-bit signed integer format (`int16_t`), the firmware applies a **bit-shifting operation (`<< 5`)** directly on the raw buffer before transmission, achieving a low-overhead **32x amplitude multiplication** with zero computational latency.

### 3. Data Loss & Network Saturation
*   **The Problem:** Streaming 16kHz audio over typical consumer/hotspot Wi-Fi caused periodic buffer underruns, leading to choppy audio and lost syllables (e.g., "17s of recording truncated to 4s of uploaded data").
*   **The Solution:** Halved the sample rate to **8kHz** while maintaining a 16-bit word length. This reduced bandwidth consumption by 50% without degrading transcription accuracy, ensuring reliable network delivery even on weak mobile connections.

---

## 📂 Firmware Modules Breakdown

1. **`01_buffer_recording_tap`**: Simple touch-to-record module that buffers audio locally in RAM (up to 5-7 seconds limit) before executing a standard REST API post request to AssemblyAI.
2. **`02_fixed_duration_mic`**: Continuous fixed-duration direct mic recorder with structural overflow bounds checking.
3. **`03_advanced_chunked_streaming`**: The flagship implementation. Connects directly via a secure TCP client and uploads data live to the server using chunked encoding blocks, featuring an integrated 32x digital gain boost.

---

## 🚀 Getting Started

1. Set up your PlatformIO or Arduino IDE environment.
2. Install dependencies: `ArduinoJson`, `HTTPClient`, and ensure `driver/i2s.h` is supported.
3. Wire the Seeed Studio XIAO ESP32-S3 to the INMP441 microphone and Touch Sensor:
   *   **INMP441 VCC** -> ESP32-S3 3.3V
   *   **INMP441 GND** -> ESP32-S3 GND
   *   **INMP441 L/R** -> ESP32-S3 GND (Sets Left Channel)
   *   **INMP441 SCK** -> GPIO 5
   *   **INMP441 WS** -> GPIO 6
   *   **INMP441 SD** -> GPIO 43
   *   **Touch Sensor Signal** -> GPIO 4 (D3)
4. Update `ssid`, `password`, and your `api_key` (AssemblyAI token) in the code configurations.
5. Upload the code and monitor the Serial output at `115200` baud.
