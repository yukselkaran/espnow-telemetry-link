// ===== 1. LIBRARIES =====
#include <WiFi.h>        // Wi-Fi radio control
#include <esp_now.h>     // ESP-NOW receive functions
#include <esp_wifi.h>    // Used to set the channel

// ===== 2. SETTINGS =====
const uint8_t CHANNEL = 1;  // Must match the sender's channel

// ===== 3. PACKET LAYOUT (identical to the sender) =====
struct __attribute__((packed)) Packet {
  uint16_t magic;      // Magic number 0xA55A
  uint8_t  version;    // Version
  uint8_t  type;       // Type
  uint16_t seq;        // Sequence number
  uint32_t timeMs;     // Sender timestamp
  uint8_t  speedKmh;   // Speed
  int8_t   steering;   // Steering (half degrees)
  uint8_t  asState;    // AS state
  int16_t  tempX10;    // Temperature x10
  uint16_t crc;        // Checksum
};

// ===== 4. CRC16 CHECKSUM (same as sender) =====
uint16_t crc16(const uint8_t *data, size_t len) {
  uint16_t crc = 0xFFFF;                                 // Start value
  for (size_t i = 0; i < len; i++) {                     // Every byte
    crc ^= (uint16_t)data[i] << 8;                       // Mix byte in
    for (int b = 0; b < 8; b++)                          // Every bit
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);  // Shift and XOR
  }
  return crc;                                            // Result
}

// ===== 5. SHARED VARIABLES (radio task <-> loop) =====
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;   // Lock so two tasks don't touch data at once
Packet lastPacket;                                  // Last good packet received
volatile bool     newPacket    = false;             // True when a new good packet is waiting
volatile int      lastRssi     = 0;                 // Signal strength of last packet (dBm)
volatile uint32_t goodCount    = 0;                 // Good packets received
volatile uint32_t crcErrors    = 0;                 // Packets that arrived corrupted
volatile uint32_t foreignCount = 0;                 // Packets that are not ours
// "volatile": value can change from another task, so always read it fresh

// ===== 6. PACKET CHECK: called for every received packet =====
void handlePacket(const uint8_t *data, int len) {
  if (len != (int)sizeof(Packet)) { foreignCount++; return; }  // Wrong size: not ours
  Packet p;                                                    // Local copy
  memcpy(&p, data, sizeof(Packet));                            // Copy raw bytes into the struct
  if (p.magic != 0xA55A) { foreignCount++; return; }           // Wrong magic: not ours
  if (crc16((const uint8_t *)&p, sizeof(Packet) - 2) != p.crc) { crcErrors++; return; }  // Checksum mismatch: corrupted
  portENTER_CRITICAL(&lock);                                   // Take the lock
  lastPacket = p; newPacket = true; goodCount++;               // Store packet, raise flag, count it
  portEXIT_CRITICAL(&lock);                                    // Release the lock
}

// ===== 7. RECEIVE CALLBACK (two versions for old/new Arduino-ESP32) =====
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3   // New core (3.x)
#define HAS_RSSI 1                                                         // RSSI is available
void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (info && info->rx_ctrl) lastRssi = info->rx_ctrl->rssi;               // Save signal strength
  handlePacket(data, len);                                                 // Check the packet
}
#else                                                                      // Old core (2.x)
#define HAS_RSSI 0                                                         // No RSSI here
void onReceive(const uint8_t *mac, const uint8_t *data, int len) { handlePacket(data, len); }  // Just check
#endif

// ===== 8. LOOP-ONLY VARIABLES =====
int32_t  lastSeq      = -1;  // Last sequence number seen (-1 = none yet)
uint32_t skipped      = 0;   // Total gaps in the sequence numbers
uint32_t lastReportMs = 0;   // Time of the last summary

const char *stateName(uint8_t s) {  // Turns AS state number into text
  switch (s) { case 1: return "Off"; case 2: return "Ready"; case 3: return "Driving";
               case 4: return "Emergency"; case 5: return "Finished"; default: return "?"; }
}

// ===== 9. SETUP =====
void setup() {
  Serial.begin(115200);                 // Serial link to computer
  delay(500);                           // Short wait
#ifdef LED_BUILTIN
  pinMode(LED_BUILTIN, OUTPUT);         // LED pin as output
  digitalWrite(LED_BUILTIN, LOW);       // LED off
#endif
  WiFi.mode(WIFI_STA);                  // Radio on
  esp_wifi_set_channel(CHANNEL, WIFI_SECOND_CHAN_NONE);  // Same channel as sender
  if (esp_now_init() != ESP_OK) { Serial.println("ERROR: ESP-NOW init"); while (true) delay(1000); }  // Start ESP-NOW or stop
  esp_now_register_recv_cb(onReceive);  // "Call onReceive() whenever a packet arrives"
  Serial.println("Receiver listening...");  // Ready message
}

// ===== 10. LOOP =====
void loop() {
  if (newPacket) {                                   // A new good packet is waiting
    Packet p;                                        // Local copy
    portENTER_CRITICAL(&lock);                       // Lock
    p = lastPacket; newPacket = false;               // Take the packet, lower the flag
    portEXIT_CRITICAL(&lock);                        // Unlock

    if (lastSeq >= 0) {                              // Not the first packet?
      uint16_t gap = (uint16_t)(p.seq - (uint16_t)lastSeq - 1);  // How many numbers were skipped
      if (gap > 1000) {                              // Huge jump: the sender restarted
        Serial.println(">>> Sender restarted");      // Tell the user
        goodCount = crcErrors = foreignCount = 0; skipped = 0;  // Reset counters
      } else skipped += gap;                         // Normal case: add the gap
    }
    lastSeq = p.seq;                                 // Remember this sequence number

    Serial.printf("seq=%5u speed=%3u km/h steering=%+5.1f temp=%4.1f C AS=%s",
                  p.seq, p.speedKmh, p.steering * 0.5f, p.tempX10 / 10.0f, stateName(p.asState));  // Print values, scaled back
#if HAS_RSSI
    Serial.printf(" RSSI=%d dBm", lastRssi);         // Print signal strength if available
#endif
    Serial.println();                                // End of line
  }

  if (millis() - lastReportMs >= 5000) {             // Every 5 seconds
    lastReportMs = millis();                         // Remember report time
    uint32_t good = goodCount, bad = crcErrors;      // Snapshot of counters
    uint32_t lostInAir = (skipped > bad) ? skipped - bad : 0;  // Lost in the air = gaps minus corrupted ones
    uint32_t expected = good + skipped;              // Total packets that should have arrived
    float lossPct = expected ? 100.0f * lostInAir / expected : 0.0f;  // Loss percentage
    Serial.printf("----- SUMMARY good=%lu crc_bad=%lu lost_in_air=%lu loss=%.1f%% -----\n",
                  (unsigned long)good, (unsigned long)bad, (unsigned long)lostInAir, lossPct);  // Print summary
  }
}