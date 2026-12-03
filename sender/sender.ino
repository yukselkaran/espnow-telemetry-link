// ===== 1. LIBRARIES =====
#include <WiFi.h>        // Wi-Fi radio control (we only switch the radio on, no network)
#include <esp_now.h>     // ESP-NOW: send/receive small packets without a router
#include <esp_wifi.h>    // Low-level Wi-Fi functions, used here to set the channel
#include <stddef.h>      // Gives us offsetof(), to find a field's position in a struct

// ===== 2. SETTINGS =====
const uint8_t  CHANNEL      = 1;     // Radio channel; must be the same on both boards
const uint32_t PERIOD_MS    = 100;   // Send one packet every 100 ms (10 packets per second)
const bool     CORRUPT_TEST = true;  // If true, corrupt 1 of every 50 packets on purpose

uint8_t broadcastAddr[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};  // Broadcast address: "to everyone"

// ===== 3. PACKET LAYOUT (must be identical on both boards) =====
struct __attribute__((packed)) Packet {  // "packed": no hidden gap bytes between fields
  uint16_t magic;      // Magic number 0xA55A: marks the packet as ours
  uint8_t  version;    // Format version (1)
  uint8_t  type;       // Packet type (1 = test packet)
  uint16_t seq;        // Sequence number, +1 every packet: used to detect lost packets
  uint32_t timeMs;     // Sender's uptime in milliseconds
  uint8_t  speedKmh;   // Speed in km/h (0-255)
  int8_t   steering;   // Steering in half-degree units (20 = 10 degrees, left is positive)
  uint8_t  asState;    // Autonomous system state (3 = Driving)
  int16_t  tempX10;    // Temperature x10 (253 = 25.3 C), avoids sending decimals
  uint16_t crc;        // Checksum of all fields above, always last
};                     // Total size: 17 bytes

// ===== 4. CRC16 CHECKSUM =====
uint16_t crc16(const uint8_t *data, size_t len) {        // Takes a byte array and its length
  uint16_t crc = 0xFFFF;                                 // Standard starting value (CRC16-CCITT)
  for (size_t i = 0; i < len; i++) {                     // Go through every byte
    crc ^= (uint16_t)data[i] << 8;                       // Mix the byte into the top of crc
    for (int b = 0; b < 8; b++)                          // Process its 8 bits one by one
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);  // Shift; if top bit was 1, XOR with the polynomial
  }
  return crc;                                            // 2-byte "fingerprint" of the data
}

// ===== 5. GLOBAL VARIABLES =====
uint16_t nextSeq    = 0;   // Next sequence number to send
uint32_t lastSendMs = 0;   // Time (ms) of the last send

// ===== 6. SETUP: runs once at power-on =====
void setup() {
  Serial.begin(115200);                 // Start serial link to the computer at 115200 baud
  delay(500);                           // Short wait so the serial monitor can catch up
#ifdef LED_BUILTIN                      // Only if this board defines a built-in LED
  pinMode(LED_BUILTIN, OUTPUT);         // Make the LED pin an output
  digitalWrite(LED_BUILTIN, LOW);       // Turn the RGB LED off
#endif
  WiFi.mode(WIFI_STA);                  // Switch the radio on in station mode (no network join)
  esp_wifi_set_channel(CHANNEL, WIFI_SECOND_CHAN_NONE);  // Tune to our channel
  if (esp_now_init() != ESP_OK) {       // Start ESP-NOW; check for failure
    Serial.println("ERROR: ESP-NOW init");  // Print error
    while (true) delay(1000);           // Stop here forever
  }
  esp_now_peer_info_t peer = {};        // Empty peer description
  memcpy(peer.peer_addr, broadcastAddr, 6);  // Peer address = broadcast (everyone)
  peer.channel = CHANNEL;               // Same channel
  peer.encrypt = false;                 // No ESP-NOW encryption (we'll add our own later)
  if (esp_now_add_peer(&peer) != ESP_OK) {  // Register the broadcast peer
    Serial.println("ERROR: add peer");  // Print error
    while (true) delay(1000);           // Stop here forever
  }
  Serial.println("Sender ready.");      // Ready message
}

// ===== 7. LOOP: runs again and again =====
void loop() {
  uint32_t now = millis();                           // Current time in ms since power-on
  if (now - lastSendMs < PERIOD_MS) return;          // Not 100 ms yet? Leave and check again
  lastSendMs = now;                                  // Remember this send time

  float t = now / 1000.0f;                           // Time in seconds, for the fake signals
  Packet p;                                          // New empty packet
  p.magic    = 0xA55A;                               // Magic number
  p.version  = 1;                                    // Version 1
  p.type     = 1;                                    // Test packet
  p.seq      = nextSeq++;                            // Put sequence number, then increase it
  p.timeMs   = now;                                  // Timestamp
  p.speedKmh = (uint8_t)(40 + 30 * sinf(t * 0.5f));  // Fake speed: swings between 10 and 70
  p.steering = (int8_t)(40 * sinf(t));               // Fake steering: swings -20 to +20 deg
  p.asState  = 3;                                    // Fake state: Driving
  p.tempX10  = (int16_t)(250 + (now / 1000) % 200);  // Fake temperature: slowly rises from 25.0 C
  p.crc      = crc16((const uint8_t *)&p, sizeof(Packet) - 2);  // Checksum of everything except the crc field

  if (CORRUPT_TEST && p.seq % 50 == 49)              // Every 50th packet...
    ((uint8_t *)&p)[offsetof(Packet, speedKmh)] ^= 0xFF;  // ...flip all bits of the speed byte (CRC now wrong)

  esp_err_t result = esp_now_send(broadcastAddr, (const uint8_t *)&p, sizeof(Packet));  // Broadcast the packet
  if (p.seq % 10 == 0)                               // Once per second (every 10th packet)...
    Serial.printf("Sent seq=%u speed=%u km/h %s\n", p.seq, p.speedKmh, result == ESP_OK ? "OK" : "ERROR");  // ...print a status line
}